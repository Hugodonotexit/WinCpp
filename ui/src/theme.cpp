// Paints every window in the style from the settings file, live. One subclass per top-level window, so the tools
// themselves know nothing about colours. Message boxes and file dialogs are Windows' own and stay so.
#include <wincpp/ui/ui.h>
#include <wincpp/ui/gpu.h>

#include <algorithm>

#include <dwmapi.h>
#include <richedit.h>
#include <uxtheme.h>

namespace wincpp::ui {

namespace {

constexpr wchar_t kKindProp[] = L"wincpp-kind", kActiveProp[] = L"wincpp-active", kStripProp[] = L"wincpp-strip";

wil::unique_hfont g_font;
wil::unique_hbrush g_brush;
Colour g_brush_colour = 0;
std::vector<std::wstring> g_menu_labels; // labels of the owner-drawn menu items, by item data
std::vector<bool> g_menu_titles;         // by the same number: the item is a title in a menu bar, not a line of a menu
std::vector<bool> g_menu_heads;          // by the same number: the item opens a submenu

/// One brush for the colour in use: menus keep the handle. A style switch replaces it after the menus were given the new one.
HBRUSH brush() {
    const Colour colour = palette().bg;
    if (!g_brush || g_brush_colour != colour) {
        g_brush.reset(CreateSolidBrush(colour));
        g_brush_colour = colour;
    }
    return g_brush.get();
}

/// The inside of a text box in the Windows 11 look: a little off the window's colour.
Colour field_colour() {
    return is_light(current_style()) ? rgb(255, 255, 255) : mix(palette().bg, palette().text, 0.05F);
}

/// The face of a push button or a drop-down box in the Windows 11 look: lighter than the window in the light
/// colours, as Windows has it, and a little off the window in the dark ones. `glow` is how far the pointer lit it.
Colour control_face(float glow) {
    const Palette& p = palette();
    return is_light(current_style()) ? mix(rgb(253, 253, 253), p.text, glow * 0.5F) : mix(p.bg, p.text, 0.06F + glow * 0.6F);
}

HBRUSH field_brush() {
    static wil::unique_hbrush made;
    static Colour of = 0;
    if (const Colour colour = field_colour(); !made || of != colour) {
        made.reset(CreateSolidBrush(colour));
        of = colour;
    }
    return made.get();
}

std::wstring class_of(HWND h);

/// A text box in the Windows 11 look: a soft edge, and a line under it that takes the accent colour with the focus.
LRESULT CALLBACK field_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (!is_fluent(current_style())) {
        return DefSubclassProc(h, msg, wp, lp);
    }
    const bool list_box = class_of(h) == L"listbox";
    const bool one_line = !list_box && (GetWindowLongPtrW(h, GWL_STYLE) & ES_MULTILINE) == 0;
    if (msg == WM_NCCALCSIZE && one_line) {
        // a one-line box does not centre its text: the room it has too much goes to the frame, half above and half below
        const LRESULT result = DefSubclassProc(h, msg, wp, lp);
        RECT* inside = wp != 0 ? &reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0] : reinterpret_cast<RECT*>(lp);
        TEXTMETRICW metrics = {};
        if (const HDC dc = GetDC(h); dc != nullptr) {
            const auto font = reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0));
            const HGDIOBJ before = SelectObject(dc, font != nullptr ? font : ui_font());
            GetTextMetricsW(dc, &metrics);
            SelectObject(dc, before);
            ReleaseDC(h, dc);
        }
        if (inside != nullptr && metrics.tmHeight > 0) {
            if (const LONG spare = inside->bottom - inside->top - metrics.tmHeight; spare > 1) {
                inside->top += spare / 2;
                inside->bottom = inside->top + metrics.tmHeight;
            }
            if (inside->right - inside->left > px(40)) {
                inside->left += px(6);
                inside->right -= px(6);
            }
        }
        return result;
    }
    if (msg == WM_NCHITTEST && one_line) {
        return HTCLIENT; // a click on the room around the text is a click into the box
    }
    if (msg == WM_NCPAINT) {
        const LRESULT result = DefSubclassProc(h, msg, wp, lp);
        RECT r{};
        GetWindowRect(h, &r);
        if (const HDC dc = GetWindowDC(h); dc != nullptr) {
            const Palette& p = palette();
            // a box that is only read, and a list, have the window's colour inside and no line under them
            const bool written = !list_box && (GetWindowLongPtrW(h, GWL_STYLE) & ES_READONLY) == 0;
            const Colour soft = mix(p.bg, p.text, 0.12F), inside = written ? field_colour() : p.bg;
            const wil::unique_hbrush outer(CreateSolidBrush(soft)), inner(CreateSolidBrush(inside));
            if (!one_line) { // only the edge: a scroll bar may stand beside the text
                OffsetRect(&r, -r.left, -r.top);
                RECT ring = r;
                InflateRect(&ring, -1, -1);
                FrameRect(dc, &ring, inner.get());
                FrameRect(dc, &r, outer.get());
                ReleaseDC(h, dc);
                return result;
            }
            RECT text_area{};
            GetClientRect(h, &text_area);
            MapWindowPoints(h, nullptr, reinterpret_cast<POINT*>(&text_area), 2);
            OffsetRect(&text_area, -r.left, -r.top);
            OffsetRect(&r, -r.left, -r.top);
            ExcludeClipRect(dc, text_area.left, text_area.top, text_area.right, text_area.bottom);
            FillRect(dc, &r, inner.get()); // all that is not text: the edge and the room around the line
            FrameRect(dc, &r, outer.get());
            if (written) {
                const bool focused = GetFocus() == h;
                const wil::unique_hbrush under(CreateSolidBrush(focused ? p.accent : mix(p.bg, p.text, 0.45F)));
                const RECT line{r.left, r.bottom - (focused ? 2 : 1), r.right, r.bottom};
                FillRect(dc, &line, under.get());
            }
            ReleaseDC(h, dc);
        }
        return result;
    }
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
        const LRESULT result = DefSubclassProc(h, msg, wp, lp);
        RedrawWindow(h, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
        return result;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

std::wstring class_of(HWND h) {
    wchar_t name[64] = {};
    const int n = GetClassNameW(h, name, static_cast<int>(std::size(name)));
    std::wstring out(name, static_cast<std::size_t>(n > 0 ? n : 0));
    for (wchar_t& c : out) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return out;
}

/// RichEdit takes its colours through messages of its own.
void colour_richedit(HWND edit) {
    const Palette& p = palette();
    SendMessageW(edit, EM_SETBKGNDCOLOR, 0, static_cast<LPARAM>(p.bg));
    CHARFORMATW format = {};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_COLOR;
    format.crTextColor = p.text;
    const LRESULT dirty = SendMessageW(edit, EM_GETMODIFY, 0, 0); // recolouring is not an edit of the user's
    for (const WPARAM scope : {static_cast<WPARAM>(SCF_DEFAULT), static_cast<WPARAM>(SCF_ALL)}) {
        SendMessageW(edit, EM_SETCHARFORMAT, scope, reinterpret_cast<LPARAM>(&format));
    }
    SendMessageW(edit, EM_SETMODIFY, static_cast<WPARAM>(dirty), 0);
}

/// On the list view: its header reports custom draw to the list, not to the main window.
LRESULT CALLBACK header_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_NOTIFY && reinterpret_cast<const NMHDR*>(lp)->code == NM_CUSTOMDRAW) {
        const auto* c = reinterpret_cast<const NMCUSTOMDRAW*>(lp);
        const HWND header = c->hdr.hwndFrom;
        if (class_of(header) == L"sysheader32") {
            const Palette& p = palette();
            switch (c->dwDrawStage) {
            case CDDS_PREPAINT:
                return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
            case CDDS_POSTPAINT: {
                // the header paints its own background right of the last column: cover it afterwards
                RECT r = {};
                GetClientRect(header, &r);
                const LRESULT count = SendMessageW(header, HDM_GETITEMCOUNT, 0, 0);
                for (LRESULT i = 0; i < count; ++i) {
                    RECT item = {};
                    SendMessageW(header, HDM_GETITEMRECT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&item));
                    r.left = std::max(r.left, item.right);
                }
                if (r.left < r.right) {
                    fill(c->hdc, r, p.bg);
                }
                break;
            }
            case CDDS_ITEMPREPAINT: {
                wchar_t title[128] = {};
                HDITEMW item = {};
                item.mask = HDI_TEXT;
                item.pszText = title;
                item.cchTextMax = static_cast<int>(std::size(title));
                SendMessageW(header, HDM_GETITEMW, c->dwItemSpec, reinterpret_cast<LPARAM>(&item));
                RECT r = c->rc;
                fill(c->hdc, r, p.bg);
                if (is_fluent(current_style())) { // one soft line under the names, a short one between them
                    const Colour soft = mix(p.bg, p.text, 0.1F);
                    fill(c->hdc, RECT{r.right - 1, r.top + px(6), r.right, r.bottom - px(6)}, soft);
                    fill(c->hdc, RECT{r.left, r.bottom - 1, r.right, r.bottom}, soft);
                } else {
                    fill(c->hdc, RECT{r.right - 1, r.top, r.right, r.bottom}, p.line);
                    fill(c->hdc, RECT{r.left, r.bottom - 1, r.right, r.bottom}, p.line);
                }
                r.left += px(6);
                label(c->hdc, title, r, p.dim, DT_LEFT | DT_END_ELLIPSIS);
                return CDRF_SKIPDEFAULT;
            }
            default:
                break;
            }
        }
    }
    return DefSubclassProc(h, msg, wp, lp);
}

