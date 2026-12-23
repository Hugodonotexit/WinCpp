// wincpp-volume: the bar that shows for two seconds when a volume or brightness key is pressed.
// The volume keys are asked for as hotkeys: Windows then does not get them, so its own bar stays away, and this
// program changes the volume itself. Brightness keys belong to the laptop's firmware: Windows changes the brightness
// and tells of it, and this bar only shows it, where Explorer is not the shell and does not do so itself.
//   wincpp-volume --stay   shows the bar with a made-up volume; no key is taken and nothing is changed

#include "volumeapp.h"

#include <algorithm>
#include <string>

#include <windows.h>

#include <objbase.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/together.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

#include "audio.h"
#include "volumecore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace vo = wincpp::volume;

namespace {

constexpr wchar_t kClass[] = L"WinCppVolume";
constexpr UINT_PTR kHide = 1, kFade = 2;
constexpr UINT kShownFor = 2000;
constexpr int kUp = 1, kDown = 2, kMute = 3; // the hotkeys
constexpr BYTE kFadeStep = 40;

using PowerNotice = wil::unique_any<HPOWERNOTIFY, decltype(&::UnregisterPowerSettingNotification), ::UnregisterPowerSettingNotification>;

struct {
    HWND main = nullptr;
    bool brightness = false; // what the bar shows now
    vo::Level level;
    BYTE alpha = 255;
    bool brightness_known = false;  // Windows has said how bright it is once
    int brightness_was = 0;
    ULONGLONG power = 0;            // when the power source or the display last changed
    int power_notices = 0;          // each of the two is told once at the start
} g;

[[nodiscard]] RECT rect_of(const vo::Box& b) noexcept {
    return {b.left, b.top, b.right, b.bottom};
}

/// Whether Explorer is the shell: the WinCpp taskbar has a window of the same class, so whose it is counts.
[[nodiscard]] bool explorer_is_shell() {
    for (HWND h = FindWindowExW(nullptr, nullptr, L"Shell_TrayWnd", nullptr); h != nullptr; h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        const wil::unique_process_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        wchar_t path[MAX_PATH] = {};
        DWORD size = MAX_PATH;
        if (process && QueryFullProcessImageNameW(process.get(), 0, path, &size)) {
            const std::wstring_view name(path, size);
            constexpr std::wstring_view kExplorer = L"\\explorer.exe";
            if (name.size() > kExplorer.size() &&
                CompareStringOrdinal(name.data() + name.size() - kExplorer.size(), static_cast<int>(kExplorer.size()), kExplorer.data(), static_cast<int>(kExplorer.size()), TRUE) == CSTR_EQUAL) {
                return true;
            }
        }
    }
    return false;
}

/// One of our windows with a slider of its own is in front.
[[nodiscard]] bool own_slider_in_front() {
    wchar_t kind[64] = {};
    GetClassNameW(GetForegroundWindow(), kind, static_cast<int>(std::size(kind)));
    const std::wstring_view name(kind);
    return name == L"WinCppPanel" || name == L"WinCppSettings";
}

void show() {
    MONITORINFO info{sizeof(info)};
    // the screen the person works on
    if (GetMonitorInfoW(MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY), &info) == 0) {
        return;
    }
    const vo::Box box = vo::window_box({info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom}, px(100));
    KillTimer(g.main, kFade);
    g.alpha = 255;
    SetLayeredWindowAttributes(g.main, 0, g.alpha, LWA_ALPHA);
    SetWindowPos(g.main, HWND_TOPMOST, box.left, box.top, box.right - box.left, box.bottom - box.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    round_window(g.main, true);
    InvalidateRect(g.main, nullptr, FALSE);
    UpdateWindow(g.main);
}

void show_for_a_while() {
    show();
    SetTimer(g.main, kHide, kShownFor, nullptr);
}

void press(vo::Key key) {
    const auto now = settings::endpoint(false);
    if (!now) {
        return; // no speakers
    }
    const vo::Level before{static_cast<int>(now->volume * 100.0F + 0.5F), now->muted};
    const vo::Level wanted = vo::after(before, key);
    bool done = true;
    if (wanted.percent != before.percent) {
        done = settings::set_volume(false, static_cast<float>(wanted.percent) / 100.0F);
    }
    if (wanted.muted != before.muted) {
        done = settings::set_muted(false, wanted.muted) && done;
    }
    g.level = done ? wanted : before; // never show what is not so
    g.brightness = false;
    show_for_a_while();
}

void power_changed(const POWERBROADCAST_SETTING& setting) {
    if (setting.PowerSetting != GUID_DEVICE_POWER_POLICY_VIDEO_BRIGHTNESS) {
        if (++g.power_notices > 2) {
            g.power = GetTickCount64();
        }
        return;
    }
    if (setting.DataLength < sizeof(DWORD)) {
        return;
    }
    const int percent = static_cast<int>(std::min<DWORD>(*reinterpret_cast<const DWORD*>(setting.Data), 100));
    vo::Moment moment;
    moment.now = GetTickCount64();
    moment.power = g.power;
    moment.first = !g.brightness_known || percent == g.brightness_was;
    g.brightness_known = true;
    g.brightness_was = percent;
    if (!moment.first) {
        moment.explorer = explorer_is_shell();
        moment.own_slider = own_slider_in_front();
    }
    if (vo::show_brightness(moment)) {
        g.brightness = true;
        g.level = {percent, false};
        show_for_a_while();
    }
}

void draw(HDC dc, const RECT& all) {
    const Palette& p = palette();
    const int width = all.right - all.left, height = all.bottom - all.top;
    const bool silent = !g.brightness && (g.level.muted || g.level.percent == 0);
    const vo::Parts parts = vo::parts(width, height, g.level.percent, px(100));
    round_rect(dc, all, 0, p.bg, p.line);
    // the speaker shows how loud: crossed out, one, two or three waves
    const wchar_t* picture = g.brightness ? L"\xE706" : silent ? L"\xE74F" : g.level.percent < 34 ? L"\xE993" : g.level.percent < 67 ? L"\xE994" : L"\xE995";
    glyph(dc, picture, rect_of(parts.icon), p.text, 12);
    const int round = parts.track.bottom - parts.track.top;
    round_rect(dc, rect_of(parts.track), round, mix(p.bg, p.text, 0.25F));
    if (parts.filled.right > parts.filled.left) {
        round_rect(dc, rect_of(parts.filled), round, silent ? p.dim : p.accent);
    }
    const auto font = wil::SelectObject(dc, ui_font());
    label(dc, std::to_wstring(g.level.percent), rect_of(parts.number), silent ? p.dim : p.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_HOTKEY:
        press(wp == kUp ? vo::Key::up : wp == kDown ? vo::Key::down : vo::Key::mute);
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_POWERSETTINGCHANGE && lp != 0) {
            power_changed(*reinterpret_cast<const POWERBROADCAST_SETTING*>(lp));
        }
        return TRUE;
    case WM_PAINT:
        paint_buffered(h, draw);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_TIMER:
        if (wp == kHide) {
            KillTimer(h, kHide);
            SetTimer(h, kFade, 15, nullptr);
        } else if (wp == kFade) {
            if (g.alpha > kFadeStep) {
                g.alpha = static_cast<BYTE>(g.alpha - kFadeStep);
                SetLayeredWindowAttributes(h, 0, g.alpha, LWA_ALPHA);
            } else {
                KillTimer(h, kFade);
                ShowWindow(h, SW_HIDE);
            }
        }
        return 0;
    case WM_DESTROY:
        together::leave(); // the loop is shared with the other programs that wait in the background
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

int wincpp::volume::start(HINSTANCE instance, const wchar_t* arguments) {
    if (const auto code = start_from_task(arguments != nullptr ? arguments : L"", together::kQuiet)) {
        return *code; // the sign-in task: the program starts beside it
    }
    apply_configured_language();
    const std::wstring_view rest = arguments != nullptr ? arguments : L"";
    const bool stay = rest == L"--stay";
    if (!rest.empty() && !stay) {
        info(nullptr, t(Text::vol_usage));
        return 2;
    }
    if (!stay && FindWindowW(kClass, nullptr) != nullptr) {
        return 0; // one is enough
    }
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon();
    wc.lpszClassName = kClass;
    if (RegisterClassW(&wc) == 0) {
        return 1;
    }
    // it never takes the keyboard or a click
    g.main = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT, kClass, std::wstring(t(Text::vol_title)).c_str(), WS_POPUP, 0, 0, 0, 0, nullptr,
        nullptr, instance, nullptr);
    if (g.main == nullptr) {
        return 1;
    }
    PowerNotice brightness, source, display;
    if (stay) {
        g.level = {64, false};
        show();
        return together::loop();
    }
    // a key another program holds stays with that program. The keys may repeat while held, but not the mute key
    RegisterHotKey(g.main, kUp, 0, VK_VOLUME_UP);
    RegisterHotKey(g.main, kDown, 0, VK_VOLUME_DOWN);
    RegisterHotKey(g.main, kMute, MOD_NOREPEAT, VK_VOLUME_MUTE);
    source.reset(RegisterPowerSettingNotification(g.main, &GUID_ACDC_POWER_SOURCE, DEVICE_NOTIFY_WINDOW_HANDLE));
    display.reset(RegisterPowerSettingNotification(g.main, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE));
    brightness.reset(RegisterPowerSettingNotification(g.main, &GUID_DEVICE_POWER_POLICY_VIDEO_BRIGHTNESS, DEVICE_NOTIFY_WINDOW_HANDLE));
    return together::loop();
}
