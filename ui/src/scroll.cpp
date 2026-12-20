// Scroll bars of our own for the Windows 11 styles: thin, and thicker under the pointer. A list, tree or text box
// keeps Windows' scroll bar and all that Windows does with it, but the bar is cut out of the control's shape, and
// a small window of ours stands in its place, shows where the control is scrolled and scrolls it.
#include <wincpp/ui/ui.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string_view>

#include <commctrl.h>
#include <richedit.h>
#include <windowsx.h>

#include <wincpp/ui/place.h>

namespace wincpp::ui {

namespace {

constexpr wchar_t kClass[] = L"WinCppScroll";
constexpr UINT_PTR kSubclass = 40;
constexpr int kLeast = 24; // the knob is never shorter: it must stay easy to take

struct Bar {
    HWND window = nullptr;
    RECT cut{};              // Windows' bar inside the control's window, empty when it shows none
    bool hover = false, tracking = false;
    std::optional<int> drag; // the knob is dragged: where in it the pointer holds it
};

struct Owned {
    Bar bars[2];             // down the side, along the bottom
    SIZE size{};             // of the control when its shape was last cut
    bool shaped = false, busy = false;
};

std::map<HWND, Owned>& all() {
    static std::map<HWND, Owned> owned;
    return owned;
}

bool is_class(HWND control, std::wstring_view wanted) {
    wchar_t name[32] = {};
    const int n = GetClassNameW(control, name, 32);
    return n > 0 && CompareStringOrdinal(name, n, wanted.data(), static_cast<int>(wanted.size()), TRUE) == CSTR_EQUAL;
}

struct Range {
    int scroll = 0, content = 0, view = 0, first = 0;
};

std::optional<Range> range(HWND control, bool down) {
    SCROLLINFO info = {sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS, 0, 0, 0, 0, 0};
    if (!GetScrollInfo(control, down ? SB_VERT : SB_HORZ, &info) || info.nMax < info.nMin) {
        return std::nullopt;
    }
    return Range{info.nPos - info.nMin, info.nMax - info.nMin + 1, std::max(static_cast<int>(info.nPage), 1), info.nMin};
}

/// Scrolls the control to `target`, in the units of its own scroll bar.
void move_to(HWND control, bool down, int target) {
    const auto now = range(control, down);
    if (!now) {
        return;
    }
    const int delta = target - (now->scroll + now->first);
    if (delta == 0) {
        return;
    }
    if (is_class(control, L"SysListView32")) {
        // a list scrolls by pixels, while its bar counts rows (as a table, downwards) or columns (as a list, sideways)
        const auto view = static_cast<DWORD>(SendMessageW(control, LVM_GETVIEW, 0, 0));
        int unit = 1;
        if (down && view == LV_VIEW_DETAILS) {
            RECT row = {LVIR_BOUNDS, 0, 0, 0};
            if (SendMessageW(control, LVM_GETITEMRECT, static_cast<WPARAM>(SendMessageW(control, LVM_GETTOPINDEX, 0, 0)), reinterpret_cast<LPARAM>(&row)) != 0) {
                unit = std::max<int>(row.bottom - row.top, 1);
            }
        } else if (!down && view == LV_VIEW_LIST) {
            unit = std::max(static_cast<int>(SendMessageW(control, LVM_GETCOLUMNWIDTH, 0, 0)), 1);
        }
        SendMessageW(control, LVM_SCROLL, static_cast<WPARAM>(down ? 0 : delta * unit), static_cast<LPARAM>(down ? delta * unit : 0));
    } else if (is_class(control, L"RICHEDIT50W")) {
        POINT at = {};
        SendMessageW(control, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&at)); // a formatted text box scrolls by pixels, and says where it is
        (down ? at.y : at.x) = target;
        SendMessageW(control, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&at));
    } else if (is_class(control, L"Edit") && down) {
        SendMessageW(control, EM_LINESCROLL, 0, delta); // by lines: a long text has more of them than a scroll message can name
    } else {
        SendMessageW(control, down ? WM_VSCROLL : WM_HSCROLL, MAKEWPARAM(SB_THUMBPOSITION, std::clamp(target, 0, 0xFFFF)), 0);
    }
}

Owned* owned_of(HWND control) {
    const auto found = all().find(control);
    return found == all().end() ? nullptr : &found->second;
}

