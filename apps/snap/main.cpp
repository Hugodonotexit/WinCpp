// wincpp-snap: window snapping. It stays in the background; while a window is dragged to the top of a screen a
// card with layouts drops down there, and letting go over one of its zones puts the window into that part of the
// screen. Where Windows 11 shows its own such card (Explorer is running and the setting is on) this one keeps out
// of the way.

#include "snapapp.h"
#include <optional>
#include <string>

#include <windows.h>

#include <dwmapi.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/together.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

#include "snapcore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace sn = wincpp::snap;

namespace {

constexpr wchar_t kClass[] = L"WinCppSnap", kShadeClass[] = L"WinCppSnapShade";
constexpr UINT_PTR kWatch = 1, kAgain = 2;
constexpr int kReach = 150; // the card comes when the pointer is this near the top of the screen

struct {
    HWND main = nullptr;   // the card
    HWND shade = nullptr;  // shows where the window would go
    HWND moving = nullptr; // the window that is being dragged
    HWND placed = nullptr; // the one that was just put into a zone: its place is checked once more
    sn::Box target;        // where `placed` belongs
    sn::Picker picker;
    sn::Box area;          // the working area of the screen the card is on
    std::optional<sn::Hit> hot;
    bool shown = false;
    bool stay = false; // --stay: for a look; the card is shown at once, nothing is watched or moved
} g;

[[nodiscard]] sn::Box box_of(const RECT& r) noexcept {
    return {r.left, r.top, r.right, r.bottom};
}

/// Windows 11 has a card of its own, drawn by Explorer, unless the user switched it off.
[[nodiscard]] bool windows_has_its_own() {
    if (FindWindowW(L"Shell_TrayWnd", nullptr) == nullptr) {
        return false; // Explorer is not the shell
    }
    wchar_t build[16] = {};
    DWORD size = sizeof(build);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, build, &size) != ERROR_SUCCESS ||
        std::wcstoul(build, nullptr, 10) < 22000) {
        return false; // Windows 10 has none
    }
    DWORD on = 1;
    size = sizeof(on);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"EnableSnapBar", RRF_RT_REG_DWORD, nullptr, &on, &size);
    return on != 0;
}

void hide_card() {
    if (g.shown) {
        ShowWindow(g.shade, SW_HIDE);
        ShowWindow(g.main, SW_HIDE);
        g.shown = false;
    }
    g.hot.reset();
}

void show_card(sn::Box area) {
    if (g.shown && area == g.area) {
        return;
    }
    g.area = area;
    g.picker = sn::picker_for(area, px(100), sn::upright(area));
    const sn::Box& box = g.picker.box;
    SetWindowPos(g.main, HWND_TOPMOST, box.left, box.top, box.width(), box.height(), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    round_window(g.main, true);
    InvalidateRect(g.main, nullptr, FALSE);
    g.shown = true;
}

[[nodiscard]] sn::Box zone_on_screen(sn::Hit hit) noexcept {
    return sn::zone_box(sn::layouts()[hit.layout][hit.zone], g.area, sn::upright(g.area));
}

void set_hot(std::optional<sn::Hit> hot) {
    if (hot == g.hot) {
        return;
    }
    g.hot = hot;
    InvalidateRect(g.main, nullptr, FALSE);
    if (hot && !g.stay) {
        const sn::Box zone = zone_on_screen(*hot);
        const int in = px(6);
        SetWindowPos(g.shade, HWND_TOPMOST, zone.left + in, zone.top + in, zone.width() - 2 * in, zone.height() - 2 * in, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetWindowPos(g.main, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); // the card stays over it
    } else {
        ShowWindow(g.shade, SW_HIDE);
    }
}

/// Puts a window where what shows of it fills `target`.
void place(HWND window, sn::Box target) {
    RECT whole{}, seen{};
    if (GetWindowRect(window, &whole) == 0) {
        return;
    }
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &seen, sizeof(seen)))) {
        seen = whole;
    }
    const sn::Box box = sn::with_borders(target, box_of(whole), box_of(seen));
    if (box != box_of(whole)) {
        SetWindowPos(window, nullptr, box.left, box.top, box.width(), box.height(), SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    }
}

void stop_watching() {
    KillTimer(g.main, kWatch);
    g.moving = nullptr;
    hide_card();
}

/// A drag began. Only a move of a window that can be sized is ours.
void begin(HWND window) {
    if (g.moving != nullptr || GetAncestor(window, GA_ROOT) != window) {
        return;
    }
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    if ((style & WS_THICKFRAME) == 0 || (style & WS_CHILD) != 0 || windows_has_its_own()) {
        return;
    }
    POINT at{};
    GetCursorPos(&at);
    DWORD_PTR part = HTCAPTION;
    if (SendMessageTimeoutW(window, WM_NCHITTEST, 0, MAKELPARAM(static_cast<WORD>(at.x), static_cast<WORD>(at.y)), SMTO_ABORTIFHUNG, 100, &part) == 0) {
        return;
    }
    if ((part >= HTLEFT && part <= HTBOTTOMRIGHT) || part == HTGROWBOX) {
        return; // an edge is being pulled: the window is sized, not moved
    }
    g.moving = window;
    SetTimer(g.main, kWatch, 30, nullptr);
}

