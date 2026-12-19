// wincpp-taskbar                 a preview: an ordinary strip above the Windows taskbar. Changes nothing in Windows.
// wincpp-taskbar --replace       takes the place of the Windows taskbar: hides it, reserves the screen edge, starts the watchdog
// wincpp-taskbar --restore       puts the Windows taskbar back, by hand (Ctrl+Shift+Esc, File, Run new task)
// wincpp-taskbar --watch <pid>   the watchdog: waits for the bar with that process id to end, then puts the Windows taskbar back
//
// The way back is prepared before the way in: how the Windows taskbar was is written to a file first, and whoever
// finds that file (the bar when it closes, the watchdog when the bar dies, --restore, the installer) undoes the change.
// The notification area works only with --replace: programs give their icons to the first "Shell_TrayWnd" they find,
// which is ours then. The preview shows network, volume, battery and the clock, and no tray icons.
// shortcut: one bar on the primary screen; a button per window and per pinned program, no Start of its own yet; tray icons have no
// tooltips and no balloons.
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include <windows.h>

#include <windowsx.h>

#include <dwmapi.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <netlistmgr.h>
#include <shellapi.h>
#include <shlobj.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/ui/ui.h>

#include "barcore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace tb = wincpp::taskbar;

namespace {

constexpr wchar_t kClass[] = L"WinCppTaskbar";
constexpr UINT kAppBar = WM_APP + 1, kKey = WM_APP + 2; // kKey: the keyboard hook asks for wparam = a KeyAction
constexpr UINT_PTR kRefresh = 1, kTick = 2;
constexpr int kHeight = 44, kGap = 4, kStart = 44, kClock = 96, kMinButton = 44, kMaxButton = 220, kTrayIcon = 28, kStatus = 34, kBattery = 58;
constexpr wchar_t kTrayClass[] = L"Shell_TrayWnd";

struct Entry {
    HWND window = nullptr;
    std::wstring title;
    HICON icon = nullptr; // the window's own: not ours to destroy
    std::wstring program; // its exe, empty when Windows does not tell
};

struct Pin {
    std::wstring path, name;
    wil::unique_hicon icon;
};

struct {
    HWND main = nullptr;
    bool replace = false, appbar = false;
    std::vector<Entry> windows;
    std::vector<Pin> pins;
    std::vector<tb::Item> items; // the buttons, as arrange() orders pins and windows
    bool pins_readable = true;   // false: a pins file of another version lies there, and is left alone
    HWND active = nullptr;
    tb::Hit hover;
    tb::SideHit side; // where on the right side, while hover is the right side
    bool tracking = false;
    wil::unique_hfont clock_font;
    HWND tray_host = nullptr;
    std::vector<tb::TrayIcon> tray; // as the programs registered them, hidden ones included
    wil::com_ptr<IAudioEndpointVolume> speakers;
    wil::com_ptr<INetworkListManager> network;
    int volume = -1; // percent; -1: no speakers
    bool muted = false, online = false, battery = false, charging = false;
    int battery_percent = 0;
    int ticks = 0;
    tb::KeyState keys;
    std::filesystem::path launcher, settings; // our programs for Win+R and Win+I, empty when not installed
    bool stepped_aside = false;               // hidden while a full-screen window is in front
} g;

/// Explorer's taskbar: the window of that class that is not our own tray host.
HWND windows_taskbar() {
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, kTrayClass, nullptr)) != nullptr;) {
        if (h != g.tray_host) {
            return h;
        }
    }
    return nullptr;
}

// ---- the Windows taskbar, and the way back ----

std::filesystem::path saved_file() {
    wil::unique_cotaskmem_string local;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        return {};
    }
    return std::filesystem::path(local.get()) / L"WinCpp" / L"taskbar-state.txt";
}