/// Cuts Windows' bars out of the control and puts ours where they are.
void sync(HWND control) {
    Owned* own = owned_of(control);
    if (own == nullptr || own->busy) {
        return;
    }
    own->busy = true; // cutting the shape tells the control that it changed: that must not come back here
    RECT window = {};
    GetWindowRect(control, &window);
    const SIZE size{window.right - window.left, window.bottom - window.top};
    const bool shown = (GetWindowLongPtrW(control, GWL_STYLE) & WS_VISIBLE) != 0;
    RECT cuts[2] = {}, on_screen[2] = {};
    for (int i = 0; i < 2; ++i) {
        SCROLLBARINFO info = {};
        info.cbSize = sizeof(info);
        if (shown && GetScrollBarInfo(control, i == 0 ? OBJID_VSCROLL : OBJID_HSCROLL, &info) && (info.rgstate[0] & (STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_OFFSCREEN)) == 0
            && !IsRectEmpty(&info.rcScrollBar)) {
            on_screen[i] = cuts[i] = info.rcScrollBar;
            OffsetRect(&cuts[i], -window.left, -window.top);
        }
    }
    const bool any = !IsRectEmpty(&cuts[0]) || !IsRectEmpty(&cuts[1]);
    if (!EqualRect(&cuts[0], &own->bars[0].cut) || !EqualRect(&cuts[1], &own->bars[1].cut) || size.cx != own->size.cx || size.cy != own->size.cy) {
        own->bars[0].cut = cuts[0];
        own->bars[1].cut = cuts[1];
        own->size = size;
        if (any) {
            const HRGN shape = CreateRectRgn(0, 0, size.cx, size.cy); // Windows owns it once it is set
            const auto without = [&](const RECT& r) {
                if (const HRGN part = CreateRectRgnIndirect(&r)) {
                    CombineRgn(shape, shape, part, RGN_DIFF);
                    DeleteObject(part);
                }
            };
            without(cuts[0]);
            without(cuts[1]);
            if (!IsRectEmpty(&cuts[0]) && !IsRectEmpty(&cuts[1])) {
                without(RECT{cuts[0].left, cuts[1].top, cuts[0].right, cuts[1].bottom}); // the box where the two meet
            }
            SetWindowRgn(control, shape, TRUE);
            own->shaped = true;
        } else if (own->shaped) {
            SetWindowRgn(control, nullptr, TRUE);
            own->shaped = false;
        }
    }
    const HWND parent = GetParent(control);
    for (int i = 0; i < 2; ++i) {
        Bar& bar = own->bars[i];
        if (bar.window == nullptr) {
            continue;
        }
        if (IsRectEmpty(&cuts[i])) {
            if (IsWindowVisible(bar.window)) {
                ShowWindow(bar.window, SW_HIDE);
            }
            continue;
        }
        RECT place = on_screen[i];
        MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&place), 2);
        if (place.left > place.right) {
            std::swap(place.left, place.right); // a parent that reads from right to left
        }
        RECT now = {};
        GetWindowRect(bar.window, &now);
        MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&now), 2);
        if (!EqualRect(&now, &place) || !IsWindowVisible(bar.window)) {
            SetWindowPos(bar.window, HWND_TOP, place.left, place.top, place.right - place.left, place.bottom - place.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        InvalidateRect(bar.window, nullptr, FALSE);
    }
    own->busy = false;
}

void drop(HWND control) {
    const auto found = all().find(control);
    if (found == all().end()) {
        return;
    }
    const Owned own = found->second;
    all().erase(found); // first: destroying the bars must find nothing to do here
    for (const Bar& bar : own.bars) {
        if (bar.window != nullptr && IsWindow(bar.window)) {
            DestroyWindow(bar.window);
        }
    }
}

LRESULT CALLBACK control_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_NCDESTROY) {
        drop(h);
        RemoveWindowSubclass(h, control_proc, kSubclass);
        return DefSubclassProc(h, msg, wp, lp);
    }
    const LRESULT result = DefSubclassProc(h, msg, wp, lp);
    switch (msg) {
    case WM_WINDOWPOSCHANGED:
    case WM_SIZE:
    case WM_STYLECHANGED:
    case WM_PAINT: // whatever changed what the bar shows (rows added, keys, the wheel) is painted too
    case WM_NCPAINT:
    case WM_VSCROLL:
    case WM_HSCROLL:
    case WM_MOUSEWHEEL:
        sync(h);
        break;
    default:
        break;
    }
    return result;
}

struct Which {
    HWND control = nullptr;
    Bar* bar = nullptr;
    bool down = true;
};

Which which(HWND bar_window) {
    const HWND control = reinterpret_cast<HWND>(GetWindowLongPtrW(bar_window, GWLP_USERDATA));
    Owned* own = owned_of(control);
    if (own == nullptr) {
        return {};
    }
    const bool down = own->bars[0].window == bar_window;
    return {control, &own->bars[down ? 0 : 1], down};
}

int length_of(HWND bar_window, bool down) {
    RECT r = {};
    GetClientRect(bar_window, &r);
    return down ? r.bottom : r.right;
}