/// A drop-down box in the Windows 11 look: drawn like a button, with a chevron at its end. The list it drops is Windows' own.
LRESULT CALLBACK combo_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (!is_fluent(current_style()) || (GetWindowLongPtrW(h, GWL_STYLE) & 3) != CBS_DROPDOWNLIST) {
        return DefSubclassProc(h, msg, wp, lp);
    }
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint = {};
        const HDC dc = BeginPaint(h, &paint);
        RECT r = {};
        GetClientRect(h, &r);
        const Palette& p = palette();
        fill(dc, r, p.bg);
        const bool open = SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0) != 0;
        round_rect(dc, r, px(8), control_face(open ? 0.05f : 0.0f), GetFocus() == h ? p.accent : mix(p.bg, p.text, 0.12f));
        const auto font = reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0));
        const auto old = wil::SelectObject(dc, font != nullptr ? font : ui_font());
        const Colour ink = IsWindowEnabled(h) != FALSE ? p.text : mix(p.bg, p.text, 0.38f);
        label(dc, text(h), RECT{r.left + px(10), r.top, r.right - px(30), r.bottom}, ink, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        glyph(dc, L"\uE70D", RECT{r.right - px(30), r.top, r.right - px(6), r.bottom}, p.dim, 7);
        EndPaint(h, &paint);
        return 0;
    }
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE:
    case WM_KEYDOWN:
    case WM_MOUSEWHEEL:
    case WM_LBUTTONUP:
    case WM_COMMAND:
    case WM_CAPTURECHANGED:
    case CB_SETCURSEL:
    case CB_SHOWDROPDOWN: {
        const LRESULT result = DefSubclassProc(h, msg, wp, lp); // the box draws some of these changes past WM_PAINT
        InvalidateRect(h, nullptr, FALSE);
        return result;
    }
    default:
        return DefSubclassProc(h, msg, wp, lp);
    }
}

/// A slider draws only where its knob was and is; ours is rounder than Windows', so all of it is drawn each time.
LRESULT CALLBACK slider_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_PAINT && is_fluent(current_style())) {
        InvalidateRect(h, nullptr, FALSE);
    }
    return DefSubclassProc(h, msg, wp, lp);
}

/// The tree draws an edge of Windows' around its scroll bar even without an edge of its own: in the Windows 11 look
/// the frame is left to Windows, which draws the scroll bars and nothing else.
LRESULT CALLBACK tree_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_NCPAINT && is_fluent(current_style())) {
        return DefWindowProcW(h, msg, wp, lp);
    }
    return DefSubclassProc(h, msg, wp, lp);
}