void show_windows_taskbars(int how) {
    if (const HWND tray = windows_taskbar()) {
        ShowWindow(tray, how);
    }
    for (HWND more = nullptr; (more = FindWindowExW(nullptr, more, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr;) {
        ShowWindow(more, how);
    }
}

void set_autohide(bool on) {
    APPBARDATA bar = {sizeof(bar)};
    bar.hWnd = windows_taskbar();
    bar.lParam = on ? ABS_AUTOHIDE : ABS_ALWAYSONTOP;
    SHAppBarMessage(ABM_SETSTATE, &bar);
}

/// False when the way back could not be written down: then nothing is changed.
bool hide_windows_taskbar() {
    const std::filesystem::path file = saved_file();
    if (file.empty()) {
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    // a note that is there already is from a bar that died: it holds the true "before", ours would say "hidden"
    if (!std::filesystem::exists(file, ec)) {
        APPBARDATA bar = {sizeof(bar)};
        const tb::Saved saved{(SHAppBarMessage(ABM_GETSTATE, &bar) & ABS_AUTOHIDE) != 0};
        if (!write_file_atomic(file, tb::format_saved(saved))) {
            return false;
        }
    }
    set_autohide(true); // gives its strip of the screen back to the windows
    show_windows_taskbars(SW_HIDE);
    return true;
}

/// Does nothing without the note: then there is nothing of ours to undo.
void restore_windows_taskbar() {
    const std::filesystem::path file = saved_file();
    const auto bytes = file.empty() ? Result<std::optional<std::string>>(std::optional<std::string>()) : read_file(file);
    if (!bytes || !bytes.value()) {
        return;
    }
    const tb::Saved saved = tb::parse_saved(*bytes.value()).value_or(tb::Saved{}); // unreadable: shown, the Windows default
    show_windows_taskbars(SW_SHOWNOACTIVATE);
    set_autohide(saved.autohide);
    std::error_code ec;
    std::filesystem::remove(file, ec);
}

int watch(unsigned long process_id) {
    const wil::unique_process_handle bar(OpenProcess(SYNCHRONIZE, FALSE, process_id));
    if (bar) {
        WaitForSingleObject(bar.get(), INFINITE);
    }
    restore_windows_taskbar(); // a bar that closed in order has done it already: the note is gone
    return 0;
}

void start_watchdog() {
    wchar_t self[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, self, MAX_PATH) == 0) {
        return;
    }
    std::wstring line = L"\"" + std::wstring(self) + L"\" --watch " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW start = {sizeof(start)};
    wil::unique_process_information made;
    CreateProcessW(self, line.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &start, &made);
}

// ---- the bar ----

RECT bar_rect() {
    MONITORINFO monitor = {sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor);
    // the preview sits on top of the work area's lower edge, above the Windows taskbar; the real bar takes the screen's edge
    const RECT& area = g.replace ? monitor.rcMonitor : monitor.rcWork;
    return RECT{area.left, area.bottom - px(kHeight), area.right, area.bottom};
}

void take_place() {
    RECT r = bar_rect();
    if (g.replace) {
        APPBARDATA bar = {sizeof(bar)};
        bar.hWnd = g.main;
        bar.uEdge = ABE_BOTTOM;
        bar.rc = r;
        SHAppBarMessage(ABM_QUERYPOS, &bar);
        bar.rc.top = bar.rc.bottom - px(kHeight);
        SHAppBarMessage(ABM_SETPOS, &bar);
        r = bar.rc;
    }
    SetWindowPos(g.main, g.replace ? HWND_TOPMOST : HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
}

/// The tray icons that show, in their order.
std::vector<const tb::TrayIcon*> tray_shown() {
    std::vector<const tb::TrayIcon*> out;
    for (const tb::TrayIcon& icon : g.tray) {
        if (!icon.hidden && icon.icon != 0 && out.size() < 16) {
            out.push_back(&icon);
        }
    }
    return out;
}

int side_now() {
    return tb::side_width(static_cast<int>(tray_shown().size()), g.battery, px(kTrayIcon), px(kStatus), px(kBattery), px(kClock));
}

tb::Layout layout_now() {
    const SIZE c = client(g.main);
    return tb::lay_out(c.cx, static_cast<int>(g.items.size()), px(kStart), side_now(), px(kGap), px(kMinButton), px(kMaxButton));
}

/// Which part of the right side is at client x.
tb::SideHit side_at(int x) {
    const int left = client(g.main).cx - px(kGap) - side_now();
    return tb::side_hit(x - left, static_cast<int>(tray_shown().size()), g.battery, px(kTrayIcon), px(kStatus), px(kBattery), px(kClock));
}

/// Network, volume and battery as they are now. True when something that shows changed.
bool read_status() {
    const int volume = g.volume, percent = g.battery_percent;
    const bool muted = g.muted, online = g.online, battery = g.battery, charging = g.charging;
    g.volume = -1;
    if (g.speakers) {
        float level = 0;
        BOOL mute = FALSE;
        if (SUCCEEDED(g.speakers->GetMasterVolumeLevelScalar(&level)) && SUCCEEDED(g.speakers->GetMute(&mute))) {
            g.volume = std::clamp(static_cast<int>(level * 100.0F + 0.5F), 0, 100);
            g.muted = mute != FALSE;
        }
    }
    if (g.network && g.ticks % 5 == 0) {
        VARIANT_BOOL connected = VARIANT_FALSE;
        g.online = SUCCEEDED(g.network->get_IsConnectedToInternet(&connected)) && connected != VARIANT_FALSE;
    }
    SYSTEM_POWER_STATUS power = {};
    g.battery = GetSystemPowerStatus(&power) && (power.BatteryFlag & 128) == 0 && power.BatteryFlag != 255 && power.BatteryLifePercent <= 100;
    g.battery_percent = g.battery ? power.BatteryLifePercent : 0;
    g.charging = g.battery && power.ACLineStatus == 1;
    return volume != g.volume || percent != g.battery_percent || muted != g.muted || online != g.online || battery != g.battery || charging != g.charging;
}

void open_speakers() {
    g.speakers.reset(); // the default device may have changed: asked for again now and then
    if (const auto devices = wil::CoCreateInstanceNoThrow<IMMDeviceEnumerator>(__uuidof(MMDeviceEnumerator))) {
        wil::com_ptr<IMMDevice> device;
        if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &device))) {
            device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, g.speakers.put_void());
        }
    }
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
    out.has_title = GetWindowTextLengthW(h) > 0;
    wchar_t name[128] = {};
    GetClassNameW(h, name, static_cast<int>(std::size(name)));
    out.class_name = name;
    return out;
}