void paint_bar(HWND h, HDC dc, const RECT& r) {
    const Which w = which(h);
    const Colour back = w.control != nullptr && is_class(w.control, L"Edit") && (GetWindowLongPtrW(w.control, GWL_EXSTYLE) & WS_EX_CLIENTEDGE) != 0 && (GetWindowLongPtrW(w.control, GWL_STYLE) & ES_READONLY) == 0
                            && is_fluent(current_style())
                            ? text_box_colour() // a box to write in is a little off the window's colour; one that only shows text is not
                            : palette().bg;
    fill(dc, r, back);
    const auto now = w.control != nullptr ? range(w.control, w.down) : std::nullopt;
    if (!now) {
        return;
    }
    const Knob knob = scroll_knob(now->scroll, now->content, now->view, w.down ? r.bottom : r.right, px(kLeast));
    if (knob.length <= 0) {
        return;
    }
    const bool held = w.bar->hover || w.bar->drag.has_value();
    const int thick = px(held ? 6 : 2), across = ((w.down ? r.right : r.bottom) - thick) / 2;
    const RECT shape = w.down ? RECT{across, knob.start + px(2), across + thick, knob.start + knob.length - px(2)} : RECT{knob.start + px(2), across, knob.start + knob.length - px(2), across + thick};
    round_rect(dc, shape, thick, mix(back, palette().text, held ? 0.55F : 0.4F));
}

LRESULT CALLBACK bar_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, [h](HDC dc, const RECT& r) { paint_bar(h, dc, r); });
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        if (const Which w = which(h); w.control != nullptr) {
            return SendMessageW(w.control, msg, wp, lp);
        }
        return 0;
    case WM_MOUSEMOVE: {
        const Which w = which(h);
        if (w.bar == nullptr) {
            return 0;
        }
        if (!w.bar->tracking) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
            w.bar->tracking = TrackMouseEvent(&track) != FALSE;
        }
        if (!w.bar->hover) {
            w.bar->hover = true;
            InvalidateRect(h, nullptr, FALSE);
        }
        if (w.bar->drag) {
            if (const auto now = range(w.control, w.down)) {
                const int at = (w.down ? GET_Y_LPARAM(lp) : GET_X_LPARAM(lp)) - *w.bar->drag;
                move_to(w.control, w.down, now->first + scroll_of_knob(at, now->content, now->view, length_of(h, w.down), px(kLeast)));
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (const Which w = which(h); w.bar != nullptr) {
            w.bar->tracking = w.bar->hover = false;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        const Which w = which(h);
        const auto now = w.control != nullptr ? range(w.control, w.down) : std::nullopt;
        if (!now || w.control == nullptr || w.bar == nullptr) {
            return 0;
        }
        const Knob knob = scroll_knob(now->scroll, now->content, now->view, length_of(h, w.down), px(kLeast));
        const int at = w.down ? GET_Y_LPARAM(lp) : GET_X_LPARAM(lp);
        if (knob.length <= 0) {
            return 0;
        }
        if (at >= knob.start && at < knob.start + knob.length) {
            w.bar->drag = at - knob.start;
            SetCapture(h);
            InvalidateRect(h, nullptr, FALSE);
        } else { // beside the knob: a page that way
            const UINT message = w.down ? WM_VSCROLL : WM_HSCROLL;
            SendMessageW(w.control, message, at < knob.start ? SB_PAGEUP : SB_PAGEDOWN, 0);
            SendMessageW(w.control, message, SB_ENDSCROLL, 0);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (GetCapture() == h) {
            ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (const Which w = which(h); w.bar != nullptr && w.bar->drag) {
            w.bar->drag.reset();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

void own_scroll(HWND control, bool on) {
    if (!on) {
        if (owned_of(control) != nullptr) {
            RemoveWindowSubclass(control, control_proc, kSubclass);
            const bool shaped = owned_of(control)->shaped;
            drop(control);
            if (shaped) {
                SetWindowRgn(control, nullptr, TRUE);
            }
        }
        return;
    }
    const HWND parent = GetParent(control);
    if (owned_of(control) != nullptr || parent == nullptr) {
        if (owned_of(control) != nullptr) {
            sync(control); // the style's colours may be new
        }
        return;
    }
    static const ATOM registered = [] {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = bar_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        wc.style = CS_DBLCLKS;
        return RegisterClassW(&wc);
    }();
    if (registered == 0) {
        return;
    }
    Owned own;
    for (Bar& bar : own.bars) {
        bar.window = CreateWindowExW(WS_EX_NOPARENTNOTIFY, kClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (bar.window != nullptr) {
            SetWindowLongPtrW(bar.window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(control));
        }
    }
    all().emplace(control, own);
    SetWindowSubclass(control, control_proc, kSubclass, 0);
    sync(control);
}

} // namespace wincpp::ui