/// While the drag lasts: the card comes and goes with the pointer, and the zone under it is marked.
void watch() {
    if (g.moving == nullptr || IsWindow(g.moving) == 0) {
        stop_watching();
        return;
    }
    const int button = GetSystemMetrics(SM_SWAPBUTTON) != 0 ? VK_RBUTTON : VK_LBUTTON;
    POINT at{};
    MONITORINFO info{sizeof(info)};
    if (GetAsyncKeyState(button) >= 0 || GetCursorPos(&at) == 0 || GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &info) == 0) {
        hide_card(); // moved with the keyboard, or let go and the end has not come yet
        return;
    }
    const sn::Box area = box_of(info.rcWork);
    if (!sn::picker_wanted({at.x, at.y}, area, px(kReach))) {
        hide_card();
        return;
    }
    show_card(area);
    set_hot(sn::hit(g.picker, {at.x, at.y}));
}

/// The drag is over: into the zone that was marked, unless Esc called the move off.
void end() {
    const HWND window = g.moving;
    const std::optional<sn::Hit> hot = g.hot;
    const sn::Box target = hot ? zone_on_screen(*hot) : sn::Box{};
    stop_watching();
    if (!hot || IsWindow(window) == 0 || GetAsyncKeyState(VK_ESCAPE) < 0) {
        return;
    }
    if (IsZoomed(window) != 0) {
        ShowWindow(window, SW_RESTORE);
    }
    place(window, target);
    // a window that came from a screen with another scale sizes itself again on arrival: once more, shortly
    g.placed = window;
    g.target = target;
    SetTimer(g.main, kAgain, 150, nullptr);
}

void CALLBACK on_event(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG, DWORD, DWORD) {
    if (object != OBJID_WINDOW || window == nullptr) {
        return;
    }
    if (event == EVENT_SYSTEM_MOVESIZESTART) {
        begin(window);
    } else if (event == EVENT_SYSTEM_MOVESIZEEND && window == g.moving) {
        end();
    }
}

void draw(HDC dc, const RECT& all) {
    const Palette& p = palette();
    round_rect(dc, all, 0, p.bg, p.line);
    const sn::Box& card = g.picker.box;
    for (std::size_t i = 0; i < g.picker.tiles.size(); ++i) {
        for (std::size_t z = 0; z < g.picker.tiles[i].zones.size(); ++z) {
            const sn::Box& zone = g.picker.tiles[i].zones[z];
            const bool hot = g.hot == sn::Hit{i, z};
            round_rect(dc, {zone.left - card.left, zone.top - card.top, zone.right - card.left, zone.bottom - card.top}, px(6), hot ? p.accent : p.hover, hot ? p.accent : p.line);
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
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_TIMER:
        if (wp == kWatch) {
            watch();
        } else if (wp == kAgain) {
            KillTimer(h, kAgain);
            if (g.placed != nullptr && IsWindow(g.placed) != 0 && IsZoomed(g.placed) == 0 && IsIconic(g.placed) == 0) {
                place(g.placed, g.target);
            }
            g.placed = nullptr;
        }
        return 0;
    case WM_DESTROY:
        wincpp::together::leave();
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK shade_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        const HDC dc = BeginPaint(h, &ps);
        fill(dc, ps.rcPaint, palette().accent);
        EndPaint(h, &ps);
        return 0;
    }
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

int wincpp::snap::start(HINSTANCE instance, const wchar_t* arguments) {
    if (const auto done = wincpp::start_from_task(arguments != nullptr ? arguments : L"", wincpp::together::kQuiet)) {
        return *done;
    }
    apply_configured_language();
    const std::wstring_view rest = arguments != nullptr ? arguments : L"";
    if (!rest.empty() && rest != L"--stay") {
        info(nullptr, t(Text::snap_usage));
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
    WNDCLASSW shade = wc;
    shade.lpfnWndProc = shade_proc;
    shade.lpszClassName = kShadeClass;
    if (RegisterClassW(&wc) == 0 || RegisterClassW(&shade) == 0) {
        return 1;
    }
    // neither window ever takes the keyboard or a click: the dragged window keeps both
    constexpr DWORD kNever = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT;
    g.shade = CreateWindowExW(kNever, kShadeClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    g.main = CreateWindowExW(kNever, kClass, std::wstring(t(Text::snap_title)).c_str(), WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (g.main == nullptr || g.shade == nullptr) {
        if (g.main != nullptr) DestroyWindow(g.main);
        if (g.shade != nullptr) DestroyWindow(g.shade);
        return 1;
    }
    SetLayeredWindowAttributes(g.shade, 0, 72, LWA_ALPHA);
    SetLayeredWindowAttributes(g.main, 0, 255, LWA_ALPHA);
    wil::unique_hwineventhook hook;
    if (g.stay) {
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        show_card(box_of(work));
        set_hot(sn::Hit{1, 0});
    } else {
        hook.reset(SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, nullptr, on_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
        if (!hook) {
            DestroyWindow(g.main);
            DestroyWindow(g.shade);
            return 1;
        }
    }
    return wincpp::together::loop();
}