BOOL CALLBACK style_child(HWND h, LPARAM) {
    const Palette& p = palette();
    const std::wstring cls = class_of(h);
    const bool light = is_light(current_style());
    // a box of many lines takes the list's theme: that one has dark scroll bars
    const bool many_lines = cls == L"edit" && (GetWindowLongPtrW(h, GWL_STYLE) & ES_MULTILINE) != 0;
    const wchar_t* theme = light ? L"Explorer" : ((cls == L"edit" && !many_lines) || cls == L"combobox" ? L"DarkMode_CFD" : L"DarkMode_Explorer");
    SetWindowTheme(h, theme, nullptr);
    if (cls == L"richedit50w") {
        colour_richedit(h);
    }
    if (cls == L"combobox") {
        // the box is as high as a text box in the Windows 11 look; the height Windows gave it comes back in the others
        static constexpr wchar_t kHeightProp[] = L"wincpp-height";
        if (GetPropW(h, kHeightProp) == nullptr) {
            SetPropW(h, kHeightProp, reinterpret_cast<HANDLE>(SendMessageW(h, CB_GETITEMHEIGHT, static_cast<WPARAM>(-1), 0) + 1));
        }
        const auto own = static_cast<LPARAM>(reinterpret_cast<INT_PTR>(GetPropW(h, kHeightProp)) - 1);
        SendMessageW(h, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), is_fluent(current_style()) ? std::max<LPARAM>(own, px(20)) : own);
        SetWindowSubclass(h, combo_proc, 4, 0);
    }
    if (cls == L"msctls_trackbar32") {
        SetWindowSubclass(h, slider_proc, 5, 0);
    }
    if (cls == L"systreeview32") {
        SetWindowSubclass(h, tree_proc, 6, 0);
    }
    if ((cls == L"edit" || cls == L"listbox") && ((GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_CLIENTEDGE) != 0 || (GetWindowLongPtrW(h, GWL_STYLE) & WS_BORDER) != 0)) {
        SetWindowSubclass(h, field_proc, 3, 0);
        SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED); // the look decides where the text sits
    }
    if (cls == L"systreeview32") {
        // rows drawn by us (draw_tree) are chosen by a click anywhere on them; that and the lines between nodes exclude each other
        static constexpr wchar_t kLinesProp[] = L"wincpp-lines";
        const LONG_PTR now = GetWindowLongPtrW(h, GWL_STYLE);
        if ((now & TVS_HASLINES) != 0) {
            SetPropW(h, kLinesProp, reinterpret_cast<HANDLE>(1));
        }
        if (GetPropW(h, kLinesProp) != nullptr) {
            const LONG_PTR wanted = is_fluent(current_style()) ? (now & ~static_cast<LONG_PTR>(TVS_HASLINES)) | TVS_FULLROWSELECT : (now & ~static_cast<LONG_PTR>(TVS_FULLROWSELECT)) | TVS_HASLINES;
            if (wanted != now) {
                SetWindowLongPtrW(h, GWL_STYLE, wanted);
            }
        }
    }
    if (cls == L"syslistview32" || cls == L"systreeview32") {
        // Windows 11 has no sunken edges: the edge a list was made with is taken off in that look and put back in the others
        static constexpr wchar_t kEdgeProp[] = L"wincpp-edge";
        const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if ((ex & WS_EX_CLIENTEDGE) != 0) {
            SetPropW(h, kEdgeProp, reinterpret_cast<HANDLE>(1));
        }
        if (GetPropW(h, kEdgeProp) != nullptr) {
            const LONG_PTR wanted = is_fluent(current_style()) ? ex & ~static_cast<LONG_PTR>(WS_EX_CLIENTEDGE) : ex | WS_EX_CLIENTEDGE;
            if (wanted != ex) {
                SetWindowLongPtrW(h, GWL_EXSTYLE, wanted);
                SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            }
        }
    }
    if (cls == L"syslistview32" && (GetWindowLongPtrW(h, GWL_STYLE) & LVS_OWNERDRAWFIXED) != 0) {
        // rows drawn by us (lists.cpp) are as high as the style wants: the list asks again when its size changes
        RECT r = {};
        GetWindowRect(h, &r);
        MapWindowPoints(nullptr, GetParent(h), reinterpret_cast<POINT*>(&r), 2);
        SetWindowPos(h, nullptr, 0, 0, r.right - r.left + 1, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowPos(h, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (cls == L"syslistview32" || cls == L"systreeview32" || cls == L"listbox" || cls == L"richedit50w" || (cls == L"edit" && (GetWindowLongPtrW(h, GWL_STYLE) & ES_MULTILINE) != 0)) {
        own_scroll(h, own_scroll_wanted(current_style())); // the Windows 11 styles' thin scroll bars (scroll.cpp)
    }
    if (cls == L"syslistview32") {
        SendMessageW(h, LVM_SETBKCOLOR, 0, static_cast<LPARAM>(p.bg));
        SendMessageW(h, LVM_SETTEXTBKCOLOR, 0, static_cast<LPARAM>(p.bg));
        SendMessageW(h, LVM_SETTEXTCOLOR, 0, static_cast<LPARAM>(p.text));
        SetWindowSubclass(h, header_proc, 2, 0);
    } else if (cls == L"systreeview32") {
        SendMessageW(h, TVM_SETBKCOLOR, 0, static_cast<LPARAM>(p.bg));
        SendMessageW(h, TVM_SETTEXTCOLOR, 0, static_cast<LPARAM>(p.text));
        SendMessageW(h, TVM_SETITEMHEIGHT, static_cast<WPARAM>(is_fluent(current_style()) ? px(26) & ~1 : -1), 0);
    }
    return TRUE;
}

/// (Re)colours the window, its title bar, menu and controls.
void apply(HWND main) {
    const Palette& p = palette();
    // 20 dark title bar, 35 caption colour, 36 caption text (the last two are Windows 11 only, ignored elsewhere)
    const DWORD dark = is_light(current_style()) ? 0u : 1u;
    // Mica, the Windows 11 styles' title bar: the wallpaper under the window, blurred far and tinted, in place of
    // one colour. Windows 11 22H2 knows it; before that the attribute is refused and the bar keeps its colour.
    // Not for a window whose title bar continues a strip of its own, nor one without a title bar (their backdrop,
    // if any, is glass: look.h).
    const bool titled = (GetWindowLongPtrW(main, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
    const bool mica = titled && mica_wanted(current_style()) && GetPropW(main, kStripProp) == nullptr;
    constexpr DWORD kAsWindows = 0xFFFF'FFFFu; // DWMWA_COLOR_DEFAULT
    const DWORD backdrop = mica ? 2u : 1u;     // 38: DWMSBT_MAINWINDOW (Mica), DWMSBT_NONE
    const bool has_mica = titled && SUCCEEDED(DwmSetWindowAttribute(main, 38, &backdrop, sizeof(backdrop))) && mica;
    const bool luna = is_xp_luna(current_style());
    const DWORD caption = has_mica ? kAsWindows : GetPropW(main, kStripProp) != nullptr ? strip_colour() : luna ? rgb(0, 82, 160) : p.bg;
    const DWORD caption_text = luna ? rgb(255, 255, 255) : p.text;
    (void)DwmSetWindowAttribute(main, 20, &dark, sizeof(dark));
    (void)DwmSetWindowAttribute(main, 35, &caption, sizeof(caption));
    (void)DwmSetWindowAttribute(main, 36, &caption_text, sizeof(caption_text));
    if (luna && titled) {
        // Luna uses crisp, square window corners and a blue frame rather than Windows 11's rounded outline.
        constexpr DWORD kSquareCorners = 1; // DWMWCP_DONOTROUND
        const DWORD frame = rgb(0, 82, 160);
        (void)DwmSetWindowAttribute(main, 33, &kSquareCorners, sizeof(kSquareCorners)); // DWMWA_WINDOW_CORNER_PREFERENCE
        (void)DwmSetWindowAttribute(main, 34, &frame, sizeof(frame)); // DWMWA_BORDER_COLOR
    } else if (titled) {
        constexpr DWORD kDefaultCorners = 0; // DWMWCP_DEFAULT
        constexpr DWORD kDefaultColour = 0xFFFF'FFFFu; // DWMWA_COLOR_DEFAULT
        (void)DwmSetWindowAttribute(main, 33, &kDefaultCorners, sizeof(kDefaultCorners));
        (void)DwmSetWindowAttribute(main, 34, &kDefaultColour, sizeof(kDefaultColour));
    }
    EnumChildWindows(main, style_child, 0);
    if (const HMENU bar = GetMenu(main)) {
        MENUINFO info = {};
        info.cbSize = sizeof(info);
        info.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
        info.hbrBack = brush();
        SetMenuInfo(bar, &info);
        DrawMenuBar(main);
    }
    RedrawWindow(main, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

struct FontSwap {
    HFONT old_font, new_font;
};

BOOL CALLBACK swap_font(HWND h, LPARAM lp) {
    const auto* swap = reinterpret_cast<const FontSwap*>(lp);
    if (reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0)) == swap->old_font) {
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(swap->new_font), TRUE);
    }
    return TRUE;
}

void restyle(HWND main) {
    reload_settings();
    if (g_font) {
        wil::unique_hfont old = std::move(g_font);
        const FontSwap swap{old.get(), ui_font()};
        EnumChildWindows(main, swap_font, reinterpret_cast<LPARAM>(&swap));
    } // the old font is deleted here, after every control let go of it
    apply(main);
}

std::wstring menu_label(ULONG_PTR index) {
    return index < g_menu_labels.size() ? g_menu_labels[index] : std::wstring();
}

void draw_menu(const DRAWITEMSTRUCT& d) {
    const Palette& p = palette();
    const std::wstring item = menu_label(d.itemData);
    const bool hot = (d.itemState & (ODS_SELECTED | ODS_HOTLIGHT)) != 0;
    if (is_fluent(current_style())) { // the mark of the pointed item is a rounded one, a little inside the menu
        fill(d.hDC, d.rcItem, p.bg);
        if (hot && !item.empty()) {
            round_rect(d.hDC, RECT{d.rcItem.left + px(3), d.rcItem.top + px(1), d.rcItem.right - px(3), d.rcItem.bottom - px(1)}, px(8), mix(p.bg, p.text, 0.08f));
        }
    } else {
        fill(d.hDC, d.rcItem, hot ? p.hover : p.bg);
    }
    if (item.empty()) {
        const LONG mid = (d.rcItem.top + d.rcItem.bottom) / 2;
        fill(d.hDC, RECT{d.rcItem.left, mid, d.rcItem.right, mid + 1}, p.line);
        return;
    }
    const std::size_t tab = item.find(L'\t');
    const std::wstring_view name = std::wstring_view(item).substr(0, tab);
    const std::wstring_view key = tab == std::wstring::npos ? std::wstring_view() : std::wstring_view(item).substr(tab + 1);
    const bool title = d.itemData < g_menu_titles.size() && g_menu_titles[d.itemData];
    const int side = is_fluent(current_style()) && !title ? px(12) : px(8);
    const RECT r{d.rcItem.left + side, d.rcItem.top, d.rcItem.right - side, d.rcItem.bottom};
    const auto old = wil::SelectObject(d.hDC, ui_font());
    const bool off = (d.itemState & (ODS_GRAYED | ODS_DISABLED)) != 0;
    label(d.hDC, name, r, off ? mix(p.bg, p.text, 0.38f) : p.text, DT_LEFT | DT_HIDEPREFIX);
    label(d.hDC, key, r, p.dim, DT_RIGHT | DT_NOPREFIX);
    if ((d.itemState & ODS_CHECKED) != 0) { // an owner-drawn item gets no tick from Windows
        glyph(d.hDC, L"\uE73E", RECT{r.right - px(16), r.top, r.right, r.bottom}, p.accent, 9);
    }
    if (d.itemData < g_menu_heads.size() && g_menu_heads[d.itemData]) {
        glyph(d.hDC, L"\uE76C", RECT{r.right - px(14), r.top, r.right, r.bottom}, p.dim, 8);
        ExcludeClipRect(d.hDC, d.rcItem.left, d.rcItem.top, d.rcItem.right, d.rcItem.bottom); // Windows' own arrow is black on any colour
    }
}

void measure_menu(HWND h, MEASUREITEMSTRUCT& m) {
    std::wstring item = menu_label(m.itemData);
    const bool separator = item.empty();
    if (const std::size_t tab = item.find(L'\t'); tab != std::wstring::npos) {
        item.replace(tab, 1, L"    ");
    }
    SIZE size = {};
    {
        const wil::unique_hdc_window dc(wil::window_dc(GetDC(h), h));
        const auto old = wil::SelectObject(dc.get(), ui_font());
        GetTextExtentPoint32W(dc.get(), item.c_str(), static_cast<int>(item.size()), &size);
    }
    const bool fluent = is_fluent(current_style());
    const bool title = m.itemData < g_menu_titles.size() && g_menu_titles[m.itemData];
    // the room at the end of a menu's line takes the tick of a switched-on item; a title in the bar needs none
    m.itemWidth = static_cast<UINT>(size.cx + (title ? px(16) : (fluent ? px(28) : px(16)) + px(14)));
    m.itemHeight = static_cast<UINT>(separator ? px(9) : size.cy + (fluent ? px(14) : px(8)));
}

/// A button as Windows 11 draws it: no edge until it is a real push button, a soft fill under the pointer, and
/// a short bar of the accent colour on the one that is chosen.
void draw_fluent_button(const NMCUSTOMDRAW& c, HWND h, Kind kind, bool pressed, float level, bool active, const std::wstring& caption) {
    const Palette& p = palette();
    const RECT rc = c.rc;
    const int radius = px(8); // GDI's number is the corner's whole width: 4 pixels of radius
    const auto tint = [&](float t) { return mix(p.bg, p.text, t); };
    const float glow = pressed ? 0.03f : level * 0.06f;
    const bool off = (c.uItemState & CDIS_DISABLED) != 0;
    const Colour ink_now = off ? tint(0.38f) : p.text;
    switch (kind) {
    case Kind::command: {
        fill(c.hdc, rc, p.bg);
        if (!off && (active || glow > 0.0f)) {
            round_rect(c.hdc, rc, radius, tint((active ? 0.06f : 0.0f) + glow));
        }
        const auto picture = static_cast<wchar_t>(reinterpret_cast<INT_PTR>(GetPropW(h, L"wincpp-glyph")));
        if (caption.empty() && picture != 0) {
            glyph(c.hdc, std::wstring_view(&picture, 1), rc, ink_now, 11);
            break;
        }
        int left = rc.left + px(12);
        if (picture != 0) {
            glyph(c.hdc, std::wstring_view(&picture, 1), RECT{rc.left + px(8), rc.top, rc.left + px(30), rc.bottom}, off ? ink_now : mix(p.text, p.accent, 0.55f), 11);
            left = rc.left + px(36);
        }
        label(c.hdc, caption, RECT{left, rc.top, rc.right - px(4), rc.bottom}, ink_now, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        break;
    }
    case Kind::nav: {
        fill(c.hdc, rc, p.bg);
        if (active || glow > 0.0f) {
            round_rect(c.hdc, rc, radius, tint((active ? 0.06f : 0.0f) + glow * 0.6f));
        }
        if (active) {
            const int middle = (rc.top + rc.bottom) / 2;
            round_rect(c.hdc, RECT{rc.left, middle - px(8), rc.left + px(3), middle + px(8)}, px(3), p.accent);
        }
        int left = rc.left + px(14);
        if (const auto picture = static_cast<wchar_t>(reinterpret_cast<INT_PTR>(GetPropW(h, L"wincpp-glyph"))); picture != 0) {
            glyph(c.hdc, std::wstring_view(&picture, 1), RECT{left, rc.top, left + px(20), rc.bottom}, p.text, 11);
            left += px(32);
        }
        label(c.hdc, caption, RECT{left, rc.top, rc.right - px(8), rc.bottom}, p.text, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        break;
    }
    case Kind::page:
    case Kind::tab: {
        fill(c.hdc, rc, p.bg);
        const RECT body{rc.left + px(2), rc.top + px(2), rc.right - px(2), rc.bottom - px(2)};
        if (active || glow > 0.0f) {
            round_rect(c.hdc, body, radius, tint((active ? 0.06f : 0.0f) + glow * 0.6f));
        }
        if (active) {
            const int middle = (rc.left + rc.right) / 2;
            round_rect(c.hdc, RECT{middle - px(9), rc.bottom - px(5), middle + px(9), rc.bottom - px(2)}, px(3), p.accent);
        }
        const bool closes = kind == Kind::tab;
        label(c.hdc, caption, RECT{rc.left + px(10), rc.top, rc.right - (closes ? px(30) : px(10)), rc.bottom}, active ? p.text : mix(p.dim, p.text, level),
            (closes ? DT_LEFT : DT_CENTER) | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (closes && (active || level > 0.0f)) {
            glyph(c.hdc, L"\uE8BB", RECT{rc.right - px(30), rc.top, rc.right - px(8), rc.bottom}, p.dim, 7);
        }
        break;
    }
    case Kind::flat:
    case Kind::flat_strip: {
        fill(c.hdc, rc, p.bg);
        if (!off && (active || glow > 0.0f)) {
            round_rect(c.hdc, rc, radius, tint((active ? 0.06f : 0.0f) + glow));
        }
        if (const auto picture = static_cast<wchar_t>(reinterpret_cast<INT_PTR>(GetPropW(h, L"wincpp-glyph"))); picture != 0) {
            glyph(c.hdc, std::wstring_view(&picture, 1), rc, ink_now, 10); // a picture of the icon font stands for the text
        } else {
            label(c.hdc, caption, rc, ink_now, DT_CENTER | DT_NOPREFIX);
        }
        break;
    }
    case Kind::accent: {
        fill(c.hdc, rc, p.bg);
        const Colour ink = ink_on(p.accent);
        round_rect(c.hdc, rc, radius, mix(p.accent, p.bg, pressed ? 0.2f : level * 0.1f));
        label(c.hdc, caption, rc, ink, DT_CENTER | DT_NOPREFIX);
        break;
    }
    default: {
        fill(c.hdc, rc, p.bg);
        const Colour edge = (c.uItemState & CDIS_FOCUS) != 0 ? p.accent : tint(0.12f);
        round_rect(c.hdc, rc, radius, control_face(glow), edge);
        label(c.hdc, caption, rc, pressed ? mix(p.text, p.bg, 0.25f) : p.text, DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (active) {
            const int middle = (rc.left + rc.right) / 2;
            round_rect(c.hdc, RECT{middle - px(9), rc.bottom - px(4), middle + px(9), rc.bottom - px(1)}, px(3), p.accent);
        }
        break;
    }
    }
}

/// Push buttons are drawn whole; other custom-draw notifications are left to the control.
std::optional<LRESULT> draw_button(const NMCUSTOMDRAW& c) {
    const HWND h = c.hdr.hwndFrom;
    if (c.dwDrawStage != CDDS_PREPAINT || class_of(h) != L"button") {
        return std::nullopt;
    }
    const LONG_PTR type = GetWindowLongPtrW(h, GWL_STYLE) & BS_TYPEMASK;
    if (is_xp_luna(current_style()) && type >= BS_CHECKBOX && type <= BS_AUTO3STATE) {
        const bool radio = type == BS_RADIOBUTTON || type == BS_AUTORADIOBUTTON;
        const bool off = !IsWindowEnabled(h);
        const LRESULT state = SendMessageW(h, BM_GETCHECK, 0, 0);
        const RECT rc = c.rc;
        const int side = px(13);
        const int top = rc.top + std::max(0, (rc.bottom - rc.top - side) / 2);
        const RECT mark{rc.left + px(2), top, rc.left + px(2) + side, top + side};
        const Colour ink = off ? rgb(128, 128, 128) : rgb(0, 0, 0);
        const bool hot = (c.uItemState & CDIS_HOT) != 0;
        fill(c.hdc, rc, rgb(236, 233, 216));
        if (radio) {
            round_rect(c.hdc, mark, side * 2, rgb(255, 255, 255), rgb(128, 128, 128));
            if (state == BST_CHECKED) {
                const RECT dot{mark.left + px(4), mark.top + px(4), mark.right - px(4), mark.bottom - px(4)};
                round_rect(c.hdc, dot, side, ink);
            }
        } else {
            fill(c.hdc, mark, rgb(255, 255, 255));
            fill(c.hdc, RECT{mark.left, mark.top, mark.right, mark.top + px(1)}, rgb(128, 128, 128));
            fill(c.hdc, RECT{mark.left, mark.top, mark.left + px(1), mark.bottom}, rgb(128, 128, 128));
            fill(c.hdc, RECT{mark.left + px(1), mark.bottom - px(1), mark.right, mark.bottom}, rgb(255, 255, 255));
            fill(c.hdc, RECT{mark.right - px(1), mark.top + px(1), mark.right, mark.bottom}, rgb(255, 255, 255));
            if (state == BST_CHECKED) {
                glyph(c.hdc, L"\uE73E", mark, ink, 8);
            } else if (state == BST_INDETERMINATE) {
                fill(c.hdc, RECT{mark.left + px(3), mark.top + px(5), mark.right - px(3), mark.top + px(8)}, ink);
            }
        }
        RECT words{mark.right + px(5), rc.top, rc.right, rc.bottom};
        label(c.hdc, text(h), words, ink, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        if ((c.uItemState & CDIS_FOCUS) != 0 && !off) {
            RECT focus = words;
            InflateRect(&focus, -px(1), -px(2));
            DrawFocusRect(c.hdc, &focus);
        }
        if (hot && !off) {
            // A subtle classic highlight, kept behind the mark and caption.
            // The next paint restores the normal face when the pointer leaves.
        }
        return CDRF_SKIPDEFAULT;
    }
    if (type != BS_PUSHBUTTON && type != BS_DEFPUSHBUTTON) {
        return std::nullopt;
    }
    const Palette& p = palette();
    const auto kind = static_cast<Kind>(reinterpret_cast<INT_PTR>(GetPropW(h, kKindProp)));
    const bool pressed = (c.uItemState & CDIS_SELECTED) != 0;
    const float level = hover_level(h, (c.uItemState & CDIS_HOT) != 0);
    const bool active = GetPropW(h, kActiveProp) != nullptr;
    const bool off = (c.uItemState & CDIS_DISABLED) != 0;
    const int radius = px(control_radius(current_style()));
    const std::wstring caption = text(h);
    const RECT rc = c.rc;
    const auto old = wil::SelectObject(c.hdc, reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0)));
    if (is_fluent(current_style())) {
        draw_fluent_button(c, h, kind, pressed, level, active, caption);
        return CDRF_SKIPDEFAULT;
    }
    switch (kind) {
    case Kind::nav:
    case Kind::page:
    case Kind::tab: {
        const Colour strip = strip_colour();
        fill(c.hdc, rc, strip);
        // the active tab runs on into the window below it
        if (active) {
            round_rect(c.hdc, RECT{rc.left, rc.top, rc.right, rc.bottom + radius}, radius, p.bg);
        } else if (level > 0.0f) {
            round_rect(c.hdc, RECT{rc.left, rc.top, rc.right, rc.bottom - px(4)}, radius, mix(strip, p.bg, level * 0.8f));
        }
        const Colour ink = active ? p.text : mix(p.dim, p.text, level);
        label(c.hdc, caption, RECT{rc.left + px(12), rc.top, rc.right - (kind == Kind::tab ? px(30) : px(12)), rc.bottom}, ink, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (kind == Kind::tab && (active || level > 0.0f)) {
            glyph(c.hdc, L"\uE8BB", RECT{rc.right - px(30), rc.top, rc.right - px(8), rc.bottom}, p.dim, 7);
        }
        break;
    }
    case Kind::flat:
    case Kind::command:
    case Kind::flat_strip: {
        const Colour base = kind == Kind::flat_strip ? strip_colour() : p.bg;
        fill(c.hdc, rc, base);
        const float t = pressed ? 1.0f : level;
        if (t > 0.0f || active) {
            round_rect(c.hdc, rc, radius, mix(base, p.hover, active ? 1.0f : t));
        }
        label(c.hdc, caption, rc, p.text, DT_CENTER | DT_NOPREFIX);
        break;
    }
    case Kind::accent: {
        fill(c.hdc, rc, p.bg);
        const Colour ink = ink_on(p.accent);
        round_rect(c.hdc, rc, radius, mix(p.accent, ink, pressed ? 0.25f : level * 0.14f));
        label(c.hdc, caption, rc, ink, DT_CENTER | DT_NOPREFIX);
        break;
    }
    default: {
        if (is_xp_luna(current_style())) {
            // Classic Luna push buttons use a warm, square face and a two-tone 3D edge.
            const Colour face = off ? rgb(236, 233, 216) : level > 0.0f ? rgb(255, 255, 244) : rgb(236, 233, 216);
            const Colour light = pressed ? rgb(128, 128, 128) : rgb(255, 255, 255);
            const Colour dark = pressed ? rgb(255, 255, 255) : rgb(128, 128, 128);
            fill(c.hdc, rc, rgb(236, 233, 216));
            fill(c.hdc, RECT{rc.left, rc.top, rc.right, rc.top + px(1)}, light);
            fill(c.hdc, RECT{rc.left, rc.top, rc.left + px(1), rc.bottom}, light);
            fill(c.hdc, RECT{rc.left + px(1), rc.bottom - px(1), rc.right, rc.bottom}, dark);
            fill(c.hdc, RECT{rc.right - px(1), rc.top + px(1), rc.right, rc.bottom}, dark);
            RECT inside{rc.left + px(2), rc.top + px(2), rc.right - px(2), rc.bottom - px(2)};
            fill(c.hdc, inside, pressed ? rgb(220, 216, 200) : face);
            if ((c.uItemState & CDIS_FOCUS) != 0 && !off) {
                RECT focus = inside;
                InflateRect(&focus, -px(4), -px(3));
                DrawFocusRect(c.hdc, &focus);
            }
            label(c.hdc, caption, inside, off ? rgb(128, 128, 128) : rgb(0, 0, 0), DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            break;
        }
        Colour border = (c.uItemState & CDIS_FOCUS) != 0 ? p.accent : p.line;
        if (level > 0.0f) {
            border = mix(border, p.accent, level * 0.6f);
        }
        fill(c.hdc, rc, p.bg);
        round_rect(c.hdc, rc, radius, pressed ? p.active : mix(p.bg, p.active, level), border);
        label(c.hdc, caption, rc, p.text, DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (active) {
            fill(c.hdc, RECT{rc.left + px(8), rc.bottom - px(3), rc.right - px(8), rc.bottom - px(1)}, p.accent);
        }
        break;
    }
    }
    return CDRF_SKIPDEFAULT;
}

/// A tree's rows in the Windows 11 look: the chosen one has a rounded mark over the whole row with a bar of the
/// accent colour, the one under the pointer a fainter mark. The other looks leave the tree to Windows.
std::optional<LRESULT> draw_tree(const NMTVCUSTOMDRAW& c) {
    const HWND tree = c.nmcd.hdr.hwndFrom;
    if (!is_fluent(current_style()) || class_of(tree) != L"systreeview32") {
        return std::nullopt;
    }
    if (c.nmcd.dwDrawStage == CDDS_PREPAINT) {
        return CDRF_NOTIFYITEMDRAW;
    }
    const RECT row = c.nmcd.rc;
    if (c.nmcd.dwDrawStage != CDDS_ITEMPREPAINT || row.bottom <= row.top) {
        return std::nullopt;
    }
    const auto item = reinterpret_cast<HTREEITEM>(c.nmcd.dwItemSpec);
    RECT words = {};
    *reinterpret_cast<HTREEITEM*>(&words) = item; // the message takes the item in the rectangle it fills
    wchar_t name[260] = {};
    TVITEMW facts = {};
    facts.mask = TVIF_TEXT | TVIF_CHILDREN | TVIF_STATE;
    facts.hItem = item;
    facts.stateMask = TVIS_EXPANDED | TVIS_SELECTED;
    facts.pszText = name;
    facts.cchTextMax = static_cast<int>(std::size(name));
    if (!SendMessageW(tree, TVM_GETITEMRECT, TRUE, reinterpret_cast<LPARAM>(&words)) || !SendMessageW(tree, TVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&facts))) {
        return std::nullopt;
    }
    name[std::size(name) - 1] = L'\0';
    const Palette& p = palette();
    fill(c.nmcd.hdc, row, p.bg);
    const RECT mark{row.left + px(4), row.top + 1, row.right - px(4), row.bottom - 1};
    if ((facts.state & TVIS_SELECTED) != 0) {
        round_rect(c.nmcd.hdc, mark, px(8), mix(p.bg, p.text, GetFocus() == tree ? 0.1f : 0.07f));
        const int middle = (row.top + row.bottom) / 2;
        round_rect(c.nmcd.hdc, RECT{mark.left, middle - px(8), mark.left + px(3), middle + px(8)}, px(3), p.accent);
    } else if ((c.nmcd.uItemState & CDIS_HOT) != 0) {
        round_rect(c.nmcd.hdc, mark, px(8), mix(p.bg, p.text, 0.045f));
    }
    const int indent = static_cast<int>(SendMessageW(tree, TVM_GETINDENT, 0, 0));
    if (facts.cChildren != 0) {
        glyph(c.nmcd.hdc, (facts.state & TVIS_EXPANDED) != 0 ? L"\uE70D" : L"\uE76C", RECT{words.left - indent + px(3), row.top, words.left + px(3), row.bottom}, p.dim, 6);
    }
    const auto old = wil::SelectObject(c.nmcd.hdc, reinterpret_cast<HFONT>(SendMessageW(tree, WM_GETFONT, 0, 0)));
    label(c.nmcd.hdc, facts.pszText != nullptr ? facts.pszText : name, RECT{words.left + px(2), row.top, row.right - px(8), row.bottom}, p.text, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
    return CDRF_SKIPDEFAULT;
}

/// A slider in the Windows 11 look: a thin rounded track, filled with the accent colour up to a round knob.
std::optional<LRESULT> draw_slider(const NMCUSTOMDRAW& c) {
    const HWND bar = c.hdr.hwndFrom;
    if (!is_fluent(current_style()) || class_of(bar) != L"msctls_trackbar32" || (GetWindowLongPtrW(bar, GWL_STYLE) & TBS_VERT) != 0) {
        return std::nullopt;
    }
    if (c.dwDrawStage == CDDS_PREPAINT) {
        return CDRF_NOTIFYITEMDRAW;
    }
    if (c.dwDrawStage != CDDS_ITEMPREPAINT) {
        return std::nullopt;
    }
    const Palette& p = palette();
    RECT knob = {}, track = {};
    SendMessageW(bar, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&knob));
    SendMessageW(bar, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&track));
    const int centre = (knob.left + knob.right) / 2, middle = (knob.top + knob.bottom) / 2;
    if (c.dwItemSpec == TBCD_CHANNEL) {
        round_rect(c.hdc, RECT{track.left, middle - px(2), track.right, middle + px(2)}, px(4), mix(p.bg, p.text, 0.3f));
        if (centre - track.left >= px(4)) {
            round_rect(c.hdc, RECT{track.left, middle - px(2), centre, middle + px(2)}, px(4), p.accent);
        }
    } else if (c.dwItemSpec == TBCD_THUMB) {
        const int half = px(9), dot = (c.uItemState & (CDIS_HOT | CDIS_SELECTED)) != 0 ? px(6) : px(5);
        round_rect(c.hdc, RECT{centre - half, middle - half, centre + half, middle + half}, half * 2, is_light(current_style()) ? rgb(255, 255, 255) : rgb(69, 69, 69),
            mix(p.bg, p.text, 0.16f));
        round_rect(c.hdc, RECT{centre - dot, middle - dot, centre + dot, middle + dot}, dot * 2, p.accent);
    }
    return CDRF_SKIPDEFAULT; // no ticks
}

constexpr wchar_t kPaintsItself[] = L"WinCppPaintsItself";

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == settings_message() && msg != 0) {
        restyle(h);
        return DefSubclassProc(h, msg, wp, lp); // on to the window itself: it may have more to do than new colours
    }
    switch (msg) {
    case WM_NCPAINT:
    case WM_NCACTIVATE: {
        // Windows draws a light line under a menu bar, whatever the colours: painted over in the window's colour
        const LRESULT result = DefSubclassProc(h, msg, wp, lp);
        MENUBARINFO bar = {sizeof(bar)};
        if (GetMenu(h) != nullptr && GetMenuBarInfo(h, OBJID_MENU, 0, &bar)) {
            RECT window = {};
            GetWindowRect(h, &window);
            const RECT line{bar.rcBar.left - window.left, bar.rcBar.bottom - window.top, bar.rcBar.right - window.left, bar.rcBar.bottom - window.top + 1};
            if (const HDC dc = GetWindowDC(h); dc != nullptr) {
                FillRect(dc, &line, brush());
                ReleaseDC(h, dc);
            }
        }
        return result;
    }
    case WM_ERASEBKGND: {
        if (GetPropW(h, kPaintsItself) != nullptr) {
            return 1;
        }
        RECT r = {};
        GetClientRect(h, &r);
        FillRect(reinterpret_cast<HDC>(wp), &r, brush());
        return 1;
    }
    case WM_CTLCOLOREDIT:
        if (is_fluent(current_style())) {
            SetTextColor(reinterpret_cast<HDC>(wp), palette().text);
            SetBkColor(reinterpret_cast<HDC>(wp), field_colour());
            return reinterpret_cast<LRESULT>(field_brush());
        }
        [[fallthrough]];
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
        SetTextColor(reinterpret_cast<HDC>(wp), palette().text);
        SetBkColor(reinterpret_cast<HDC>(wp), palette().bg);
        return reinterpret_cast<LRESULT>(brush());
    case WM_MEASUREITEM:
        if (auto* m = reinterpret_cast<MEASUREITEMSTRUCT*>(lp); m != nullptr && m->CtlType == ODT_MENU) {
            measure_menu(h, *m);
            return TRUE;
        }
        break;
    case WM_DRAWITEM:
        if (const auto* d = reinterpret_cast<const DRAWITEMSTRUCT*>(lp); d != nullptr && d->CtlType == ODT_MENU) {
            draw_menu(*d);
            return TRUE;
        }
        break;
    case WM_NOTIFY:
        if (const auto* n = reinterpret_cast<const NMHDR*>(lp); n != nullptr && n->code == NM_CUSTOMDRAW) {
            if (const auto done = draw_button(*reinterpret_cast<const NMCUSTOMDRAW*>(lp))) {
                return *done;
            }
            if (const auto done = draw_slider(*reinterpret_cast<const NMCUSTOMDRAW*>(lp))) {
                return *done;
            }
            if (const auto done = draw_tree(*reinterpret_cast<const NMTVCUSTOMDRAW*>(lp))) {
                return *done;
            }
        }
        break;
    case WM_NCDESTROY:
        RemovePropW(h, kPaintsItself);
        RemoveWindowSubclass(h, window_proc, 1);
        break;
    default:
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

} // namespace

HFONT ui_font() {
    if (!g_font) {
        g_font = make_font(font_face(current_style()), 9);
    }
    return g_font.get();
}

Colour text_box_colour() {
    return field_colour();
}

bool own_scroll_wanted(Style style) {
    wchar_t value[8] = {};
    const DWORD n = GetEnvironmentVariableW(L"WINCPP_SCROLL", value, 8);
    return is_fluent(style) && !(n == 7 && std::wstring_view(value) == L"windows");
}

bool mica_wanted(Style style) {
    wchar_t value[8] = {};
    const DWORD n = GetEnvironmentVariableW(L"WINCPP_MICA", value, 8);
    return is_fluent(style) && !(n == 3 && std::wstring_view(value) == L"off");
}

Colour strip_colour() {
    if (is_fluent(current_style())) {
        return palette().bg; // Windows 11 has one surface: the pages' strip is part of the window
    }
    return mix(palette().bg, 0, is_light(current_style()) ? 0.06f : 0.3f);
}

void hook_theme(HWND main) {
    SetWindowSubclass(main, window_proc, 1, 0);
}

void paints_itself(HWND main) {
    SetPropW(main, kPaintsItself, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(1)));
}

void attach_theme(HWND main) {
    hook_theme(main);
    apply(main);
}

void strip_caption(HWND main) {
    SetPropW(main, kStripProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(1)));
}

void set_menu(HWND h, std::span<const Menu> menus) {
    show_menu(h, make_menu(menus));
}

void show_menu(HWND h, HMENU menu) {
    hook_theme(h);
    MENUINFO info = {};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
    info.hbrBack = brush();
    SetMenuInfo(menu, &info); // a bar put in after the theme was attached would stay white
    SetMenu(h, menu);
    DrawMenuBar(h);
}

void rest_memory() {
    const auto ours = [](HWND window) {
        DWORD process = 0;
        return window != nullptr && GetWindowThreadProcessId(window, &process) != 0 && process == GetCurrentProcessId();
    };
    POINT pointer{};
    if (ours(GetForegroundWindow()) || (GetCursorPos(&pointer) && ours(WindowFromPoint(pointer)))) {
        return;
    }
    gpu::rest();
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

void popup(HMENU menu, HWND owner, int x, int y) {
    MENUINFO info = {};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
    info.hbrBack = brush();
    SetMenuInfo(menu, &info);
    TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_TOPALIGN, x, y, 0, owner, nullptr);
}

std::optional<std::size_t> pick(HWND owner, std::span<const std::wstring> items, std::optional<std::size_t> current, int x, int y) {
    hook_theme(owner);
    const std::size_t before = g_menu_labels.size();
    const wil::unique_hmenu menu(CreatePopupMenu());
    for (std::size_t i = 0; i < items.size(); ++i) {
        g_menu_labels.push_back((current == i ? L"\x2713  " : L"     ") + items[i]);
        AppendMenuW(menu.get(), MF_OWNERDRAW, static_cast<UINT_PTR>(i + 1), reinterpret_cast<LPCWSTR>(g_menu_labels.size() - 1));
    }
    MENUINFO info = {};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = brush();
    SetMenuInfo(menu.get(), &info);
    const int picked = TrackPopupMenu(menu.get(), TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_NONOTIFY, x, y, 0, owner, nullptr);
    g_menu_labels.resize(before); // the menu is gone, and its labels with it
    return picked > 0 ? std::optional<std::size_t>(static_cast<std::size_t>(picked - 1)) : std::nullopt;
}

namespace {

void fill_menu(HMENU menu, std::span<const MenuLine> items) {
    for (const MenuLine& item : items) {
        g_menu_labels.push_back(item.label);
        g_menu_heads.resize(g_menu_labels.size(), false);
        const auto data = reinterpret_cast<LPCWSTR>(g_menu_labels.size() - 1);
        if (item.label.empty()) {
            AppendMenuW(menu, MF_OWNERDRAW | MF_SEPARATOR, 0, data);
        } else if (!item.more.empty()) {
            g_menu_heads.back() = true;
            const HMENU sub = CreatePopupMenu(); // the menu it is put into destroys it
            fill_menu(sub, item.more);
            AppendMenuW(menu, MF_OWNERDRAW | MF_POPUP, reinterpret_cast<UINT_PTR>(sub), data);
        } else {
            AppendMenuW(menu, MF_OWNERDRAW | (item.ticked ? MF_CHECKED : 0U), item.id, data);
        }
    }
}

} // namespace

UINT choose(HWND owner, std::span<const MenuLine> items, int x, int y) {
    hook_theme(owner);
    const std::size_t before = g_menu_labels.size();
    const wil::unique_hmenu menu(CreatePopupMenu());
    fill_menu(menu.get(), items);
    MENUINFO info = {};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
    info.hbrBack = brush();
    SetMenuInfo(menu.get(), &info);
    const int picked = TrackPopupMenu(menu.get(), TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_NONOTIFY, x, y, 0, owner, nullptr);
    g_menu_labels.resize(before); // the menu is gone, and its labels with it
    g_menu_heads.resize(std::min(g_menu_heads.size(), before));
    return picked > 0 ? static_cast<UINT>(picked) : 0U;
}

HMENU make_menu(std::span<const Menu> menus) {
    const auto remember = [](const std::wstring& item, bool title = false) {
        g_menu_labels.push_back(item);
        g_menu_titles.resize(g_menu_labels.size(), false);
        g_menu_titles.back() = title;
        return reinterpret_cast<LPCWSTR>(g_menu_labels.size() - 1);
    };
    const HMENU bar = CreateMenu();
    for (const Menu& menu : menus) {
        const HMENU popup = CreatePopupMenu();
        for (const MenuItem& item : menu.items) {
            AppendMenuW(popup, MF_OWNERDRAW | (item.id == 0 ? MF_SEPARATOR : 0u), item.id, remember(item.id == 0 ? std::wstring() : item.label));
        }
        AppendMenuW(bar, MF_POPUP | MF_OWNERDRAW, reinterpret_cast<UINT_PTR>(popup), remember(menu.title, true));
    }
    return bar;
}

} // namespace wincpp::ui
