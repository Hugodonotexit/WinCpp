// wincpp-switch: the window switcher on Alt+Tab. It stays in the background. Alt+Tab opens a card with a cell for
// every window, each with its picture; Tab goes on to the next one (Shift+Tab back, the arrows any way), and letting
// go of Alt brings the marked window to the front. Esc calls it off, Del closes the marked window, a click picks one.
//
// Alt+Tab is a key of Explorer's while Explorer runs: Windows refuses it to anybody else then, and this program
// keeps asking every few seconds. Where Explorer is not the shell the key is free, and without this program Windows
// falls back to a plain row of icons.
//
// wincpp-switch --stay   for a look: the card is shown at once and takes neither the key nor the keyboard, and a
//                        click on it ends the program. WINCPP_SWITCH_TRIAL=1 shows sample cells in place of the
//                        windows that are open.

#include "switchapp.h"

#include <algorithm>
#include <string>
#include <vector>

#include <windows.h>

#include <windowsx.h>

#include <dwmapi.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/processes.h>
#include <wincpp/together.h>
#include <wincpp/text.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

#include "barcore.h"
#include "switchcore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace sw = wincpp::switcher;
namespace tb = wincpp::taskbar;

namespace {

constexpr wchar_t kClass[] = L"WinCppSwitch";
constexpr int kNext = 1, kPrevious = 2;  // the hot keys
constexpr UINT_PTR kKeys = 1, kAlt = 2;  // kKeys: asks for Alt+Tab again; kAlt: looks whether Alt is still held
constexpr int kCellWide = 236, kTitle = 32, kPicture = 140, kRim = 8;

struct Entry {
    HWND window = nullptr; // null: a sample cell
    std::wstring title;
    HICON icon = nullptr;          // the window's own: not ours to destroy
    HTHUMBNAIL picture = nullptr;  // drawn by Windows into the cell
    bool minimized = false;        // nothing to take a picture of
};

struct {
    HWND main = nullptr;
    std::vector<Entry> windows;
    sw::Grid grid;
    sw::Box screen;
    std::size_t selected = 0;
    HWND before = nullptr; // the window that had the keyboard when the card opened
    POINT pointer{};       // where the pointer lay then: it picks a cell only once it has moved
    bool open = false, keys = false;
    bool stay = false; // --stay: for a look; no key is taken and no window is brought forward
} g;

sw::Sizes sizes() {
    return {px(kCellWide), px(kTitle + kPicture + kRim), px(8), px(12)};
}

tb::WindowFacts facts_of(HWND h) {
    tb::WindowFacts out;
    out.visible = IsWindowVisible(h) != FALSE;
    out.owned = GetWindow(h, GW_OWNER) != nullptr;
    const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    out.tool_window = (ex & WS_EX_TOOLWINDOW) != 0;
    out.app_window = (ex & WS_EX_APPWINDOW) != 0;
    out.no_activate = (ex & WS_EX_NOACTIVATE) != 0;
    DWORD cloaked = 0;
    out.cloaked = SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0;
    wchar_t name[128] = {};
    GetClassNameW(h, name, static_cast<int>(std::size(name)));
    out.class_name = name;
    return out;
}

/// Read from what Windows keeps of the title: a window that hangs is not asked.
std::wstring title_of(HWND h) {
    wchar_t text[256] = {};
    const int length = InternalGetWindowText(h, text, static_cast<int>(std::size(text)));
    return std::wstring(text, static_cast<std::size_t>(std::max(length, 0)));
}

HICON icon_of(HWND h) {
    for (const WPARAM kind : {static_cast<WPARAM>(ICON_BIG), static_cast<WPARAM>(ICON_SMALL2), static_cast<WPARAM>(ICON_SMALL)}) {
        DWORD_PTR icon = 0; // a hung window must not hold the card back
        if (SendMessageTimeoutW(h, WM_GETICON, kind, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 30, &icon) != 0 && icon != 0) {
            return reinterpret_cast<HICON>(icon);
        }
    }
    if (const auto of_class = reinterpret_cast<HICON>(GetClassLongPtrW(h, GCLP_HICON))) {
        return of_class;
    }
    return LoadIconW(nullptr, IDI_APPLICATION);
}

BOOL CALLBACK collect(HWND h, LPARAM) {
    if (h == g.main || g.windows.size() >= 200) {
        return TRUE;
    }
    tb::WindowFacts facts = facts_of(h);
    std::wstring title = title_of(h);
    facts.has_title = !title.empty();
    if (tb::has_button(facts)) {
        g.windows.push_back({h, std::move(title), icon_of(h), nullptr, IsIconic(h) != FALSE});
    }
    return TRUE;
}

RECT rect_of(const sw::Box& box) noexcept {
    return {box.left, box.top, box.right, box.bottom};
}

/// The room in a cell for the window's picture.
sw::Box picture_room(const sw::Box& cell) {
    return {cell.left + px(kRim), cell.top + px(kTitle), cell.right - px(kRim), cell.bottom - px(kRim)};
}

/// Windows draws each window's picture into its cell, and none for a cell in a row that does not show.
void place_pictures() {
    for (std::size_t i = 0; i < g.windows.size(); ++i) {
        Entry& entry = g.windows[i];
        if (entry.window == nullptr || entry.minimized) {
            continue;
        }
        const auto cell = sw::cell(g.grid, i);
        if (cell && entry.picture == nullptr && FAILED(DwmRegisterThumbnail(g.main, entry.window, &entry.picture))) {
            entry.picture = nullptr;
        }
        if (entry.picture == nullptr) {
            continue;
        }
        DWM_THUMBNAIL_PROPERTIES how = {};
        how.dwFlags = DWM_TNP_VISIBLE;
        how.fVisible = cell ? TRUE : FALSE;
        SIZE size{};
        if (cell && SUCCEEDED(DwmQueryThumbnailSourceSize(entry.picture, &size))) {
            how.dwFlags |= DWM_TNP_RECTDESTINATION;
            how.rcDestination = rect_of(sw::fit(size.cx, size.cy, picture_room(*cell)));
        }
        DwmUpdateThumbnailProperties(entry.picture, &how);
    }
}

void lay_out() {
    g.grid = sw::lay_out(g.windows.size(), g.selected, g.screen, sizes());
}

void select(std::size_t index) {
    if (index >= g.windows.size() || index == g.selected) {
        return;
    }
    const std::size_t first = g.grid.first_row;
    g.selected = index;
    lay_out();
    if (g.grid.first_row != first) {
        place_pictures();
    }
    InvalidateRect(g.main, nullptr, FALSE);
}

void close_card() {
    KillTimer(g.main, kAlt);
    g.open = false;
    for (Entry& entry : g.windows) {
        if (entry.picture != nullptr) {
            DwmUnregisterThumbnail(entry.picture);
        }
    }
    g.windows.clear();
    ShowWindow(g.main, SW_HIDE);
}

void show_card() {
    POINT at{};
    GetCursorPos(&at);
    MONITORINFO info{sizeof(info)};
    const HMONITOR screen = g.before != nullptr ? MonitorFromWindow(g.before, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    if (GetMonitorInfoW(screen, &info) == 0) {
        return;
    }
    g.screen = {info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom};
    lay_out();
    g.pointer = at;
    g.open = true;
    const sw::Box& box = g.grid.box;
    SetWindowPos(g.main, HWND_TOPMOST, box.left, box.top, box.width(), box.height(), SWP_SHOWWINDOW | (g.stay ? SWP_NOACTIVATE : 0U));
    round_window(g.main, true);
    place_pictures();
    InvalidateRect(g.main, nullptr, FALSE);
    if (!g.stay) {
        SetForegroundWindow(g.main); // allowed: the hot key was ours
        SetFocus(g.main);
        SetTimer(g.main, kAlt, 30, nullptr);
    }
}

void open(bool backwards) {
    g.before = GetForegroundWindow();
    g.windows.clear();
    EnumWindows(collect, 0);
    if (g.windows.empty()) {
        return;
    }
    // Windows lists them from the front, but a window that stays on top comes before the one that has the keyboard
    const auto front = std::find_if(g.windows.begin(), g.windows.end(), [](const Entry& entry) { return entry.window == g.before; });
    if (front != g.windows.end()) {
        std::rotate(g.windows.begin(), front, front + 1);
    }
    g.selected = sw::first_pick(g.windows.size(), front != g.windows.end(), backwards);
    show_card();
}

/// The marked window comes to the front.
void commit() {
    if (g.stay) {
        return;
    }
    const HWND target = g.selected < g.windows.size() ? g.windows[g.selected].window : nullptr;
    close_card();
    if (target != nullptr && IsWindow(target) != 0) {
        if (IsIconic(target) != 0) {
            ShowWindow(target, SW_RESTORE);
        }
        SetForegroundWindow(target);
    }
}

/// Called off: the window that had the keyboard has it again.
void cancel() {
    const HWND before = g.before;
    close_card();
    if (before != nullptr && IsWindow(before) != 0) {
        SetForegroundWindow(before);
    }
}

/// Del: the marked window is asked to close, as its own cross asks it, and leaves the card.
void close_marked() {
    if (g.selected >= g.windows.size()) {
        return;
    }
    Entry& entry = g.windows[g.selected];
    if (entry.window != nullptr) {
        PostMessageW(entry.window, WM_SYSCOMMAND, SC_CLOSE, 0);
    }
    if (entry.picture != nullptr) {
        DwmUnregisterThumbnail(entry.picture);
    }
    g.windows.erase(g.windows.begin() + static_cast<std::ptrdiff_t>(g.selected));
    if (g.windows.empty()) {
        cancel();
        return;
    }
    g.selected = std::min(g.selected, g.windows.size() - 1);
    lay_out();
    const sw::Box& box = g.grid.box;
    SetWindowPos(g.main, HWND_TOPMOST, box.left, box.top, box.width(), box.height(), SWP_NOACTIVATE);
    place_pictures();
    InvalidateRect(g.main, nullptr, FALSE);
}

void key(WPARAM vk) {
    switch (vk) {
    case VK_ESCAPE:
        cancel();
        break;
    case VK_RETURN:
    case VK_SPACE:
        commit();
        break;
    case VK_DELETE:
        close_marked();
        break;
    case VK_RIGHT:
        select(sw::step(g.selected, g.windows.size(), g.grid.columns, sw::Move::next));
        break;
    case VK_LEFT:
        select(sw::step(g.selected, g.windows.size(), g.grid.columns, sw::Move::previous));
        break;
    case VK_UP:
        select(sw::step(g.selected, g.windows.size(), g.grid.columns, sw::Move::up));
        break;
    case VK_DOWN:
        select(sw::step(g.selected, g.windows.size(), g.grid.columns, sw::Move::down));
        break;
    default:
        break;
    }
}

/// Alt+Tab and Alt+Shift+Tab, both or neither. Refused while Explorer holds them.
void ask_for_keys() {
    if (g.keys || g.stay) {
        return;
    }
    if (RegisterHotKey(g.main, kNext, MOD_ALT, VK_TAB) == 0) {
        return;
    }
    if (RegisterHotKey(g.main, kPrevious, MOD_ALT | MOD_SHIFT, VK_TAB) == 0) {
        UnregisterHotKey(g.main, kNext);
        return;
    }
    g.keys = true;
    KillTimer(g.main, kKeys); // ours from now on, until the program ends
}

void draw(HDC dc, const RECT& all) {
    const Palette& p = palette();
    round_rect(dc, all, 0, p.bg, p.line);
    const auto font = wil::SelectObject(dc, ui_font());
    for (std::size_t i = 0; i < g.windows.size(); ++i) {
        const auto cell = sw::cell(g.grid, i);
        if (!cell) {
            continue;
        }
        const Entry& entry = g.windows[i];
        const RECT r = rect_of(*cell);
        if (i == g.selected) {
            round_rect(dc, r, px(10), p.hover, p.accent);
        }
        const int small_icon = px(16);
        DrawIconEx(dc, r.left + px(kRim), r.top + (px(kTitle) - small_icon) / 2, entry.icon, small_icon, small_icon, 0, nullptr, DI_NORMAL);
        label(dc, entry.title, RECT{r.left + px(kRim) + small_icon + px(8), r.top, r.right - px(kRim), r.top + px(kTitle)}, p.text, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (entry.picture == nullptr) { // minimized, or Windows gave no picture: the icon stands for the window
            const sw::Box room = picture_room(*cell);
            const int big = px(48);
            DrawIconEx(dc, room.left + (room.width() - big) / 2, room.top + (room.height() - big) / 2, entry.icon, big, big, 0, nullptr, DI_NORMAL);
        }
    }
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT:
        paint_buffered(h, draw);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_HOTKEY:
        if (!g.open) {
            open(wp == kPrevious);
        } else {
            select(sw::step(g.selected, g.windows.size(), g.grid.columns, wp == kPrevious ? sw::Move::previous : sw::Move::next));
        }
        return 0;
    case WM_TIMER:
        if (wp == kKeys) {
            ask_for_keys();
        } else if (wp == kAlt && g.open && GetAsyncKeyState(VK_MENU) >= 0) {
            commit(); // Alt was let go
        }
        return 0;
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN:
        if (g.open && !g.stay) {
            key(wp);
        }
        return 0; // with Alt held every key is a "system" key: none of them opens a window menu here
    case WM_SYSKEYUP:
    case WM_SYSCHAR:
    case WM_KEYUP:
    case WM_CHAR:
        return 0;
    case WM_MOUSEACTIVATE:
        return g.stay ? MA_NOACTIVATE : MA_ACTIVATE;
    case WM_MOUSEMOVE: {
        POINT at{};
        GetCursorPos(&at);
        if (g.open && (at.x != g.pointer.x || at.y != g.pointer.y)) { // a pointer that only lies there picks nothing
            g.pointer = at;
            if (const auto over = sw::at(g.grid, GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) {
                select(*over);
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g.stay) {
            DestroyWindow(h);
        } else if (const auto over = sw::at(g.grid, GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); g.open && over) {
            g.selected = *over;
            commit();
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && g.open && !g.stay) {
            close_card(); // another window took the front by itself: it keeps it
        }
        return 0;
    case WM_DESTROY:
        if (g.keys) {
            UnregisterHotKey(h, kNext);
            UnregisterHotKey(h, kPrevious);
        }
        together::leave(); // the loop is shared with the other programs that wait in the background
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

int wincpp::switcher::start(HINSTANCE instance, const wchar_t* arguments) {
    if (const auto code = start_from_task(arguments != nullptr ? arguments : L"", together::kQuiet)) {
        return *code; // the sign-in task: the program starts beside it
    }
    apply_configured_language();
    const std::wstring_view rest = arguments != nullptr ? arguments : L"";
    if (!rest.empty() && rest != L"--stay") {
        info(nullptr, t(Text::switch_usage));
        return 2;
    }
    if (FindWindowW(kClass, nullptr) != nullptr) {
        return 0; // one is enough
    }
    g.stay = rest == L"--stay";
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon();
    wc.lpszClassName = kClass;
    if (RegisterClassW(&wc) == 0) {
        return 1;
    }
    const DWORD ex = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | (g.stay ? WS_EX_NOACTIVATE : 0U);
    g.main = CreateWindowExW(ex, kClass, std::wstring(t(Text::switch_title)).c_str(), WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (g.main == nullptr) {
        return 1;
    }
    if (g.stay) {
        if (GetEnvironmentVariableW(L"WINCPP_SWITCH_TRIAL", nullptr, 0) != 0) {
            // sample cells for a look at the card, in place of the windows that are open
            for (int i = 1; i <= 7; ++i) {
                g.windows.push_back({nullptr, std::wstring(t(Text::switch_title)) + L" " + std::to_wstring(i), LoadIconW(nullptr, IDI_APPLICATION), nullptr, false});
            }
            g.selected = 1;
            show_card();
        } else {
            open(false);
        }
        if (!g.open) {
            return 0; // no window to show
        }
    } else {
        ask_for_keys();
        if (!g.keys) {
            SetTimer(g.main, kKeys, 3000, nullptr);
        }
    }
    return together::loop();
}