HICON icon_of(HWND h) {
    for (const WPARAM kind : {static_cast<WPARAM>(ICON_SMALL2), static_cast<WPARAM>(ICON_SMALL), static_cast<WPARAM>(ICON_BIG)}) {
        DWORD_PTR icon = 0; // a hung window must not hang the bar
        if (SendMessageTimeoutW(h, WM_GETICON, kind, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &icon) != 0 && icon != 0) {
            return reinterpret_cast<HICON>(icon);
        }
    }
    if (const ULONG_PTR icon = GetClassLongPtrW(h, GCLP_HICONSM)) {
        return reinterpret_cast<HICON>(icon);
    }
    return reinterpret_cast<HICON>(GetClassLongPtrW(h, GCLP_HICON));
}

std::wstring program_of(HWND h) {
    DWORD id = 0;
    GetWindowThreadProcessId(h, &id);
    const wil::unique_process_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id));
    wchar_t path[1024] = {};
    DWORD size = static_cast<DWORD>(std::size(path));
    return process && QueryFullProcessImageNameW(process.get(), 0, path, &size) ? std::wstring(path, size) : std::wstring();
}

// ---- pins ----

std::filesystem::path pins_file() {
    wchar_t other[MAX_PATH] = {}; // for trying the bar with another list
    const DWORD n = GetEnvironmentVariableW(L"WINCPP_TASKBAR_PINS", other, MAX_PATH);
    if (n != 0 && n < MAX_PATH) {
        return other;
    }
    wil::unique_cotaskmem_string roaming;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) {
        return {};
    }
    return std::filesystem::path(roaming.get()) / L"WinCpp" / L"taskbar-pins.txt";
}

std::vector<std::wstring> pin_paths() {
    std::vector<std::wstring> out;
    for (const Pin& one : g.pins) {
        out.push_back(one.path);
    }
    return out;
}

void show_pins(const std::vector<std::wstring>& paths) {
    g.pins.clear();
    for (const std::wstring& path : paths) {
        SHFILEINFOW info = {};
        SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_DISPLAYNAME); // the generic icon for a program that is gone
        g.pins.push_back({path, info.szDisplayName[0] != 0 ? std::wstring(info.szDisplayName) : path, wil::unique_hicon(info.hIcon)});
    }
}

void load_pins() {
    const std::filesystem::path file = pins_file();
    const auto bytes = file.empty() ? Result<std::optional<std::string>>(std::optional<std::string>()) : read_file(file);
    if (!bytes || !bytes.value()) {
        return;
    }
    const auto pins = tb::parse_pins(*bytes.value());
    g.pins_readable = pins.has_value();
    if (pins) {
        show_pins(*pins);
    }
}

void refresh();

void change_pin(const std::wstring& program, bool on) {
    std::vector<std::wstring> paths = pin_paths();
    const bool changed = on ? tb::pin(paths, program) : tb::unpin(paths, program);
    const std::filesystem::path file = pins_file();
    if (!changed || !g.pins_readable || file.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (write_file_atomic(file, tb::format_pins(paths))) {
        show_pins(paths);
        refresh();
    }
}

BOOL CALLBACK collect(HWND h, LPARAM lp) {
    if (tb::has_button(facts_of(h))) {
        reinterpret_cast<std::vector<HWND>*>(lp)->push_back(h);
    }
    return TRUE;
}

/// The windows as they are now. A window keeps its place on the bar; new ones go to the end.
void refresh() {
    std::vector<HWND> now;
    EnumWindows(collect, reinterpret_cast<LPARAM>(&now));
    std::erase_if(g.windows, [&now](const Entry& e) { return std::find(now.begin(), now.end(), e.window) == now.end(); });
    for (const HWND h : now) {
        auto at = std::find_if(g.windows.begin(), g.windows.end(), [h](const Entry& e) { return e.window == h; });
        if (at == g.windows.end()) {
            g.windows.push_back({h, {}, icon_of(h), program_of(h)});
            at = g.windows.end() - 1;
        }
        wchar_t title[200] = {};
        GetWindowTextW(h, title, static_cast<int>(std::size(title)));
        at->title = title;
    }
    std::vector<std::wstring> programs;
    for (const Entry& e : g.windows) {
        programs.push_back(e.program);
    }
    g.items = tb::arrange(pin_paths(), programs);
    g.active = GetForegroundWindow();
    if (g.replace) {
        // a film or a game that covers the whole screen: out of its way while it is in front
        bool aside = false;
        wchar_t name[64] = {};
        if (g.active != nullptr && GetClassNameW(g.active, name, static_cast<int>(std::size(name))) != 0 && std::wstring_view(name) != L"Progman" && std::wstring_view(name) != L"WorkerW") {
            RECT window{};
            MONITORINFO monitor = {sizeof(monitor)};
            if (GetWindowRect(g.active, &window) && GetMonitorInfoW(MonitorFromWindow(g.main, MONITOR_DEFAULTTOPRIMARY), &monitor) &&
                MonitorFromWindow(g.active, MONITOR_DEFAULTTONULL) == MonitorFromWindow(g.main, MONITOR_DEFAULTTOPRIMARY)) {
                const RECT& s = monitor.rcMonitor;
                aside = tb::fills({window.left, window.top, window.right, window.bottom}, {s.left, s.top, s.right, s.bottom});
            }
        }
        if (aside != g.stepped_aside) {
            g.stepped_aside = aside;
            ShowWindow(g.main, aside ? SW_HIDE : SW_SHOWNOACTIVATE);
        }
    }
    InvalidateRect(g.main, nullptr, FALSE);
}

void paint(HDC dc, const RECT& r) {
    const Palette& p = palette();
    fill(dc, r, p.bg);
    fill(dc, RECT{r.left, r.top, r.right, r.top + 1}, p.line);
    const tb::Layout lay = layout_now();
    const int top = px(kGap), bottom = r.bottom - px(kGap);
    const HGDIOBJ before = SelectObject(dc, ui_font());
    SetBkMode(dc, TRANSPARENT);

    const RECT start{px(kGap), top, px(kGap) + lay.start, bottom};
    if (g.hover.part == tb::Part::start) {
        round_rect(dc, start, px(6), p.hover);
    }
    glyph(dc, L"\xE700", start, p.accent, 14);

    for (int i = 0; i < lay.shown; ++i) {
        const tb::Item& item = g.items[static_cast<std::size_t>(i)];
        // a pin whose program does not run shows the program itself, dimmed; a window shows itself
        const Entry idle{nullptr, item.window < 0 ? g.pins[static_cast<std::size_t>(item.pin)].name : std::wstring(), item.window < 0 ? g.pins[static_cast<std::size_t>(item.pin)].icon.get() : nullptr, {}};
        const Entry& e = item.window < 0 ? idle : g.windows[static_cast<std::size_t>(item.window)];
        const int left = lay.first + i * (lay.button + px(kGap));
        const RECT button{left, top, left + lay.button, bottom};
        const bool hovered = g.hover == tb::Hit{tb::Part::window, i};
        if (item.window >= 0 && e.window == g.active) {
            round_rect(dc, button, px(6), p.active);
            fill(dc, RECT{left + px(14), bottom - px(3), left + lay.button - px(14), bottom - 1}, p.accent);
        } else if (hovered) {
            round_rect(dc, button, px(6), p.hover);
        }
        const int icon = px(20);
        if (e.icon != nullptr) {
            DrawIconEx(dc, left + px(10), (top + bottom - icon) / 2, e.icon, icon, icon, 0, nullptr, DI_NORMAL);
        }
        if (lay.button > px(70)) {
            label(dc, e.title, RECT{left + px(10) + icon + px(8), top, left + lay.button - px(8), bottom}, item.window < 0 ? p.dim : p.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
    }

    wchar_t time[32] = {}, date[32] = {};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, time, static_cast<int>(std::size(time)));
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, date, static_cast<int>(std::size(date)), nullptr);
    // the right side: tray icons, network, volume, battery, clock
    int x = r.right - px(kGap) - side_now();
    const auto hovered_side = [&](tb::Side side, int tray = 0) { return g.hover.part == tb::Part::clock && g.side == tb::SideHit{side, tray}; };
    int number = 0;
    for (const tb::TrayIcon* icon : tray_shown()) {
        const RECT cell{x, top, x + px(kTrayIcon), bottom};
        if (hovered_side(tb::Side::tray, number)) {
            round_rect(dc, cell, px(6), p.hover);
        }
        const int size = px(16);
        DrawIconEx(dc, x + (px(kTrayIcon) - size) / 2, (top + bottom - size) / 2, reinterpret_cast<HICON>(static_cast<ULONG_PTR>(icon->icon)), size, size, 0, nullptr, DI_NORMAL);
        x += px(kTrayIcon);
        ++number;
    }
    const auto status = [&](tb::Side side, const wchar_t* symbol, Colour colour) {
        const RECT cell{x, top, x + px(kStatus), bottom};
        if (hovered_side(side)) {
            round_rect(dc, cell, px(6), p.hover);
        }
        glyph(dc, symbol, cell, colour, 12);
        x += px(kStatus);
    };
    status(tb::Side::network, g.online ? L"\xE774" : L"\xF384", g.online ? p.text : p.dim); // a globe, or a globe struck out
    status(tb::Side::volume, g.volume < 0 || g.muted ? L"\xE74F" : g.volume == 0 ? L"\xE992" : g.volume < 34 ? L"\xE993" : g.volume < 67 ? L"\xE994" : L"\xE995", g.volume < 0 ? p.dim : p.text);
    if (g.battery) {
        const RECT cell{x, top, x + px(kBattery), bottom};
        if (hovered_side(tb::Side::battery)) {
            round_rect(dc, cell, px(6), p.hover);
        }
        label(dc, std::to_wstring(g.battery_percent) + (g.charging ? L"% +" : L"%"), cell, g.battery_percent <= 15 && !g.charging ? kBad : p.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    const RECT clock{r.right - px(kGap) - px(kClock), top, r.right - px(kGap) - px(8), bottom};
    const int middle = (top + bottom) / 2;
    label(dc, time, RECT{clock.left, top, clock.right, middle + px(1)}, p.text, DT_RIGHT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, g.clock_font.get());
    label(dc, date, RECT{clock.left, middle + px(1), clock.right, bottom}, p.dim, DT_RIGHT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, before);
}

void activate(HWND h) {
    if (h == g.active && !IsIconic(h)) {
        ShowWindow(h, SW_MINIMIZE); // a click on the window in front puts it away, as on the Windows taskbar
        return;
    }
    if (IsIconic(h)) {
        ShowWindow(h, SW_RESTORE);
    }
    SetForegroundWindow(h);
}

/// One of our programs: in its own folder of the install, or beside this exe in a build folder. Empty when absent.
std::filesystem::path our_program(const wchar_t* component, const wchar_t* exe) {
    wchar_t self[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, self, MAX_PATH) == 0) {
        return {};
    }
    const std::filesystem::path here = std::filesystem::path(self).parent_path();
    std::error_code ec;
    for (const std::filesystem::path& candidate : {here.parent_path() / component / exe, here / exe}) {
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

/// Every key of the session comes through here while the bar is the taskbar: decide, post, return.
LRESULT CALLBACK key_hook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        const auto* key = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        if ((key->flags & LLKHF_INJECTED) == 0) { // our own masking key, and what other programs send, pass untouched
            const bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
            const bool others = GetAsyncKeyState(VK_CONTROL) < 0 || GetAsyncKeyState(VK_SHIFT) < 0 || GetAsyncKeyState(VK_MENU) < 0;
            const tb::KeyResult result = tb::on_key(g.keys, key->vkCode, down, others, !g.launcher.empty(), !g.settings.empty());
            if (result.action != tb::KeyAction::none) {
                PostMessageW(g.main, kKey, static_cast<WPARAM>(result.action), 0);
            }
            if (result.mask_win) {
                // a key that means nothing, between Win down and Win up: Windows then does not open Start
                INPUT mask[2] = {};
                mask[0].type = mask[1].type = INPUT_KEYBOARD;
                mask[0].ki.wVk = mask[1].ki.wVk = 0xE8;
                mask[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, mask, sizeof(INPUT));
            }
            if (result.swallow) {
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void open_search() {
    // the search card is the start menu for now: a second start of the launcher shows the running one's card
    wchar_t self[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, self, MAX_PATH) == 0) {
        return;
    }
    const std::filesystem::path launcher = std::filesystem::path(self).parent_path().parent_path() / L"launcher" / L"wincpp-launcher.exe";
    const std::filesystem::path beside = std::filesystem::path(self).parent_path() / L"wincpp-launcher.exe";
    std::error_code ec;
    const std::filesystem::path& found = std::filesystem::exists(launcher, ec) ? launcher : beside;
    ShellExecuteW(nullptr, L"open", found.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void menu(const tb::Hit& at) {
    POINT where{};
    GetCursorPos(&where);
    if (at.part == tb::Part::window && static_cast<std::size_t>(at.window) < g.items.size()) {
        const tb::Item item = g.items[static_cast<std::size_t>(at.window)];
        if (item.window < 0) {
            const std::wstring program = g.pins[static_cast<std::size_t>(item.pin)].path;
            const std::wstring items[] = {std::wstring(t(Text::tb_unpin))};
            if (pick(g.main, items, std::nullopt, where.x, where.y)) {
                change_pin(program, false);
            }
            return;
        }
        const HWND target = g.windows[static_cast<std::size_t>(item.window)].window;
        const std::wstring program = g.windows[static_cast<std::size_t>(item.window)].program;
        std::vector<std::wstring> items = {std::wstring(t(Text::tb_close_window))};
        if (item.pin >= 0) {
            items.emplace_back(t(Text::tb_unpin));
        } else if (tb::can_pin(program)) {
            items.emplace_back(t(Text::tb_pin));
        }
        const auto picked = pick(g.main, items, std::nullopt, where.x, where.y);
        if (picked == 0U) {
            PostMessageW(target, WM_SYSCOMMAND, SC_CLOSE, 0); // asks, as the window's own cross does: unsaved work gets its question
        } else if (picked == 1U) {
            change_pin(program, item.pin < 0);
        }
        return;
    }
    const std::wstring items[] = {std::wstring(t(g.replace ? Text::tb_exit_replace : Text::tb_exit))};
    if (pick(g.main, items, std::nullopt, where.x, where.y)) {
        DestroyWindow(g.main);
    }
}

/// A click on the right side. Tray icons get the mouse messages their owner asked for; the rest opens its Settings page.
void side_click(const tb::SideHit& at, bool right) {
    const wchar_t* page = at.side == tb::Side::network ? L"ms-settings:network-status"
        : at.side == tb::Side::volume ? L"ms-settings:sound"
        : at.side == tb::Side::battery ? L"ms-settings:powersleep"
        : at.side == tb::Side::clock ? L"ms-settings:dateandtime"
        : nullptr;
    if (page != nullptr) {
        ShellExecuteW(nullptr, L"open", page, nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    const std::vector<const tb::TrayIcon*> shown = tray_shown();
    if (at.side != tb::Side::tray || static_cast<std::size_t>(at.tray) >= shown.size()) {
        return;
    }
    const tb::TrayIcon& icon = *shown[static_cast<std::size_t>(at.tray)];
    const HWND owner = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(icon.window));
    POINT where{};
    GetCursorPos(&where);
    DWORD process = 0;
    GetWindowThreadProcessId(owner, &process);
    AllowSetForegroundWindow(process); // its menu must be able to come to the front, and to close again
    const auto send = [&](UINT mouse) {
        const tb::TrayClick click = tb::tray_click(icon, mouse, where.x, where.y);
        PostMessageW(owner, click.message, static_cast<WPARAM>(click.wparam), static_cast<LPARAM>(click.lparam));
    };
    send(right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN);
    send(right ? WM_RBUTTONUP : WM_LBUTTONUP);
    if (icon.version >= 4) {
        send(right ? WM_CONTEXTMENU : 0x0400); // NIN_SELECT: what version 4 owners wait for
    }
}

/// Our own "Shell_TrayWnd": programs look for a window of this class and send it their icons.
LRESULT CALLBACK tray_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COPYDATA) {
        const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (data == nullptr || data->dwData != 1 || data->lpData == nullptr || data->cbData < 32 || data->cbData > 4096) {
            return FALSE;
        }
        const auto message = tb::parse_tray(std::string_view(static_cast<const char*>(data->lpData), data->cbData));
        if (!message) {
            return FALSE;
        }
        if (tb::apply_tray(g.tray, *message)) {
            InvalidateRect(g.main, nullptr, FALSE);
        }
        return TRUE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void start_tray() {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = tray_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kTrayClass;
    RegisterClassW(&wc);
    // never shown; topmost so that it is found before Explorer's
    g.tray_host = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kTrayClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    if (g.tray_host != nullptr) {
        SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0); // "register your icons again"
    }
}

void stop_tray() {
    if (g.tray_host != nullptr) {
        DestroyWindow(g.tray_host);
        g.tray_host = nullptr;
        g.tray.clear();
        SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0); // back to Explorer's
    }
}

void CALLBACK on_event(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (object == OBJID_WINDOW && child == 0 && window != nullptr && GetAncestor(window, GA_ROOT) == window) {
        SetTimer(g.main, kRefresh, 120, nullptr); // many events at once make one refresh
    }
}

void leave_place() {
    stop_tray();
    if (g.appbar) {
        APPBARDATA bar = {sizeof(bar)};
        bar.hWnd = g.main;
        SHAppBarMessage(ABM_REMOVE, &bar);
        g.appbar = false;
    }
    if (g.replace) {
        restore_windows_taskbar();
    }
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == settings_message()) {
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    switch (msg) {
    case WM_PAINT:
        paint_buffered(h, [](HDC dc, const RECT& r) { paint(dc, r); });
        return 0;
    case WM_PRINTCLIENT: {
        RECT r{};
        GetClientRect(h, &r);
        paint(reinterpret_cast<HDC>(wp), r);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
        if (wp == kRefresh) {
            KillTimer(h, kRefresh);
            refresh();
        } else if (wp == kTick) {
            if (g.replace) {
                // Explorer shows its taskbar again now and then (a new screen, Explorer restarted)
                const HWND tray = windows_taskbar();
                if (tray != nullptr && IsWindowVisible(tray)) {
                    show_windows_taskbars(SW_HIDE);
                }
            }
            ++g.ticks;
            if (g.ticks % 30 == 0) {
                open_speakers();
            }
            // an icon whose program is gone without a word
            std::erase_if(g.tray, [](const tb::TrayIcon& icon) { return !IsWindow(reinterpret_cast<HWND>(static_cast<ULONG_PTR>(icon.window))); });
            read_status();
            InvalidateRect(h, nullptr, FALSE); // the clock
        }
        return 0;
    case WM_MOUSEMOVE: {
        const tb::Hit now = tb::hit(layout_now(), client(h).cx, px(kGap), GET_X_LPARAM(lp));
        const tb::SideHit side = now.part == tb::Part::clock ? side_at(GET_X_LPARAM(lp)) : tb::SideHit{};
        if (now != g.hover || side != g.side) {
            g.hover = now;
            g.side = side;
            InvalidateRect(h, nullptr, FALSE);
        }
        if (!g.tracking) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
            g.tracking = TrackMouseEvent(&track) != FALSE;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g.tracking = false;
        g.hover = {};
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const tb::Hit at = tb::hit(layout_now(), client(h).cx, px(kGap), GET_X_LPARAM(lp));
        if (at.part == tb::Part::start) {
            open_search();
        } else if (at.part == tb::Part::window && static_cast<std::size_t>(at.window) < g.items.size()) {
            const tb::Item item = g.items[static_cast<std::size_t>(at.window)];
            if (item.window >= 0) {
                activate(g.windows[static_cast<std::size_t>(item.window)].window);
            } else {
                ShellExecuteW(nullptr, L"open", g.pins[static_cast<std::size_t>(item.pin)].path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
        } else if (at.part == tb::Part::clock) {
            side_click(side_at(GET_X_LPARAM(lp)), false);
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        const tb::Hit at = tb::hit(layout_now(), client(h).cx, px(kGap), GET_X_LPARAM(lp));
        if (at.part == tb::Part::clock && side_at(GET_X_LPARAM(lp)).side == tb::Side::tray) {
            side_click(side_at(GET_X_LPARAM(lp)), true);
        } else {
            menu(at);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        // the wheel over the volume turns it, two points a notch
        POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(h, &at);
        if (g.speakers && side_at(at.x).side == tb::Side::volume) {
            const float step = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 0.02F : -0.02F;
            float level = 0;
            if (SUCCEEDED(g.speakers->GetMasterVolumeLevelScalar(&level))) {
                g.speakers->SetMasterVolumeLevelScalar(std::clamp(level + step, 0.0F, 1.0F), nullptr);
                read_status();
                InvalidateRect(h, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        take_place();
        return 0;
    case kKey:
        if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::run) {
            ShellExecuteW(nullptr, L"open", g.launcher.c_str(), L"--run", nullptr, SW_SHOWNORMAL);
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::settings) {
            ShellExecuteW(nullptr, L"open", g.settings.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return 0;
    case kAppBar:
        if (wp == ABN_POSCHANGED) {
            take_place();
        }
        return 0;
    case WM_ENDSESSION:
        if (wp != FALSE) {
            leave_place(); // signing out: the next session must find the Windows taskbar as it was
        }
        return 0;
    case WM_DESTROY:
        leave_place();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    apply_configured_language();
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED);
    std::wstring_view rest = arguments != nullptr ? arguments : L"";
    while (!rest.empty() && rest.front() == L' ') {
        rest.remove_prefix(1);
    }
    while (!rest.empty() && rest.back() == L' ') {
        rest.remove_suffix(1);
    }
    if (const auto watched = tb::watched_process(rest)) {
        return watch(*watched);
    }
    if (rest == L"--restore") {
        restore_windows_taskbar();
        return 0;
    }
    if (!rest.empty() && rest != L"--replace") {
        info(nullptr, t(Text::tb_usage));
        return 2;
    }
    g.replace = rest == L"--replace";
    if (FindWindowW(kClass, nullptr) != nullptr) {
        return 0; // one bar
    }
    g.main = window(kClass, t(Text::tb_title), 800, kHeight, proc, WS_POPUP | WS_CLIPCHILDREN, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (g.replace ? WS_EX_TOPMOST : 0));
    if (g.main == nullptr) {
        return 1;
    }
    hook_theme(g.main); // the right-click menus are drawn in the style
    g.clock_font = make_font(font_face(current_style()), 8);
    if (g.replace) {
        if (!hide_windows_taskbar()) {
            info(nullptr, t(Text::tb_no_note));
            return 1; // without a way back nothing was changed
        }
        start_watchdog();
        APPBARDATA bar = {sizeof(bar)};
        bar.hWnd = g.main;
        bar.uCallbackMessage = kAppBar;
        g.appbar = SHAppBarMessage(ABM_NEW, &bar) != 0;
    }
    wil::unique_hhook keyboard;
    if (g.replace) {
        start_tray();
        g.launcher = our_program(L"launcher", L"wincpp-launcher.exe");
        g.settings = our_program(L"settings", L"wincpp-settings.exe");
        if (!g.launcher.empty() || !g.settings.empty()) {
            keyboard.reset(SetWindowsHookExW(WH_KEYBOARD_LL, key_hook, GetModuleHandleW(nullptr), 0));
        }
    }
    load_pins();
    open_speakers();
    g.network = wil::CoCreateInstanceNoThrow<INetworkListManager>(CLSID_NetworkListManager);
    read_status();
    take_place();
    refresh();
    const wil::unique_hwineventhook windows(SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND, nullptr, on_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
    const wil::unique_hwineventhook objects(SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_NAMECHANGE, nullptr, on_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
    SetTimer(g.main, kTick, 1000, nullptr);
    ShowWindow(g.main, SW_SHOWNOACTIVATE);
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    // before COM goes: a pointer released after it crashes the process on its way out
    g.speakers.reset();
    g.network.reset();
    return static_cast<int>(m.wParam);
}
