// wincpp-taskbar                 a preview: an ordinary strip above the Windows taskbar. Changes nothing in Windows.
// wincpp-taskbar --replace       takes the place of the Windows taskbar: hides it, reserves the screen edge, starts the watchdog
// wincpp-taskbar --restore       puts the Windows taskbar back, by hand (Ctrl+Shift+Esc, File, Run new task)
// wincpp-taskbar --watch <pid>   the watchdog: waits for the bar with that process id to end, then puts the Windows taskbar back
// wincpp-taskbar --task          what the sign-in task runs: starts a copy with --signin and ends, so that the task is through at once
// wincpp-taskbar --signin        --replace at the moment of a sign-in: waits until Explorer shows its taskbar, which is then hidden
//
// The way back is prepared before the way in: how the Windows taskbar was is written to a file first, and whoever
// finds that file (the bar when it closes, the watchdog when the bar dies, --restore, the installer) undoes the change.
// The notification area works only with --replace: programs give their icons to the first "Shell_TrayWnd" they find,
// which is ours then. The preview shows network, volume, battery and the clock, and no tray icons.
// shortcut: one bar on the primary screen; a button per window and per pinned program, no Start of its own yet; tray icons have no
// tooltips; their notifications are shown by wincpp-notify.
#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include <windowsx.h>

#include <commctrl.h>

#include <dwmapi.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <netlistmgr.h>
#include <shellapi.h>
#include <shlobj.h>
#include <propsys.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/utf16.h>
#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/text.h>
#include <wincpp/ui/gpu.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/surface.h>
#include <wincpp/shellmarks.h>
#include <wincpp/ui/ui.h>

#include "barcore.h"
#include "inputs.h"
#include "startmenu.h"
#include "widgets.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace tb = wincpp::taskbar;

namespace {

constexpr wchar_t kClass[] = L"WinCppTaskbar";
constexpr UINT kAppBar = WM_APP + 1, kKey = WM_APP + 2; // kKey: the keyboard hook asks for wparam = a KeyAction
constexpr UINT kBalloon = WM_APP + 3;                    // the card of the notification with the number wparam is gone
constexpr UINT kWidgets = WM_APP + 4;                    // a widget has another text
constexpr UINT_PTR kRefresh = 1, kTick = 2, kTip = 3, kGlass = 4, kPeek = 5, kInputLook = 6; // kTip: the mouse rested long enough for a tooltip; kGlass: what is behind the bars may have changed
constexpr int kHeight = 44, kGap = 4, kStart = 44, kClock = 96, kMinButton = 44, kTrayIcon = 28, kStatus = 34, kBattery = 58, kInput = 40;
constexpr wchar_t kTrayClass[] = L"Shell_TrayWnd";
constexpr int kDockGap = 8; // the dock floats this far off the edge

struct Entry {
    HWND window = nullptr;
    std::wstring title;
    HICON icon = nullptr; // the window's own, or one of g_made_icons: not this entry's to destroy
    std::wstring program; // its exe, empty when Windows does not tell
    bool own_icon = true; // false: the window gave none, and `icon` stands in until it does
    ULONGLONG since = 0;  // when the bar first saw it: a new window is asked for its icon again for a while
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
    HWND tips = nullptr;   // one tooltip, shown by hand: the parts of the bar move, so they are no fixed tools
    std::wstring tip_text; // the tooltip keeps a pointer into it
    wil::unique_hfont clock_font;
    HWND tray_host = nullptr;
    std::vector<tb::TrayIcon> tray; // as the programs registered them, hidden ones included
    wil::com_ptr<IAudioEndpointVolume> speakers;
    wil::com_ptr<INetworkListManager> network;
    int volume = -1; // percent; -1: no speakers
    bool muted = false, online = false, battery = false, charging = false;
    int battery_percent = 0;
    tb::inputs::Now input; // what the window with the keyboard types with; its target is the last window that was not ours
    int ticks = 0;
    tb::KeyState keys;
    std::filesystem::path settings, files, clip, snip, notify; // our programs for Win+I, Win+E, Win+V, Win+Shift+S and Win+N, empty when not installed
    bool stepped_aside = false;               // hidden while a full-screen window is in front
} g;

/// One bar per screen, the main screen's first. All show the same buttons; what differs is where the mouse is and
/// whether a full-screen window covers that screen. g.main, g.hover, g.side, g.tracking, g.appbar and
/// g.stepped_aside are those of the bar being handled: Use swaps them in for the length of one message. Outside a
/// message the first bar is the one in g: timers and hooks belong to it.
struct Bar {
    HWND window = nullptr;
    HMONITOR screen = nullptr;
    tb::Hit hover;
    tb::SideHit side;
    bool tracking = false, appbar = false, stepped_aside = false;
    std::unique_ptr<gpu::Canvas> canvas; // the bar is drawn with the graphics card (g_gpu)
    gpu::Picture glass;                  // our own glass: the screen behind the bar through the shader
    bool glass_stale = true;             // the glass is made again at the next paint
    std::uint64_t behind = 0;            // a mark of the screen the glass was made from
    bool full = false;                   // a full-screen window is in front on this screen
    bool covered = false;                // the floating dock: a window lies where the dock is
    bool peek = false;                   // covered, but the mouse at the screen's edge called it up
    int away = 0;                        // looks since the mouse left a dock that was called up
};
std::vector<Bar> g_bars;
std::vector<HWND> g_over_bars; // windows that lay over a bar's glass when they were last heard of
std::wstring g_clock;          // time and date as the bars show them

/// [taskbar] in the settings file.
struct Wishes {
    bool tray_menu = true;   // tray = menu | bar: the tray icons wait in a menu behind an arrow, or stand on the bar
    bool centred = true;     // align = centre | left: where the buttons of the bar of the Windows 11 styles stand
    bool step_aside = true;  // hide = on | off: the floating dock is out of the way where a window lies under it
    bool seconds = false;    // seconds = off | on: the clock shows them
};
Wishes g_wishes;

Wishes read_wishes() {
    const auto config = load_config(config_path());
    const auto is = [&config](const char* key, const char* value) {
        const auto found = config ? config.value().get("taskbar", key) : std::nullopt;
        return found && *found == value;
    };
    return {!is("tray", "bar"), !is("align", "left"), !is("hide", "off"), is("seconds", "on")};
}

/// Time and date as the clock writes them: the bars are drawn again when this is another text.
std::wstring clock_now() {
    wchar_t time[32] = {}, date[32] = {};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, g_wishes.seconds ? 0 : TIME_NOSECONDS, nullptr, nullptr, time, static_cast<int>(std::size(time)));
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, date, static_cast<int>(std::size(date)), nullptr);
    return std::wstring(time) + L'\n' + date;
}

/// The windows of a button, shown small above it while the mouse is on the button or on them.
struct Preview {
    HWND window = nullptr, bar = nullptr;
    int item = -1; // of g.items, when it was opened
    std::vector<HWND> targets;
    std::vector<HTHUMBNAIL> thumbs; // null: the window is minimized, and its icon stands for it
    std::optional<std::size_t> hot;
    bool hot_close = false; // the mouse is on the hot one's cross
    int away = 0;           // looks since the mouse left
} g_preview;
void show_preview(HWND bar, int item);
void close_preview();

Bar* bar_of(HWND window) {
    const auto found = std::find_if(g_bars.begin(), g_bars.end(), [window](const Bar& bar) { return bar.window == window; });
    return found != g_bars.end() ? &*found : nullptr;
}

void store_bar() {
    if (Bar* bar = bar_of(g.main)) {
        bar->hover = g.hover;
        bar->side = g.side;
        bar->tracking = g.tracking;
        bar->appbar = g.appbar;
        bar->stepped_aside = g.stepped_aside;
    }
}

void load_bar(const Bar& bar) {
    g.main = bar.window;
    g.hover = bar.hover;
    g.side = bar.side;
    g.tracking = bar.tracking;
    g.appbar = bar.appbar;
    g.stepped_aside = bar.stepped_aside;
}

class Use {
  public:
    explicit Use(HWND window) : before_(g.main) {
        if (window != g.main) {
            if (const Bar* bar = bar_of(window)) { // not yet one of ours while it is being created
                store_bar();
                load_bar(*bar);
            }
        }
    }
    ~Use() {
        if (g.main != before_) {
            store_bar();
            if (const Bar* bar = bar_of(before_)) {
                load_bar(*bar);
            }
        }
    }
    Use(const Use&) = delete;
    Use& operator=(const Use&) = delete;

  private:
    HWND before_;
};

/// The bars' windows as a list of its own: closing one, or handling one, changes g_bars under a walk over it.
std::vector<HWND> bar_windows() {
    std::vector<HWND> out;
    for (const Bar& bar : g_bars) {
        out.push_back(bar.window);
    }
    return out;
}

void redraw_all() {
    for (const Bar& bar : g_bars) {
        InvalidateRect(bar.window, nullptr, FALSE);
    }
}

/// What lies behind the bars may be something else now: each makes its glass again when it paints next.
void glass_stale() {
    for (Bar& bar : g_bars) {
        bar.glass_stale = true;
    }
    redraw_all();
}

HMONITOR screen_of_bar() {
    const Bar* bar = bar_of(g.main);
    return bar != nullptr && bar->screen != nullptr ? bar->screen : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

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

/// Explorer's taskbar on any screen is to be seen.
bool windows_taskbar_shown() {
    const HWND tray = windows_taskbar();
    if (tray != nullptr && IsWindowVisible(tray)) {
        return true;
    }
    for (HWND more = nullptr; (more = FindWindowExW(nullptr, more, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr;) {
        if (IsWindowVisible(more)) {
            return true;
        }
    }
    return false;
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

/// A copy of this program with these options.
bool start_copy(const std::wstring& options) {
    wchar_t self[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, self, MAX_PATH) == 0) {
        return false;
    }
    std::wstring line = L"\"" + std::wstring(self) + L"\" " + options;
    STARTUPINFOW start = {sizeof(start)};
    wil::unique_process_information made;
    return CreateProcessW(self, line.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &start, &made) != FALSE;
}

void start_watchdog() {
    (void)start_copy(L"--watch " + std::to_wstring(GetCurrentProcessId()));
}

// ---- the bar ----

bool g_dock = false, g_glass = false; // the look in use: a floating dock, and the blurred screen showing through
bool g_gpu = false;                   // the bars are drawn with the graphics card, onto see-through windows
int g_dock_wanted = 0;                // the width the dock was last placed for

/// The strip the bar reserves: the dock's is higher by the gap it floats above the edge.
int strip_height() {
    return px(is_fluent(current_style()) && !g_dock ? 48 : kHeight) + (g_dock ? px(kDockGap) : 0); // Windows 11's own is 48 high
}

int side_now();

/// As wide as the dock's buttons want to be.
int dock_wanted() {
    return px(kGap) * 3 + px(kStart) + static_cast<int>(g.items.size()) * (px(kMinButton) + px(kGap)) + side_now();
}

RECT bar_rect() {
    MONITORINFO monitor = {sizeof(monitor)};
    GetMonitorInfoW(screen_of_bar(), &monitor);
    // the preview sits on top of the work area's lower edge, above the Windows taskbar; the real bar takes the screen's edge
    const RECT& area = g.replace ? monitor.rcMonitor : monitor.rcWork;
    return RECT{area.left, area.bottom - strip_height(), area.right, area.bottom};
}

/// The screens whose work area this program cut by hand.
std::vector<HMONITOR> g_held;

/// The appbar list that keeps a bar's strip free of maximized windows lives in Explorer's taskbar. When Explorer is
/// not the shell, or was started again after this bar, nobody keeps it: the screen's work area is cut here, and
/// looked at again every second. Where the strip is free already nothing is done.
void hold_strip() {
    MONITORINFO monitor = {sizeof(monitor)};
    const HMONITOR screen = screen_of_bar();
    if (!g.replace || !GetMonitorInfoW(screen, &monitor)) {
        return;
    }
    const bool held = std::find(g_held.begin(), g_held.end(), screen) != g_held.end();
    // the dock floats over the windows and keeps only a hair free; a strip a bar before it cut (this program in
    // another look, or one that was ended) is given back
    const LONG wanted = monitor.rcMonitor.bottom - tb::kept_free(g_dock, strip_height());
    const bool left_over = g_dock && monitor.rcWork.bottom < wanted && monitor.rcWork.bottom >= wanted - px(64);
    if (monitor.rcWork.bottom > wanted || left_over || (held && monitor.rcWork.bottom != wanted)) {
        RECT work = monitor.rcWork;
        work.bottom = wanted;
        if (SystemParametersInfoW(SPI_SETWORKAREA, 0, &work, SPIF_SENDCHANGE) && !held) {
            g_held.push_back(screen);
        }
    }
}

/// The whole screen is for windows again, where this program cut it.
void free_strips() {
    for (const HMONITOR screen : g_held) {
        MONITORINFO monitor = {sizeof(monitor)};
        if (GetMonitorInfoW(screen, &monitor)) {
            RECT work = monitor.rcWork;
            work.bottom = monitor.rcMonitor.bottom;
            SystemParametersInfoW(SPI_SETWORKAREA, 0, &work, SPIF_SENDCHANGE);
        }
    }
    g_held.clear();
}

/// Programs of Windows that this bar's Start menu stands in for.
struct Unwanted {
    const wchar_t* exe;
    tb::KeepOff when;
};
Unwanted g_unwanted[] = {{L"StartMenuExperienceHost.exe", {}}, {L"SearchHost.exe", {}}}; // the second holds six Edge WebView2 processes

/// Whether one of them is to stay off: the installer's `windowsstart` or `windowssearch` (or the task manager's Boost
/// page) names systray.exe as its "debugger". Read at each look, so taking the component away counts at once.
bool to_stay_off(const wchar_t* exe) {
    const auto value = reg_read(LR"(HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\)" + std::wstring(exe), L"Debugger");
    const auto program = value && value.value() ? reg_as_string(*value.value()) : std::nullopt;
    return program && iequals(std::filesystem::path(*program).filename().native(), L"systray.exe");
}

/// That value alone does not do it: Windows starts these the way of Store apps, which does not ask for one. So the
/// process is ended when it is there.
void end_unwanted() {
    for (Unwanted& one : g_unwanted) {
        if (one.when.due(g.ticks) && to_stay_off(one.exe) && kill_processes(one.exe) != 0) {
            one.when.ended(g.ticks);
        }
    }
}

HWND g_taskman = nullptr; // the bar this program told Windows about as the taskbar

/// Windows puts a minimized window away only when a taskbar is known to it; without one the window stays as a small
/// box in the corner of the screen. Explorer's taskbar says so with a call user32 exports without a header; when
/// Explorer is not the shell nobody does, so the first bar says it. Looked at again every second.
void hold_minimized(HWND bar) {
    using Set = BOOL(WINAPI*)(HWND);
    using Get = HWND(WINAPI*)();
    const HMODULE user = GetModuleHandleW(L"user32.dll");
    const auto set = user != nullptr ? reinterpret_cast<Set>(reinterpret_cast<void*>(GetProcAddress(user, "SetTaskmanWindow"))) : nullptr;
    const auto get = user != nullptr ? reinterpret_cast<Get>(reinterpret_cast<void*>(GetProcAddress(user, "GetTaskmanWindow"))) : nullptr;
    if (set == nullptr || get == nullptr) {
        return;
    }
    if (bar == nullptr) { // leaving: the place is given back when it is still ours
        if (g_taskman != nullptr && get() == g_taskman) {
            set(nullptr);
        }
        g_taskman = nullptr;
        return;
    }
    if (get() == nullptr && set(bar)) { // another taskbar's word stands
        g_taskman = bar;
    }
    MINIMIZEDMETRICS metrics = {sizeof(metrics)};
    if (SystemParametersInfoW(SPI_GETMINIMIZEDMETRICS, sizeof(metrics), &metrics, 0) && (metrics.iArrange & ARW_HIDE) == 0) {
        metrics.iArrange |= ARW_HIDE; // for this session only, as Explorer does at its start
        SystemParametersInfoW(SPI_SETMINIMIZEDMETRICS, sizeof(metrics), &metrics, 0);
    }
}

void take_place() {
    RECT r = bar_rect();
    if (g.replace) {
        APPBARDATA bar = {sizeof(bar)};
        bar.hWnd = g.main;
        bar.uEdge = ABE_BOTTOM;
        bar.rc = r;
        SHAppBarMessage(ABM_QUERYPOS, &bar);
        bar.rc.top = bar.rc.bottom - tb::kept_free(g_dock, strip_height()); // the dock floats: it asks for next to nothing
        SHAppBarMessage(ABM_SETPOS, &bar);
        if (!g_dock) {
            r = bar.rc;
        }
    }
    if (g_dock) {
        g_dock_wanted = dock_wanted();
        const tb::Box dock = tb::dock_place({r.left, r.top, r.right, r.bottom}, g_dock_wanted, px(kDockGap));
        r = RECT{dock.left, dock.top, dock.right, dock.bottom};
    }
    SetWindowPos(g.main, g.replace ? HWND_TOPMOST : HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
    hold_strip();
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

/// How many places the tray takes on the bar: one for the arrow, or one an icon.
int tray_cells() {
    const std::size_t icons = tray_shown().size();
    return g_wishes.tray_menu ? (icons != 0 ? 1 : 0) : static_cast<int>(icons);
}

/// The input language has its place once a window told which one it types with.
int input_width() {
    return g.input.layout != nullptr ? px(kInput) : 0;
}

/// How wide the text of each widget is with the room around it, in steps, so that "9%" and "10%" do not move the bar.
std::vector<int> widget_widths() {
    std::vector<int> out;
    if (tb::widgets::shown().empty()) {
        return out;
    }
    const wil::unique_hdc_window dc(GetDC(g.main));
    const int step = px(12);
    for (const tb::widgets::Shown& one : tb::widgets::shown()) {
        out.push_back((text_width(dc.get(), one.text) + px(12) + step - 1) / step * step);
    }
    return out;
}

int side_now() {
    return tb::side_width(tray_cells(), g.battery, px(kTrayIcon), px(kStatus), px(kBattery), px(kClock), input_width(), widget_widths());
}

tb::Layout layout_now() {
    const SIZE c = client(g.main);
    if (is_fluent(current_style()) && !g_dock && g_wishes.centred) { // Windows 11: icons without names, in the middle of the bar
        return tb::centred(tb::lay_out(c.cx, static_cast<int>(g.items.size()), px(kStart), side_now(), px(kGap), px(kMinButton), px(kMinButton)), c.cx, px(kGap));
    }
    return tb::lay_out(c.cx, static_cast<int>(g.items.size()), px(kStart), side_now(), px(kGap), px(kMinButton), px(kMinButton));
}

/// Which part of the right side is at client x.
tb::SideHit side_at(int x) {
    const int left = client(g.main).cx - px(kGap) - side_now();
    if (x < left) {
        return {};
    }
    return tb::side_hit(x - left, tray_cells(), g.battery, px(kTrayIcon), px(kStatus), px(kBattery), px(kClock), input_width(), widget_widths());
}

/// The language of the window that has the keyboard. While the bar or one of its menus has it, the last one stays.
/// True when the bar shows something else now.
bool read_input() {
    tb::inputs::Now now = tb::inputs::now();
    if (now.target == nullptr || now.layout == nullptr) {
        return false;
    }
    const bool changed = now.layout != g.input.layout || now.native != g.input.native;
    g.input = std::move(now);
    return changed;
}

tb::InputLabel input_label_now() {
    return tb::input_label(g.input.language, g.input.country, PRIMARYLANGID(LOWORD(reinterpret_cast<ULONG_PTR>(g.input.layout))), g.input.native);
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

/// What the tooltip says about the part under the mouse; empty for none.
/// The windows a button stands for, the first first.
std::vector<HWND> windows_of(const tb::Item& item) {
    std::vector<HWND> out;
    if (item.window >= 0 && static_cast<std::size_t>(item.window) < g.windows.size()) {
        out.push_back(g.windows[static_cast<std::size_t>(item.window)].window);
    }
    for (const int other : item.others) {
        if (other >= 0 && static_cast<std::size_t>(other) < g.windows.size()) {
            out.push_back(g.windows[static_cast<std::size_t>(other)].window);
        }
    }
    return out;
}

bool holds_active(const tb::Item& item) {
    const std::vector<HWND> all = windows_of(item);
    return g.active != nullptr && std::find(all.begin(), all.end(), g.active) != all.end();
}

/// Of a button's windows the one in use, or the first.
HWND front_of(const tb::Item& item) {
    const std::vector<HWND> all = windows_of(item);
    return holds_active(item) ? g.active : all.empty() ? nullptr : all.front();
}

std::wstring tip_now() {
    if (g.hover.part == tb::Part::start) {
        return std::wstring(t(Text::tb_tip_search));
    }
    if (g.hover.part == tb::Part::window && static_cast<std::size_t>(g.hover.window) < g.items.size()) {
        const tb::Item item = g.items[static_cast<std::size_t>(g.hover.window)];
        return item.window >= 0 ? std::wstring() : g.pins[static_cast<std::size_t>(item.pin)].name; // a running program shows its windows
    }
    if (g.hover.part != tb::Part::clock) {
        return {};
    }
    switch (g.side.side) {
    case tb::Side::tray: {
        if (g_wishes.tray_menu) {
            return std::wstring(t(Text::tb_tip_tray));
        }
        const auto shown = tray_shown();
        return static_cast<std::size_t>(g.side.tray) < shown.size() ? shown[static_cast<std::size_t>(g.side.tray)]->tip : std::wstring();
    }
    case tb::Side::widget:
        return static_cast<std::size_t>(g.side.tray) < tb::widgets::shown().size() ? tb::widgets::shown()[static_cast<std::size_t>(g.side.tray)].name : std::wstring();
    case tb::Side::input:
        return g.input.name;
    case tb::Side::network:
        return std::wstring(t(g.online ? Text::tb_tip_online : Text::tb_tip_offline));
    case tb::Side::volume:
        return g.volume < 0 ? std::wstring(t(Text::tb_tip_no_sound)) : g.muted ? std::wstring(t(Text::tb_tip_muted)) : tf<Text::tb_tip_volume>(g.volume);
    case tb::Side::battery:
        return g.charging ? tf<Text::tb_tip_charging>(g.battery_percent) : tf<Text::tb_tip_battery>(g.battery_percent);
    case tb::Side::clock: {
        wchar_t date[128] = {};
        return GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, nullptr, nullptr, date, 128, nullptr) > 0 ? std::wstring(date) : std::wstring();
    }
    default:
        return {};
    }
}

TOOLINFOW tip_tool() {
    TOOLINFOW tool = {sizeof(tool)};
    tool.hwnd = g_bars.empty() ? g.main : g_bars.front().window; // one tool, of the first bar, shown wherever the mouse rests
    tool.uId = 1;
    tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    return tool;
}

void hide_tip() {
    KillTimer(g.main, kTip);
    if (g.tips != nullptr) {
        TOOLINFOW tool = tip_tool();
        SendMessageW(g.tips, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&tool));
    }
}

/// The mouse came to another part: the old tooltip goes, the new one waits for the mouse to rest.
void arm_tip() {
    hide_tip();
    if (g.tips != nullptr && g.hover.part != tb::Part::none) {
        // from one button's windows to the next one's without the wait
        SetTimer(g.main, kTip, g_preview.window != nullptr ? 120 : GetDoubleClickTime(), nullptr);
    }
}

void show_tip() {
    KillTimer(g.main, kTip);
    if (g.hover.part == tb::Part::window && static_cast<std::size_t>(g.hover.window) < g.items.size() && g.items[static_cast<std::size_t>(g.hover.window)].window >= 0) {
        if (g_preview.window == nullptr || g_preview.bar != g.main || g_preview.item != g.hover.window) {
            show_preview(g.main, g.hover.window);
        }
        return;
    }
    g.tip_text = tip_now();
    if (g.tips == nullptr || g.tip_text.empty()) {
        return;
    }
    TOOLINFOW tool = tip_tool();
    tool.lpszText = g.tip_text.data();
    SendMessageW(g.tips, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
    POINT mouse{};
    RECT bar{};
    GetCursorPos(&mouse);
    GetWindowRect(g.main, &bar);
    // above the bar; below it when the bar lies at the top of its screen
    MONITORINFO screen = {sizeof(screen)};
    GetMonitorInfoW(MonitorFromWindow(g.main, MONITOR_DEFAULTTONEAREST), &screen);
    const int above = bar.top - px(30);
    const int y = above >= screen.rcMonitor.top ? above : bar.bottom + px(4);
    SendMessageW(g.tips, TTM_TRACKPOSITION, 0, MAKELPARAM(mouse.x, y));
    SendMessageW(g.tips, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&tool));
}

void start_tips() {
    INITCOMMONCONTROLSEX classes = {sizeof(classes), ICC_TAB_CLASSES};
    InitCommonControlsEx(&classes);
    g.tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, g.main, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (g.tips != nullptr) {
        TOOLINFOW tool = tip_tool();
        tool.lpszText = g.tip_text.data();
        SendMessageW(g.tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        SendMessageW(g.tips, TTM_SETMAXTIPWIDTH, 0, px(420));
    }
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
    // the large one first: the buttons draw it larger than a title bar does, and a small one stretched looks
    // blurred and of another size than its neighbours
    for (const WPARAM kind : {static_cast<WPARAM>(ICON_BIG), static_cast<WPARAM>(ICON_SMALL2), static_cast<WPARAM>(ICON_SMALL)}) {
        DWORD_PTR icon = 0; // a hung window must not hang the bar
        if (SendMessageTimeoutW(h, WM_GETICON, kind, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &icon) != 0 && icon != 0) {
            return reinterpret_cast<HICON>(icon);
        }
    }
    if (const ULONG_PTR icon = GetClassLongPtrW(h, GCLP_HICON)) {
        return reinterpret_cast<HICON>(icon);
    }
    return reinterpret_cast<HICON>(GetClassLongPtrW(h, GCLP_HICONSM));
}

/// Pictures the bar made for windows that have none of their own, by app id or program path; kept while it runs.
std::map<std::wstring, wil::unique_hicon> g_made_icons;

/// The id a window's app has in the list of installed apps; a Store app's window carries one. Empty when it has none.
std::wstring app_id_of(HWND h) {
    constexpr PROPERTYKEY kAppId = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5}; // PKEY_AppUserModel_ID
    wil::com_ptr_nothrow<IPropertyStore> store;
    wil::unique_prop_variant value;
    if (FAILED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(&store))) || FAILED(store->GetValue(kAppId, &value)) || value.vt != VT_LPWSTR || value.pwszVal == nullptr) {
        return {};
    }
    return value.pwszVal;
}

/// The picture Windows shows for something in its shell: an installed app by its id, or a file.
wil::unique_hicon shell_picture(const std::wstring& name) {
    wil::com_ptr_nothrow<IShellItemImageFactory> factory;
    wil::unique_hbitmap colour;
    if (FAILED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(&factory))) || FAILED(factory->GetImage(SIZE{64, 64}, SIIGBF_ICONONLY, &colour))) {
        return {};
    }
    const wil::unique_hbitmap mask(CreateBitmap(64, 64, 1, 1, nullptr));
    ICONINFO info = {};
    info.fIcon = TRUE;
    info.hbmColor = colour.get();
    info.hbmMask = mask.get();
    return wil::unique_hicon(mask ? CreateIconIndirect(&info) : nullptr);
}

/// For a window without an icon: its app's picture, else its program's, else the one Windows shows for any program.
HICON stand_in_icon(HWND h, const std::wstring& program) {
    const std::wstring id = app_id_of(h);
    const std::wstring key = !id.empty() ? L"shell:AppsFolder\\" + id : program;
    if (const auto at = g_made_icons.find(key); at != g_made_icons.end()) {
        return at->second.get();
    }
    wil::unique_hicon made = id.empty() ? wil::unique_hicon() : shell_picture(key);
    SHFILEINFOW info = {};
    if (!made && !program.empty() && SHGetFileInfoW(program.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON) != 0) {
        made.reset(info.hIcon);
    }
    if (!made && SHGetFileInfoW(L"a.exe", FILE_ATTRIBUTE_NORMAL, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES) != 0) {
        made.reset(info.hIcon);
    }
    return g_made_icons.emplace(key, std::move(made)).first->second.get();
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
        if (SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_DISPLAYNAME) == 0 || info.hIcon == nullptr) {
            // a program that is gone, or has no picture: the one Windows shows for any program
            SHGetFileInfoW(L"a.exe", FILE_ATTRIBUTE_NORMAL, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES);
        }
        g.pins.push_back({path, info.szDisplayName[0] != 0 ? std::wstring(info.szDisplayName) : path, wil::unique_hicon(info.hIcon)});
    }
}

std::filesystem::path our_program(const wchar_t* component, const wchar_t* exe);

/// The programs pinned to the Windows taskbar, in the order of their names: the shortcuts Explorer keeps for them.
/// Only read: Windows' own bar finds them as they were when ours is removed.
std::vector<std::wstring> windows_pins() {
    std::vector<std::wstring> out;
    wil::unique_cotaskmem_string roaming;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) {
        return out;
    }
    const std::filesystem::path folder = std::filesystem::path(roaming.get()) / L"Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar";
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end && out.size() < tb::kMaxPins; it.increment(ec)) {
        if (!tb::same_program(it->path().extension().native(), L".lnk")) {
            continue;
        }
        const auto link = wil::CoCreateInstanceNoThrow<IShellLinkW>(CLSID_ShellLink);
        const auto file = link ? link.try_query<IPersistFile>() : wil::com_ptr_nothrow<IPersistFile>();
        wchar_t target[MAX_PATH] = {};
        if (file && SUCCEEDED(file->Load(it->path().c_str(), STGM_READ)) && SUCCEEDED(link->GetPath(target, MAX_PATH, nullptr, 0)) && target[0] != 0) {
            out.emplace_back(target);
        }
    }
    return out;
}

void load_pins() {
    const std::filesystem::path file = pins_file();
    const auto bytes = file.empty() ? Result<std::optional<std::string>>(std::optional<std::string>()) : read_file(file);
    if (bytes && !bytes.value() && !file.empty()) {
        // no pins of the user's own yet: ours in place of Explorer and Settings, then what Windows' bar had.
        // Not written down before the user changes a pin
        std::vector<std::wstring> ours;
        for (const auto& [component, exe] : {std::pair{L"files", L"wincpp-files.exe"}, std::pair{L"settings", L"wincpp-settings.exe"}}) {
            if (const std::filesystem::path program = our_program(component, exe); !program.empty()) {
                ours.push_back(program.native());
            }
        }
        show_pins(tb::first_pins(ours, windows_pins()));
        return;
    }
    if (!bytes || !bytes.value()) {
        return;
    }
    const auto pins = tb::parse_pins(*bytes.value());
    g.pins_readable = pins.has_value();
    if (pins) {
        show_pins(*pins);
    }
}

void refresh(bool redraw = true);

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

bool lies_behind(HWND window);

/// The windows as they are now. A window keeps its place on the bar; new ones go to the end. `redraw` false: the
/// bars are drawn again only when they would show something else (a title that changed is nothing they show).
void refresh(bool redraw) {
    constexpr ULONGLONG kIconWait = 10000; // some windows get their icon a moment after they open; asking costs a message each
    std::vector<HWND> now;
    EnumWindows(collect, reinterpret_cast<LPARAM>(&now));
    const std::size_t before = g.windows.size();
    std::erase_if(g.windows, [&now](const Entry& e) { return std::find(now.begin(), now.end(), e.window) == now.end(); });
    bool pictures = g.windows.size() != before; // a window went, came, or has another icon
    const ULONGLONG tick = GetTickCount64();
    for (const HWND h : now) {
        auto at = std::find_if(g.windows.begin(), g.windows.end(), [h](const Entry& e) { return e.window == h; });
        const bool fresh = at == g.windows.end();
        if (fresh) {
            g.windows.push_back({h, {}, nullptr, program_of(h), false, tick});
            at = g.windows.end() - 1;
        }
        if (fresh || (!at->own_icon && tick - at->since < kIconWait)) {
            HICON icon = icon_of(h);
            const bool own = icon != nullptr;
            if (!own) {
                icon = stand_in_icon(h, at->program);
            }
            pictures = pictures || fresh || icon != at->icon;
            at->icon = icon;
            at->own_icon = own;
        }
        wchar_t title[200] = {};
        GetWindowTextW(h, title, static_cast<int>(std::size(title)));
        at->title = title;
        if (g_gpu && g_glass) {
            (void)lies_behind(h); // so that its moving away from a bar is known for what it is
        }
    }
    if (pictures) {
        for (Bar& bar : g_bars) {
            if (bar.canvas) {
                bar.canvas->forget_icons(); // an icon's handle can come to mean another picture
            }
        }
    }
    std::vector<std::wstring> programs;
    for (const Entry& e : g.windows) {
        programs.push_back(e.program);
    }
    std::vector<tb::Item> items = tb::arrange(pin_paths(), programs);
    const HWND active = GetForegroundWindow();
    const bool same = !redraw && !pictures && items == g.items && active == g.active;
    g.items = std::move(items);
    g.active = active;
    if (g.replace) {
        // a film or a game that covers a whole screen: that screen's bar is out of its way while it is in front
        wchar_t name[64] = {};
        RECT window{};
        DWORD cloaked = 0; // a window Windows keeps unseen (a Store app's shell in waiting) is no film either
        const bool unseen = g.active != nullptr && SUCCEEDED(DwmGetWindowAttribute(g.active, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0;
        const bool candidate = !unseen && g.active != nullptr && GetClassNameW(g.active, name, static_cast<int>(std::size(name))) != 0 && !tb::desktop_class(name) && g.active != GetShellWindow() &&
                               GetWindowRect(g.active, &window); // a desktop covers its screen and is no film
        // a maximized window can have the whole screen too (under a floating dock, or before Windows has moved it out
        // of a new bar's strip): only a window without a frame is a film or a game
        const bool framed = g.active != nullptr && IsZoomed(g.active) && (GetWindowLongPtrW(g.active, GWL_STYLE) & (WS_CAPTION | WS_THICKFRAME)) != 0;
        for (const HWND bar : bar_windows()) {
            const Use use(bar);
            bool full = false, covered = false;
            MONITORINFO monitor = {sizeof(monitor)};
            if (candidate && !framed && GetMonitorInfoW(screen_of_bar(), &monitor) && MonitorFromWindow(g.active, MONITOR_DEFAULTTONULL) == screen_of_bar()) {
                const RECT& s = monitor.rcMonitor;
                full = tb::fills({window.left, window.top, window.right, window.bottom}, {s.left, s.top, s.right, s.bottom});
            }
            RECT dock{};
            if (g_dock && g_wishes.step_aside && GetWindowRect(g.main, &dock)) {
                // the dock floats over the windows; where one lies under it, it is out of the way until the mouse
                // touches the screen's lower edge
                for (const Entry& e : g.windows) {
                    RECT place{}, both{};
                    if (IsWindowVisible(e.window) && !IsIconic(e.window) && GetWindowRect(e.window, &place) && IntersectRect(&both, &place, &dock)) {
                        covered = true;
                        break;
                    }
                }
            }
            bool aside = full;
            if (Bar* state = bar_of(g.main)) {
                state->full = full;
                state->covered = covered;
                state->peek = state->peek && (covered || full);
                aside = (full || covered) && !state->peek;
            }
            if (aside != g.stepped_aside) {
                g.stepped_aside = aside;
                ShowWindow(g.main, aside ? SW_HIDE : SW_SHOWNOACTIVATE);
            }
        }
    }
    if (g.replace && !g_bars.empty()) {
        // the mouse is watched only while a bar is out of the way: ten looks a second are not for nothing
        const bool watch = std::any_of(g_bars.begin(), g_bars.end(), [](const Bar& bar) { return bar.covered || bar.full; });
        if (watch) {
            SetTimer(g_bars.front().window, kPeek, 100, nullptr);
        } else {
            KillTimer(g_bars.front().window, kPeek);
        }
    }
    if (g_dock && dock_wanted() != g_dock_wanted) {
        // a window came or went: the dock grows or shrinks around its buttons
        for (const HWND bar : bar_windows()) {
            const Use use(bar);
            take_place();
        }
    }
    if (!same) {
        redraw_all();
    }
}

/// `background`: false when the bar's ground (glass, or a pill) is drawn already.
void paint(Surface& s, const RECT& r, bool background) {
    const Palette& p = palette();
    if (background) {
        s.fill(r, p.bg);
    }
    const bool fluent = is_fluent(current_style()) && !g_dock;
    const Colour soft = mix(p.bg, p.text, 0.08F), softer = mix(p.bg, p.text, 0.05F); // under the pointer, and under the window in use
    if (background) {
        s.fill(RECT{r.left, r.top, r.right, r.top + 1}, fluent ? soft : p.line);
    }
    const tb::Layout lay = layout_now();
    const int top = px(kGap), bottom = r.bottom - px(kGap);

    const RECT start{lay.start_at, top, lay.start_at + lay.start, bottom};
    if (g.hover.part == tb::Part::start) {
        s.round(start, px(fluent ? 8 : 6), fluent ? soft : p.hover);
    }
    { // four tiles of the accent colour, in every look
        const int tile = px(9), gap = px(2), x0 = (start.left + start.right) / 2 - tile - gap / 2, y0 = (top + bottom) / 2 - tile - gap / 2;
        for (int i = 0; i < 4; ++i) {
            const int x = x0 + (i % 2) * (tile + gap), y = y0 + (i / 2) * (tile + gap);
            s.round(RECT{x, y, x + tile, y + tile}, px(3), p.accent);
        }
    }

    for (int i = 0; i < lay.shown; ++i) {
        const tb::Item& item = g.items[static_cast<std::size_t>(i)];
        // a pin whose program does not run shows the program itself, dimmed; a window shows itself
        const Entry idle{nullptr, item.window < 0 ? g.pins[static_cast<std::size_t>(item.pin)].name : std::wstring(), item.window < 0 ? g.pins[static_cast<std::size_t>(item.pin)].icon.get() : nullptr, {}, true};
        const Entry& e = item.window < 0 ? idle : g.windows[static_cast<std::size_t>(item.window)];
        const int left = lay.first + i * (lay.button + px(kGap));
        const RECT button{left, top, left + lay.button, bottom};
        const bool hovered = g.hover == tb::Hit{tb::Part::window, i};
        const bool in_use = holds_active(item), many = !item.others.empty();
        if (fluent) {
            const bool active = in_use;
            if (active || hovered) {
                s.round(button, px(8), hovered ? soft : softer, active ? std::optional<Colour>(soft) : std::nullopt);
            }
            const int big = px(24), middle = (left + left + lay.button) / 2;
            if (e.icon != nullptr) {
                s.icon(e.icon, middle - big / 2, (top + bottom - big) / 2 - px(1), big);
            }
            if (item.window >= 0) { // a running program has a mark under it: long and coloured for the one in use
                const int half = active ? px(8) : many ? px(6) : px(3); // wider for a program with several windows
                s.round(RECT{middle - half, bottom - px(3), middle + half, bottom}, px(3), active ? p.accent : p.dim);
            }
            continue;
        }
        if (in_use) {
            s.round(button, px(6), p.active);
            s.fill(RECT{left + px(14), bottom - px(3), left + lay.button - px(14), bottom - 1}, p.accent);
        } else if (hovered) {
            s.round(button, px(6), p.hover);
        }
        const int icon = px(24); // a button is its icon: the name is in the tooltip
        if (e.icon != nullptr) {
            s.icon(e.icon, left + (lay.button - icon) / 2, (top + bottom - icon) / 2, icon);
        }
        if (item.window >= 0 && !in_use) { // a program that runs has a mark under it, wider for several windows; the one in use has the line
            const int middle = left + lay.button / 2, half = many ? px(6) : px(3);
            s.round(RECT{middle - half, bottom - px(3), middle + half, bottom}, px(3), p.dim);
        }
    }

    wchar_t time[32] = {}, date[32] = {};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, g_wishes.seconds ? 0 : TIME_NOSECONDS, nullptr, nullptr, time, static_cast<int>(std::size(time)));
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, date, static_cast<int>(std::size(date)), nullptr);
    // the right side: tray icons, network, volume, battery, clock
    int x = r.right - px(kGap) - side_now();
    const auto hovered_side = [&](tb::Side side, int tray = 0) { return g.hover.part == tb::Part::clock && g.side == tb::SideHit{side, tray}; };
    int number = 0;
    const std::vector<int> widths = widget_widths();
    for (std::size_t i = 0; i < widths.size(); ++i) {
        const RECT cell{x, top, x + widths[i], bottom};
        if (hovered_side(tb::Side::widget, static_cast<int>(i))) {
            s.round(cell, px(6), p.hover);
        }
        s.label(tb::widgets::shown()[i].text, cell, p.text, DT_CENTER);
        x += widths[i];
    }
    if (g_wishes.tray_menu && tray_cells() != 0) { // the arrow the icons wait behind
        const RECT cell{x, top, x + px(kTrayIcon), bottom};
        if (hovered_side(tb::Side::tray, 0)) {
            s.round(cell, px(6), p.hover);
        }
        s.glyph(L"\xE70E", cell, p.text, 8);
        x += px(kTrayIcon);
    }
    for (const tb::TrayIcon* icon : g_wishes.tray_menu ? std::vector<const tb::TrayIcon*>() : tray_shown()) {
        const RECT cell{x, top, x + px(kTrayIcon), bottom};
        if (hovered_side(tb::Side::tray, number)) {
            s.round(cell, px(6), p.hover);
        }
        const int size = px(16);
        s.icon(reinterpret_cast<HICON>(static_cast<ULONG_PTR>(icon->icon)), x + (px(kTrayIcon) - size) / 2, (top + bottom - size) / 2, size);
        x += px(kTrayIcon);
        ++number;
    }
    if (input_width() != 0) { // two short lines, as the clock has them
        const RECT cell{x, top, x + px(kInput), bottom};
        if (hovered_side(tb::Side::input)) {
            s.round(cell, px(6), p.hover);
        }
        const tb::InputLabel words = input_label_now();
        const int centre = (top + bottom) / 2;
        if (words.bottom.empty()) {
            s.label(words.top, cell, p.text, DT_CENTER);
        } else {
            s.label(words.top, RECT{cell.left, centre - px(17), cell.right, centre + px(1)}, p.text, DT_CENTER);
            s.label(words.bottom, RECT{cell.left, centre + px(1), cell.right, centre + px(16)}, p.dim, DT_CENTER, g.clock_font.get());
        }
        x += px(kInput);
    }
    const auto status = [&](tb::Side side, const wchar_t* symbol, Colour colour) {
        const RECT cell{x, top, x + px(kStatus), bottom};
        if (hovered_side(side)) {
            s.round(cell, px(6), p.hover);
        }
        s.glyph(symbol, cell, colour, 12);
        x += px(kStatus);
    };
    status(tb::Side::network, g.online ? L"\xE774" : L"\xF384", g.online ? p.text : p.dim); // a globe, or a globe struck out
    status(tb::Side::volume, g.volume < 0 || g.muted ? L"\xE74F" : g.volume == 0 ? L"\xE992" : g.volume < 34 ? L"\xE993" : g.volume < 67 ? L"\xE994" : L"\xE995", g.volume < 0 ? p.dim : p.text);
    if (g.battery) {
        const RECT cell{x, top, x + px(kBattery), bottom};
        if (hovered_side(tb::Side::battery)) {
            s.round(cell, px(6), p.hover);
        }
        s.label(std::to_wstring(g.battery_percent) + (g.charging ? L"% +" : L"%"), cell, g.battery_percent <= 15 && !g.charging ? kBad : p.text, DT_CENTER);
    }
    const RECT clock{r.right - px(kGap) - px(kClock), top, r.right - px(kGap) - px(8), bottom};
    const int middle = (top + bottom) / 2;
    s.label(time, RECT{clock.left, middle - px(17), clock.right, middle + px(1)}, p.text, DT_RIGHT);
    s.label(date, RECT{clock.left, middle + px(1), clock.right, middle + px(16)}, p.dim, DT_RIGHT, g.clock_font.get());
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
            const bool shift_alone = GetAsyncKeyState(VK_SHIFT) < 0 && GetAsyncKeyState(VK_CONTROL) >= 0 && GetAsyncKeyState(VK_MENU) >= 0;
            // Explorer opens the Run box when it is the shell; without it nobody does. Asked at Win+R only
            const bool no_run_box = down && g.keys.win && key->vkCode == 'R' && !explorer_has_taskbar();
            // the same for the keys that put windows away. The numbers mean the buttons one sees, and those are ours
            const DWORD vk = key->vkCode;
            const bool window_key = vk == 'D' || vk == 'M' || vk == VK_HOME || vk == 'S' || vk == 'Q' || vk == 'N';
            const bool nobody = down && g.keys.win && window_key && !explorer_has_taskbar();
            const tb::ShellKeys shell{true, nobody, nobody && !g.notify.empty()};
            const tb::KeyResult result = tb::on_key(g.keys, vk, down, others, no_run_box, !g.settings.empty(), shift_alone, !g.files.empty(), !g.clip.empty(), shell);
            if (result.action != tb::KeyAction::none) {
                PostMessageW(g.main, kKey, static_cast<WPARAM>(result.action), static_cast<LPARAM>(result.number));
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

/// Windows' own Run box. It lives in shell32 and needs no Explorer; a process of its own, as the box waits for its answer.
void open_run_box() {
    wchar_t system[MAX_PATH] = {};
    if (const UINT n = GetSystemDirectoryW(system, MAX_PATH); n > 0 && n < MAX_PATH) {
        const std::wstring host = std::wstring(system) + L"\\rundll32.exe";
        ShellExecuteW(nullptr, L"open", host.c_str(), L"shell32.dll,#61", nullptr, SW_SHOWNORMAL);
    }
}

std::vector<HWND> g_lowered; // the windows put away together, the front one first

/// Brings back what was put away together and is still down.
void raise_all() {
    for (auto one = g_lowered.rbegin(); one != g_lowered.rend(); ++one) { // the last one lowered was at the back
        if (IsWindow(*one) && IsIconic(*one)) {
            ShowWindowAsync(*one, SW_SHOWNOACTIVATE);
        }
    }
    g_lowered.clear();
}

/// Puts every open window away but `except`. What an earlier call put away and is still down stays on the list.
void lower_all(HWND except) {
    std::vector<HWND> before = std::exchange(g_lowered, {});
    for (HWND one = GetTopWindow(nullptr); one != nullptr; one = GetWindow(one, GW_HWNDNEXT)) { // from the front to the back
        const bool listed = std::any_of(g.windows.begin(), g.windows.end(), [one](const Entry& e) { return e.window == one; });
        if (listed && one != except && IsIconic(one) == FALSE && (GetWindowLongPtrW(one, GWL_STYLE) & WS_MINIMIZEBOX) != 0) {
            g_lowered.push_back(one);
            ShowWindowAsync(one, SW_SHOWMINNOACTIVE);
        }
    }
    for (HWND one : before) {
        if (IsWindow(one) && IsIconic(one) && std::find(g_lowered.begin(), g_lowered.end(), one) == g_lowered.end()) {
            g_lowered.push_back(one);
        }
    }
}

[[nodiscard]] bool all_down() {
    return !g_lowered.empty() && std::all_of(g_lowered.begin(), g_lowered.end(), [](HWND one) { return !IsWindow(one) || IsIconic(one) != FALSE; });
}

/// "Show the desktop": every open window goes down; asked again while they are still down, the same ones come back.
void show_desktop() {
    const bool open = std::any_of(g.windows.begin(), g.windows.end(), [](const Entry& e) {
        return IsWindow(e.window) && !IsIconic(e.window) && (GetWindowLongPtrW(e.window, GWL_STYLE) & WS_MINIMIZEBOX) != 0;
    });
    if (all_down() && !open) {
        raise_all();
    } else {
        lower_all(nullptr);
    }
}

/// Win+Home: everything but the window in use goes down, and comes back the second time.
void lower_others() {
    const HWND front = GetForegroundWindow();
    const bool open = std::any_of(g.windows.begin(), g.windows.end(), [front](const Entry& e) {
        return e.window != front && IsWindow(e.window) && !IsIconic(e.window) && (GetWindowLongPtrW(e.window, GWL_STYLE) & WS_MINIMIZEBOX) != 0;
    });
    if (all_down() && !open) {
        raise_all();
    } else {
        lower_all(front);
    }
}

/// Win+1 to Win+9: the program of that button. Not running, it starts; with several windows each press shows the next.
void press_number(std::size_t place, bool another) {
    if (place >= g.items.size()) {
        return;
    }
    const tb::Item item = g.items[place];
    const std::vector<HWND> all = windows_of(item);
    if (another || all.empty()) {
        const std::wstring what = item.pin >= 0 ? g.pins[static_cast<std::size_t>(item.pin)].path
            : item.window >= 0                  ? std::wstring(g.windows[static_cast<std::size_t>(item.window)].program)
                                                : std::wstring();
        if (!what.empty()) {
            ShellExecuteW(nullptr, L"open", what.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return;
    }
    const auto in_use = std::find(all.begin(), all.end(), GetForegroundWindow());
    if (all.size() == 1 || in_use == all.end()) {
        activate(front_of(item));
    } else {
        activate(std::next(in_use) == all.end() ? all.front() : *std::next(in_use));
    }
}

enum class Spread { cascade, stacked, side_by_side };
/// Lays the open windows of the pointer's screen out over its work area, as the Windows 10 taskbar's menu did.
void spread(Spread how) {
    POINT pointer{};
    GetCursorPos(&pointer);
    const HMONITOR screen = MonitorFromPoint(pointer, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfoW(screen, &info)) {
        return;
    }
    std::vector<HWND> open;
    for (const Entry& e : g.windows) {
        if (IsWindow(e.window) && IsIconic(e.window) == FALSE && MonitorFromWindow(e.window, MONITOR_DEFAULTTONULL) == screen
            && (GetWindowLongPtrW(e.window, GWL_STYLE) & WS_THICKFRAME) != 0) {
            open.push_back(e.window);
        }
    }
    if (open.empty()) {
        return;
    }
    if (how == Spread::cascade) {
        CascadeWindows(nullptr, MDITILE_ZORDER, &info.rcWork, static_cast<UINT>(open.size()), open.data());
    } else {
        TileWindows(nullptr, how == Spread::stacked ? MDITILE_HORIZONTAL : MDITILE_VERTICAL, &info.rcWork, static_cast<UINT>(open.size()), open.data());
    }
}

/// The folder of a program, with the program picked, in the file manager that opens folders on this PC.
void open_location(const std::wstring& program) {
    if (const PIDLIST_ABSOLUTE name = ILCreateFromPathW(program.c_str())) {
        SHOpenFolderAndSelectItems(name, 0, nullptr, 0);
        ILFree(name);
    }
}

void menu(const tb::Hit& at) {
    POINT where{};
    GetCursorPos(&where);
    close_preview();
    const auto line = [] { return MenuLine{}; };
    if (at.part == tb::Part::window && static_cast<std::size_t>(at.window) < g.items.size()) {
        // what a window's own menu offers, and what the bar adds: another window of the program, its pin and its folder
        enum class Do : UINT { none, again, as_admin, restore, minimize, maximize, pin, location, end, close, close_all };
        const auto item_of = [](Text label, Do one) { return MenuLine{std::wstring(t(label)), static_cast<UINT>(one), false, {}}; };
        const tb::Item item = g.items[static_cast<std::size_t>(at.window)];
        std::vector<MenuLine> items;
        if (item.window < 0) { // a pinned program that is not running
            const std::wstring program = g.pins[static_cast<std::size_t>(item.pin)].path;
            items = {item_of(Text::tm_open, Do::again), item_of(Text::la_m_admin, Do::as_admin), item_of(Text::tm_location, Do::location), line(), item_of(Text::tb_unpin, Do::pin)};
            switch (static_cast<Do>(choose(g.main, items, where.x, where.y))) {
            case Do::again:
                ShellExecuteW(nullptr, L"open", program.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                break;
            case Do::as_admin:
                ShellExecuteW(nullptr, L"runas", program.c_str(), nullptr, nullptr, SW_SHOWNORMAL); // Windows asks first
                break;
            case Do::location:
                open_location(program);
                break;
            case Do::pin:
                change_pin(program, false);
                break;
            default:
                break;
            }
            return;
        }
        const std::vector<HWND> all = windows_of(item);
        const HWND target = front_of(item); // of several windows the one in use, or the first
        const std::wstring program = g.windows[static_cast<std::size_t>(item.window)].program;
        const LONG_PTR style = GetWindowLongPtrW(target, GWL_STYLE);
        const bool tiny = IsIconic(target) != FALSE, big = IsZoomed(target) != FALSE;
        if (tb::can_pin(program)) {
            items.insert(items.end(), {item_of(Text::fm_m_new_window, Do::again), item_of(Text::la_m_admin, Do::as_admin), line()});
        }
        if (tiny || big) {
            items.push_back(item_of(Text::tb_restore, Do::restore));
        }
        if (!tiny && (style & WS_MINIMIZEBOX) != 0) {
            items.push_back(item_of(Text::tb_minimize, Do::minimize));
        }
        if (!big && (style & WS_MAXIMIZEBOX) != 0) {
            items.push_back(item_of(Text::tb_maximize, Do::maximize));
        }
        items.push_back(line());
        if (item.pin >= 0) {
            items.push_back(item_of(Text::tb_unpin, Do::pin));
        } else if (tb::can_pin(program)) {
            items.push_back(item_of(Text::tb_pin, Do::pin));
        }
        if (!program.empty()) {
            items.insert(items.end(), {item_of(Text::tm_location, Do::location), line()});
        }
        items.insert(items.end(), {item_of(Text::tm_end, Do::end), item_of(Text::tb_close_window, Do::close)});
        if (all.size() > 1) {
            items.push_back(item_of(Text::tb_close_all, Do::close_all));
        }
        const Do picked = static_cast<Do>(choose(g.main, items, where.x, where.y));
        if (picked == Do::none || !IsWindow(target)) {
            return;
        }
        switch (picked) {
        case Do::again:
            ShellExecuteW(nullptr, L"open", program.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case Do::as_admin:
            ShellExecuteW(nullptr, L"runas", program.c_str(), nullptr, nullptr, SW_SHOWNORMAL); // Windows asks first
            break;
        case Do::restore:
            ShowWindowAsync(target, SW_RESTORE);
            SetForegroundWindow(target);
            break;
        case Do::minimize:
            ShowWindowAsync(target, SW_MINIMIZE);
            break;
        case Do::maximize:
            ShowWindowAsync(target, SW_MAXIMIZE);
            SetForegroundWindow(target);
            break;
        case Do::pin:
            change_pin(program, item.pin < 0);
            break;
        case Do::location:
            open_location(program);
            break;
        case Do::end: { // for a program that no longer answers its cross: unsaved work in it is lost
            DWORD process = 0;
            GetWindowThreadProcessId(target, &process);
            if (const wil::unique_process_handle handle(OpenProcess(PROCESS_TERMINATE, FALSE, process)); handle) {
                TerminateProcess(handle.get(), 1);
            }
            break;
        }
        case Do::close:
            PostMessageW(target, WM_SYSCOMMAND, SC_CLOSE, 0); // asks, as the window's own cross does: unsaved work gets its question
            break;
        case Do::close_all:
            for (const HWND one : all) {
                PostMessageW(one, WM_SYSCOMMAND, SC_CLOSE, 0);
            }
            break;
        case Do::none:
            break;
        }
        return;
    }
    // the bar itself. The bar that stands in for Windows' has no "close" here: that is "wincpp-taskbar --restore",
    // or Remove WinCpp in the installer
    enum class Do : UINT { none, search, cascade, stacked, side_by_side, desktop, tasks, settings, close };
    const auto item_of = [](Text label, Do one) { return MenuLine{std::wstring(t(label)), static_cast<UINT>(one), false, {}}; };
    const std::filesystem::path tasks = our_program(L"taskmgr", L"wincpp-taskmgr.exe"), settings = our_program(L"settings", L"wincpp-settings.exe");
    std::vector<MenuLine> items = {item_of(Text::tb_search, Do::search), line(), item_of(Text::tb_cascade, Do::cascade), item_of(Text::tb_stacked, Do::stacked),
        item_of(Text::tb_side_by_side, Do::side_by_side), item_of(Text::tb_show_desktop, Do::desktop), line(), item_of(Text::tm_title, Do::tasks)};
    if (!settings.empty() || g.replace) {
        items.insert(items.end(), {line(), item_of(Text::tb_settings, Do::settings)});
    }
    if (!g.replace) {
        items.insert(items.end(), {line(), item_of(Text::tb_exit, Do::close)});
    }
    switch (static_cast<Do>(choose(g.main, items, where.x, where.y))) {
    case Do::search:
        tb::start::toggle(g.main); // the box of the Start menu
        break;
    case Do::cascade:
        spread(Spread::cascade);
        break;
    case Do::stacked:
        spread(Spread::stacked);
        break;
    case Do::side_by_side:
        spread(Spread::side_by_side);
        break;
    case Do::desktop:
        show_desktop();
        break;
    case Do::tasks: // ours, or whatever Windows starts under that name
        ShellExecuteW(nullptr, L"open", tasks.empty() ? L"taskmgr.exe" : tasks.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case Do::settings:
        if (settings.empty()) {
            ShellExecuteW(nullptr, L"open", L"ms-settings:taskbar", nullptr, nullptr, SW_SHOWNORMAL);
        } else {
            ShellExecuteW(nullptr, L"open", settings.c_str(), L"taskbar", nullptr, SW_SHOWNORMAL); // its Taskbar page
        }
        break;
    case Do::close:
        if (!g_bars.empty()) {
            DestroyWindow(g_bars.front().window); // the first bar takes the others with it
        }
        break;
    case Do::none:
        break;
    }
}

void toggle_tray_menu();
void tray_send(const tb::TrayIcon& icon, bool right);

/// A click on the right side. Tray icons get the mouse messages their owner asked for; network, volume and clock
/// open the quick panel, or their Settings page where the panel is not installed (and with the right button).
/// The list of the user's keyboard layouts and input methods, the one in use ticked. A pick changes it for the
/// window that had the keyboard when the bar was clicked, and with it for the session.
void input_menu() {
    enum : UINT { kNative = 1000, kLatin, kSettings };
    const tb::inputs::Now at = g.input;
    const std::vector<tb::inputs::Method> methods = tb::inputs::list(at);
    std::vector<MenuLine> items;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        items.push_back({methods[i].name, static_cast<UINT>(i + 1), methods[i].current, {}});
    }
    const WORD primary = PRIMARYLANGID(LOWORD(reinterpret_cast<ULONG_PTR>(at.layout)));
    if (primary == LANG_CHINESE || primary == LANG_JAPANESE || primary == LANG_KOREAN) {
        items.push_back({});
        items.push_back({std::wstring(t(Text::tb_input_native)), kNative, at.native, {}});
        items.push_back({std::wstring(t(Text::tb_input_latin)), kLatin, !at.native, {}});
    }
    items.push_back({});
    items.push_back({std::wstring(t(Text::tb_input_settings)), kSettings, false, {}});
    POINT where{};
    GetCursorPos(&where);
    close_preview();
    const UINT picked = choose(g.main, items, where.x, where.y);
    const HWND target = IsWindow(at.target) ? at.target : nullptr;
    if (picked == kSettings) {
        if (g.settings.empty()) {
            ShellExecuteW(nullptr, L"open", L"ms-settings:regionlanguage", nullptr, nullptr, SW_SHOWNORMAL);
        } else {
            ShellExecuteW(nullptr, L"open", g.settings.c_str(), L"language", nullptr, SW_SHOWNORMAL); // its Time and language page
        }
    } else if (picked == kNative || picked == kLatin) {
        tb::inputs::set_native(target, picked == kNative);
    } else if (picked >= 1 && picked <= methods.size()) {
        tb::inputs::use(methods[picked - 1], target);
    }
    if (read_input()) {
        redraw_all();
    }
}

void side_click(const tb::SideHit& at, bool right) {
    if (at.side == tb::Side::input) {
        input_menu();
        return;
    }
    if (at.side == tb::Side::widget) {
        tb::widgets::click(static_cast<std::size_t>(at.tray));
        return;
    }
    if (at.side == tb::Side::network || at.side == tb::Side::volume || at.side == tb::Side::clock) {
        if (const std::filesystem::path panel = our_program(L"panel", L"wincpp-panel.exe"); !panel.empty() && !right) {
            ShellExecuteW(nullptr, L"open", panel.c_str(), at.side == tb::Side::clock ? L"--clock" : nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
    }
    const wchar_t* page = at.side == tb::Side::network ? L"ms-settings:network-status"
        : at.side == tb::Side::volume ? L"ms-settings:sound"
        : at.side == tb::Side::battery ? L"ms-settings:powersleep"
        : at.side == tb::Side::clock ? L"ms-settings:dateandtime"
        : nullptr;
    if (page != nullptr) {
        // our Settings reads Windows' addresses and has these pages
        if (!g.settings.empty()) {
            ShellExecuteW(nullptr, L"open", g.settings.c_str(), page, nullptr, SW_SHOWNORMAL);
        } else if (at.side == tb::Side::clock) { // Windows' Settings shows only its splash where Explorer is not the shell
            ShellExecuteW(nullptr, L"open", L"control.exe", L"timedate.cpl", nullptr, SW_SHOWNORMAL);
        } else {
            ShellExecuteW(nullptr, L"open", page, nullptr, nullptr, SW_SHOWNORMAL);
        }
        return;
    }
    const std::vector<const tb::TrayIcon*> shown = tray_shown();
    if (at.side == tb::Side::tray && g_wishes.tray_menu) {
        toggle_tray_menu();
        return;
    }
    if (at.side != tb::Side::tray || static_cast<std::size_t>(at.tray) >= shown.size()) {
        return;
    }
    tray_send(*shown[static_cast<std::size_t>(at.tray)], right);
}

/// A tray icon gets the mouse messages its owner asked for.
void tray_send(const tb::TrayIcon& icon, bool right) {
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

// ---- notifications of tray icons ("balloons"): each is a card of wincpp-notify, which ends with 10 when it was clicked ----

struct Balloon {
    std::uint32_t window = 0, id = 0; // whose
    wil::unique_process_information card;
    HANDLE wait = nullptr;
};
std::map<std::uint32_t, Balloon> g_balloons; // on screen now
std::uint32_t g_last_balloon = 0;
constexpr std::size_t kMaxBalloons = 5; // as many as fit above each other; a program that floods gets no more
constexpr DWORD kCardClicked = 10;

void tell_balloon(const Balloon& balloon, UINT what) {
    const auto icon = std::ranges::find_if(g.tray, [&](const tb::TrayIcon& i) { return i.window == balloon.window && i.id == balloon.id; });
    if (icon != g.tray.end()) {
        POINT where{};
        GetCursorPos(&where);
        const tb::TrayClick click = tb::tray_click(*icon, what, where.x, where.y);
        PostMessageW(reinterpret_cast<HWND>(static_cast<ULONG_PTR>(icon->window)), click.message, static_cast<WPARAM>(click.wparam), static_cast<LPARAM>(click.lparam));
    }
}

/// Takes the cards of this icon away: it has something newer to say, or nothing any more.
void close_balloons(std::uint32_t window, std::uint32_t id) {
    for (const auto& [number, balloon] : g_balloons) {
        if (balloon.window == window && balloon.id == id) {
            EnumThreadWindows(balloon.card.dwThreadId, [](HWND h, LPARAM) -> BOOL { return PostMessageW(h, WM_CLOSE, 0, 0), TRUE; }, 0);
        }
    }
}

void show_balloon(const tb::TrayMessage& message) {
    close_balloons(message.icon.window, message.icon.id);
    if (g.notify.empty() || message.balloon_text.empty() || g_balloons.size() >= kMaxBalloons) {
        return;
    }
    Balloon balloon;
    balloon.window = message.icon.window;
    balloon.id = message.icon.id;
    const std::wstring program = program_of(reinterpret_cast<HWND>(static_cast<ULONG_PTR>(balloon.window)));
    std::wstring line = tb::quoted(g.notify.native()) + L" --tray " + tb::quoted(program) + L" " + tb::quoted(message.balloon_title) + L" " + tb::quoted(message.balloon_text);
    STARTUPINFOW start = {};
    start.cb = sizeof(start);
    wil::unique_process_information made;
    if (!CreateProcessW(g.notify.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &made)) {
        return;
    }
    balloon.card = std::move(made);
    const std::uint32_t number = ++g_last_balloon;
    const auto ended = [](void* context, BOOLEAN) { PostMessageW(g.main, kBalloon, reinterpret_cast<WPARAM>(context), 0); };
    if (!RegisterWaitForSingleObject(&balloon.wait, balloon.card.hProcess, ended, reinterpret_cast<void*>(static_cast<ULONG_PTR>(number)), INFINITE, WT_EXECUTEONLYONCE)) {
        return; // the card shows all the same; only its owner hears nothing of a click
    }
    tell_balloon(balloon, 0x0402); // NIN_BALLOONSHOW
    g_balloons.emplace(number, std::move(balloon));
}

void balloon_done(std::uint32_t number) {
    const auto at = g_balloons.find(number);
    if (at == g_balloons.end()) {
        return;
    }
    DWORD code = 0;
    GetExitCodeProcess(at->second.card.hProcess, &code);
    static_cast<void>(UnregisterWait(at->second.wait)); // it has fired: nothing is left to wait for
    tell_balloon(at->second, code == kCardClicked ? 0x0405 : 0x0404); // NIN_BALLOONUSERCLICK, NIN_BALLOONTIMEOUT
    g_balloons.erase(at);
}

// ---- the menu of tray icons: a small window over the arrow ----

constexpr wchar_t kTrayMenuClass[] = L"WinCppTrayMenu";
constexpr int kMenuCell = 40, kMenuColumns = 5, kMenuPad = 8, kMenuTip = 26;
HWND g_tray_window = nullptr;
int g_tray_hot = -1;

int tray_menu_at(int x, int y) {
    const int column = (x - px(kMenuPad)) / px(kMenuCell), row = (y - px(kMenuPad)) / px(kMenuCell);
    const int index = row * kMenuColumns + column;
    return x >= px(kMenuPad) && y >= px(kMenuPad) && column < kMenuColumns && index < static_cast<int>(tray_shown().size()) ? index : -1;
}

LRESULT CALLBACK tray_menu_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, [](HDC dc, const RECT& all) {
            const Palette& p = palette();
            round_rect(dc, all, 0, p.bg, p.line);
            const std::vector<const tb::TrayIcon*> shown = tray_shown();
            for (int i = 0; i < static_cast<int>(shown.size()); ++i) {
                const int x = px(kMenuPad) + (i % kMenuColumns) * px(kMenuCell), y = px(kMenuPad) + (i / kMenuColumns) * px(kMenuCell);
                if (i == g_tray_hot) {
                    round_rect(dc, {x + px(2), y + px(2), x + px(kMenuCell) - px(2), y + px(kMenuCell) - px(2)}, px(8), p.hover);
                }
                const int size = px(20);
                DrawIconEx(dc, x + (px(kMenuCell) - size) / 2, y + (px(kMenuCell) - size) / 2, reinterpret_cast<HICON>(static_cast<ULONG_PTR>(shown[static_cast<std::size_t>(i)]->icon)), size, size, 0,
                    nullptr, DI_NORMAL);
            }
            if (g_tray_hot >= 0 && g_tray_hot < static_cast<int>(shown.size())) { // what the icon under the pointer is
                const auto old = wil::SelectObject(dc, ui_font());
                label(dc, shown[static_cast<std::size_t>(g_tray_hot)]->tip, {px(kMenuPad) + px(4), all.bottom - px(kMenuTip), all.right - px(kMenuPad), all.bottom - px(2)}, p.dim,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            }
        });
        return 0;
    case WM_MOUSEMOVE: {
        const int hot = tray_menu_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (hot != g_tray_hot) {
            g_tray_hot = hot;
            InvalidateRect(h, nullptr, FALSE);
        }
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tray_hot = -1;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        const std::vector<const tb::TrayIcon*> shown = tray_shown();
        if (const int index = tray_menu_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); index >= 0) {
            const tb::TrayIcon icon = *shown[static_cast<std::size_t>(index)]; // a copy: the list may change while its owner answers
            tray_send(icon, msg == WM_RBUTTONUP); // the owner's window or menu takes the front, and this one closes
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            DestroyWindow(h);
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            DestroyWindow(h);
        }
        return 0;
    case WM_DESTROY:
        g_tray_window = nullptr;
        g_tray_hot = -1;
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

/// Opens the menu over the pointer's place on the bar, or closes it.
void toggle_tray_menu() {
    if (g_tray_window != nullptr) {
        DestroyWindow(g_tray_window);
        return;
    }
    const int icons = static_cast<int>(tray_shown().size());
    if (icons == 0) {
        return;
    }
    static const ATOM made = [] {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = tray_menu_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kTrayMenuClass;
        return RegisterClassW(&wc);
    }();
    POINT pointer{};
    GetCursorPos(&pointer);
    RECT bar{};
    GetWindowRect(g.main, &bar);
    MONITORINFO screen = {sizeof(screen)};
    GetMonitorInfoW(MonitorFromWindow(g.main, MONITOR_DEFAULTTONEAREST), &screen);
    const int width = px(kMenuPad) * 2 + std::min(icons, kMenuColumns) * px(kMenuCell);
    const int height = px(kMenuPad) + ((icons + kMenuColumns - 1) / kMenuColumns) * px(kMenuCell) + px(kMenuTip);
    const int x = std::clamp(static_cast<int>(pointer.x) - width / 2, static_cast<int>(screen.rcMonitor.left) + px(8), std::max(static_cast<int>(screen.rcMonitor.right) - width - px(8), static_cast<int>(screen.rcMonitor.left)));
    g_tray_window = made == 0 ? nullptr : CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kTrayMenuClass, L"", WS_POPUP, x, bar.top - height - px(8), width, height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (g_tray_window != nullptr) {
        round_window(g_tray_window, true);
        ShowWindow(g_tray_window, SW_SHOW);
        SetForegroundWindow(g_tray_window); // so that a click elsewhere closes it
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
            for (Bar& bar : g_bars) {
                if (bar.canvas) {
                    bar.canvas->forget_icons(); // a program may send another picture under the handle of its last
                }
            }
            redraw_all();
        }
        if (message->has_balloon) {
            show_balloon(*message); // after the icon is known: it says how its owner wants to be told of a click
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

/// A floating dock that a window covers comes up while the mouse is at the lower edge of its screen, and goes again
/// half a second after the mouse left it. While a menu of the bar is open it stays.
void peek_docks() {
    if (!g.replace) {
        return;
    }
    POINT at{};
    DWORD process = 0;
    if (!GetCursorPos(&at)) {
        return;
    }
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    const bool ours = process == GetCurrentProcessId() || g_preview.window != nullptr; // a menu or the windows' pictures are open
    store_bar(); // the bar in g is one of them: its state is changed where it is kept
    for (Bar& bar : g_bars) {
        MONITORINFO monitor = {sizeof(monitor)};
        RECT place{};
        if ((!bar.covered && !bar.full) || !GetMonitorInfoW(bar.screen, &monitor) || !GetWindowRect(bar.window, &place)) {
            continue;
        }
        if (!bar.peek) {
            // a film or a game keeps its lower edge: only the Windows key calls the bar up over it
            if (!bar.full && PtInRect(&monitor.rcMonitor, at) && at.y >= monitor.rcMonitor.bottom - 2) {
                bar.peek = true;
                bar.away = 0;
                bar.stepped_aside = false;
                ShowWindow(bar.window, SW_SHOWNOACTIVATE);
            }
            continue;
        }
        const RECT close{place.left - px(16), place.top - px(16), place.right + px(16), monitor.rcMonitor.bottom};
        if (ours || PtInRect(&close, at)) {
            bar.away = 0;
        } else if (++bar.away >= 5) {
            bar.peek = false;
            bar.stepped_aside = true;
            ShowWindow(bar.window, SW_HIDE);
        }
    }
    if (const Bar* now = bar_of(g.main)) {
        g.stepped_aside = now->stepped_aside;
    }
}

/// The Windows key shows the main screen's bar where a window keeps it out of the way; it goes again once the Start
/// menu is shut and the mouse is elsewhere.
void call_up_bar() {
    if (g_bars.empty()) {
        return;
    }
    store_bar();
    Bar& bar = g_bars.front();
    if (bar.stepped_aside) {
        bar.peek = true;
        bar.away = 0;
        bar.stepped_aside = false;
        ShowWindow(bar.window, SW_SHOWNOACTIVATE);
    }
    if (const Bar* now = bar_of(g.main)) {
        g.stepped_aside = now->stepped_aside;
    }
}

/// True when the window lies over a bar's glass, or did when it was last heard of: only then can what it did have
/// changed the screen behind a bar. What this misses (a wallpaper, a window never heard of) the look every five
/// seconds finds.
bool lies_behind(HWND window) {
    RECT place{};
    bool over = false;
    if (IsWindowVisible(window) && !IsIconic(window) && GetWindowRect(window, &place)) {
        for (const Bar& bar : g_bars) {
            RECT glass{}, both{};
            if (GetWindowRect(bar.window, &glass)) {
                InflateRect(&glass, 64, 64); // the glass shows a little of what is around the bar
                over = over || IntersectRect(&both, &place, &glass) != FALSE;
            }
        }
    }
    const auto at = std::find(g_over_bars.begin(), g_over_bars.end(), window);
    const bool was = at != g_over_bars.end();
    if (over && !was) {
        if (g_over_bars.size() >= 256) {
            g_over_bars.clear(); // windows that went without a word must not pile up
        }
        g_over_bars.push_back(window);
    } else if (!over && was) {
        g_over_bars.erase(at);
    }
    return over || was;
}

void CALLBACK on_event(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (object == OBJID_WINDOW && child == 0 && window != nullptr && GetAncestor(window, GA_ROOT) == window) {
        SetTimer(g.main, kRefresh, 120, nullptr); // many events at once make one refresh
        if (g_gpu && g_glass && event != EVENT_OBJECT_NAMECHANGE && lies_behind(window)) {
            SetTimer(g.main, kGlass, 400, nullptr); // a window moved, came or went: once it rests, the glass shows it
        }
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
        hold_minimized(nullptr);
        free_strips(); // before Windows' taskbar is back: it takes its own strip then
        restore_windows_taskbar();
    }
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

// ---- the windows of a button as small pictures above it ----

constexpr wchar_t kPreviewClass[] = L"WinCppTaskbarPreview";
constexpr UINT_PTR kPreviewWatch = 1;
constexpr int kPreviewPad = 8, kPreviewTitle = 30, kPreviewPicture = 132, kPreviewWide = 232;

void close_preview() {
    for (const HTHUMBNAIL thumb : g_preview.thumbs) {
        if (thumb != nullptr) {
            DwmUnregisterThumbnail(thumb);
        }
    }
    const HWND window = g_preview.window;
    g_preview = {};
    if (window != nullptr) {
        DestroyWindow(window);
    }
}

/// The place of window `i` in the preview: its title's line and the picture under it.
RECT preview_cell(HWND h, std::size_t i) {
    const int count = static_cast<int>(std::max<std::size_t>(g_preview.targets.size(), 1)), pad = px(kPreviewPad);
    const int wide = (static_cast<int>(client(h).cx) - pad) / count - pad;
    const int left = pad + static_cast<int>(i) * (wide + pad);
    return RECT{left, pad, left + wide, pad + px(kPreviewTitle) + px(kPreviewPicture)};
}

RECT preview_cross(const RECT& cell) {
    return RECT{cell.right - px(28), cell.top + px(2), cell.right - px(2), cell.top + px(kPreviewTitle) - px(2)};
}

const Entry* entry_of(HWND window) {
    const auto found = std::find_if(g.windows.begin(), g.windows.end(), [window](const Entry& e) { return e.window == window; });
    return found != g.windows.end() ? &*found : nullptr;
}

void paint_preview(HDC dc, const RECT& all) {
    const Palette& p = palette();
    fill(dc, all, p.bg);
    for (std::size_t i = 0; i < g_preview.targets.size(); ++i) {
        const RECT cell = preview_cell(g_preview.window, i);
        const bool hot = g_preview.hot == i;
        if (hot) {
            round_rect(dc, cell, px(8), p.hover);
        }
        const Entry* e = entry_of(g_preview.targets[i]);
        const int line = px(kPreviewTitle);
        if (e != nullptr && e->icon != nullptr) {
            DrawIconEx(dc, cell.left + px(8), cell.top + (line - px(16)) / 2, e->icon, px(16), px(16), 0, nullptr, DI_NORMAL);
            if (g_preview.thumbs[i] == nullptr) { // minimized: Windows has no picture of it
                const int big = px(48);
                DrawIconEx(dc, (cell.left + cell.right - big) / 2, cell.top + line + (px(kPreviewPicture) - big) / 2, e->icon, big, big, 0, nullptr, DI_NORMAL);
            }
        }
        label(dc, e != nullptr ? e->title : std::wstring(), {cell.left + px(30), cell.top, cell.right - px(hot ? 30 : 6), cell.top + line}, p.text,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (hot) {
            const RECT cross = preview_cross(cell);
            if (g_preview.hot_close) {
                round_rect(dc, cross, px(6), kBad);
            }
            glyph(dc, L"\xE8BB", cross, p.text, 8);
        }
    }
}

LRESULT CALLBACK preview_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, paint_preview);
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        const POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        std::optional<std::size_t> hot;
        bool cross = false;
        for (std::size_t i = 0; i < g_preview.targets.size(); ++i) {
            const RECT cell = preview_cell(h, i), close = preview_cross(cell);
            if (PtInRect(&cell, at)) {
                hot = i;
                cross = PtInRect(&close, at) != FALSE;
            }
        }
        if (hot != g_preview.hot || cross != g_preview.hot_close) {
            g_preview.hot = hot;
            g_preview.hot_close = cross;
            InvalidateRect(h, nullptr, FALSE);
        }
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_preview.hot.reset();
        g_preview.hot_close = false;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
    case WM_MBUTTONUP:
        if (g_preview.hot && *g_preview.hot < g_preview.targets.size()) {
            const HWND target = g_preview.targets[*g_preview.hot];
            const bool shut = g_preview.hot_close || msg == WM_MBUTTONUP;
            close_preview();
            if (shut) {
                PostMessageW(target, WM_SYSCOMMAND, SC_CLOSE, 0); // asks, as the window's own cross does
            } else {
                if (IsIconic(target)) {
                    ShowWindow(target, SW_RESTORE);
                }
                SetForegroundWindow(target);
            }
        }
        return 0;
    case WM_TIMER:
        if (wp == kPreviewWatch && h == g_preview.window) {
            // gone with a window of it, and a little after the mouse left both it and its button
            if (!std::all_of(g_preview.targets.begin(), g_preview.targets.end(), [](HWND one) { return IsWindow(one) != FALSE; })) {
                close_preview();
                return 0;
            }
            POINT at{};
            RECT place{};
            GetCursorPos(&at);
            GetWindowRect(h, &place);
            InflateRect(&place, px(4), px(10)); // the gap down to the bar belongs to it
            bool close_by = PtInRect(&place, at) != FALSE;
            if (!close_by && WindowFromPoint(at) == g_preview.bar) {
                const Use use(g_preview.bar);
                POINT in = at;
                ScreenToClient(g_preview.bar, &in);
                close_by = tb::hit(layout_now(), client(g_preview.bar).cx, px(kGap), in.x) == tb::Hit{tb::Part::window, g_preview.item};
            }
            if (close_by) {
                g_preview.away = 0;
            } else if (++g_preview.away >= 3) {
                close_preview();
            }
        }
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

void show_preview(HWND bar, int item) {
    close_preview();
    hide_tip();
    if (item < 0 || static_cast<std::size_t>(item) >= g.items.size() || g.items[static_cast<std::size_t>(item)].window < 0) {
        return;
    }
    static const bool registered = [] {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = preview_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kPreviewClass;
        return RegisterClassW(&wc) != 0;
    }();
    if (!registered) {
        return;
    }
    const std::vector<HWND> targets = windows_of(g.items[static_cast<std::size_t>(item)]);
    RECT of_bar{};
    GetWindowRect(bar, &of_bar);
    MONITORINFO screen = {sizeof(screen)};
    GetMonitorInfoW(MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST), &screen);
    const int count = static_cast<int>(targets.size()), pad = px(kPreviewPad), room = screen.rcMonitor.right - screen.rcMonitor.left - px(16);
    const int wide = std::clamp((room - pad) / count - pad, px(90), px(kPreviewWide)); // many windows: narrower pictures
    const int width = pad + count * (wide + pad), height = pad * 2 + px(kPreviewTitle) + px(kPreviewPicture);
    // over the middle of its button, inside the screen; under the bar when the bar lies at the top
    const tb::Layout lay = layout_now();
    const int middle = of_bar.left + lay.first + item * (lay.button + px(kGap)) + lay.button / 2;
    const int x = std::clamp(middle - width / 2, static_cast<int>(screen.rcMonitor.left) + px(8), std::max(static_cast<int>(screen.rcMonitor.right) - px(8) - width, static_cast<int>(screen.rcMonitor.left) + px(8)));
    const int above = of_bar.top - height - px(8);
    const int y = above >= screen.rcMonitor.top ? above : of_bar.bottom + px(8);
    const HWND made = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, kPreviewClass, L"", WS_POPUP, x, y, width, height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (made == nullptr) {
        return;
    }
    round_window(made, true);
    g_preview.window = made;
    g_preview.bar = bar;
    g_preview.item = item;
    g_preview.targets = targets;
    for (std::size_t i = 0; i < targets.size(); ++i) {
        HTHUMBNAIL thumb = nullptr;
        SIZE source{};
        if (IsIconic(targets[i]) || FAILED(DwmRegisterThumbnail(made, targets[i], &thumb)) || FAILED(DwmQueryThumbnailSourceSize(thumb, &source)) || source.cx <= 0 || source.cy <= 0) {
            if (thumb != nullptr) {
                DwmUnregisterThumbnail(thumb);
            }
            g_preview.thumbs.push_back(nullptr);
            continue;
        }
        // the whole window, as large as fits under its title, never larger than it is
        const RECT cell = preview_cell(made, i);
        const int room_w = cell.right - cell.left - px(12), room_h = px(kPreviewPicture) - px(8);
        const double scale = std::min({static_cast<double>(room_w) / source.cx, static_cast<double>(room_h) / source.cy, 1.0});
        const int w = std::max(static_cast<int>(source.cx * scale), 1), hgt = std::max(static_cast<int>(source.cy * scale), 1);
        const int left = (cell.left + cell.right - w) / 2, top = cell.top + px(kPreviewTitle) + (px(kPreviewPicture) - px(4) - hgt) / 2;
        DWM_THUMBNAIL_PROPERTIES how = {};
        how.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
        how.rcDestination = RECT{left, top, left + w, top + hgt};
        how.fVisible = TRUE;
        how.fSourceClientAreaOnly = FALSE;
        DwmUpdateThumbnailProperties(thumb, &how);
        g_preview.thumbs.push_back(thumb);
    }
    ShowWindow(made, SW_SHOWNOACTIVATE);
    SetTimer(made, kPreviewWatch, 100, nullptr);
}

// ---- dragging a button along the bar ----

ULONGLONG g_pressed_at = 0; // when the left mouse button last went down on a bar
int g_drag = -1;         // the button the left mouse button went down on, of g.items
int g_drag_from = 0;     // where, in the bar's x
bool g_dragging = false; // it was moved far enough: the release is no click

/// Puts the button `from` where the button `to` stands. Pins change places among pins, and the order is written
/// to the pins file; the windows of one program, and those of programs that are not pinned, among themselves, for
/// as long as the bar runs. The value is where the moved button is now; nothing when it could not go there.
std::optional<int> move_button(int from, int to) {
    if (from < 0 || to < 0 || static_cast<std::size_t>(from) >= g.items.size() || static_cast<std::size_t>(to) >= g.items.size() || from == to) {
        return std::nullopt;
    }
    const tb::Item a = g.items[static_cast<std::size_t>(from)], b = g.items[static_cast<std::size_t>(to)];
    const HWND moved = a.window >= 0 ? g.windows[static_cast<std::size_t>(a.window)].window : nullptr;
    std::wstring pinned;
    if (a.pin != b.pin) {
        if (a.pin < 0 || b.pin < 0) {
            return std::nullopt; // the pins stand before the other windows
        }
        std::vector<std::wstring> paths = pin_paths();
        pinned = paths[static_cast<std::size_t>(a.pin)];
        const std::filesystem::path file = pins_file();
        if (!g.pins_readable || file.empty() || !tb::move_pin(paths, static_cast<std::size_t>(a.pin), static_cast<std::size_t>(b.pin))) {
            return std::nullopt;
        }
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        if (!write_file_atomic(file, tb::format_pins(paths))) {
            return std::nullopt;
        }
        show_pins(paths);
    } else if (a.pin < 0 && a.window >= 0 && b.window >= 0) {
        // all windows of the moved program go together, to just behind or just before the other's first window
        std::vector<int> block = a.others;
        block.push_back(a.window);
        const HWND anchor = g.windows[static_cast<std::size_t>(b.window)].window;
        std::vector<Entry> rest, taken;
        for (std::size_t i = 0; i < g.windows.size(); ++i) {
            (std::find(block.begin(), block.end(), static_cast<int>(i)) != block.end() ? taken : rest).push_back(g.windows[i]);
        }
        auto at = std::find_if(rest.begin(), rest.end(), [anchor](const Entry& e) { return e.window == anchor; });
        if (at == rest.end()) {
            return std::nullopt;
        }
        rest.insert(from < to ? at + 1 : at, taken.begin(), taken.end());
        g.windows = std::move(rest);
    } else {
        return std::nullopt;
    }
    refresh();
    for (std::size_t i = 0; i < g.items.size(); ++i) {
        const tb::Item& item = g.items[i];
        const bool same = moved != nullptr ? item.window >= 0 && g.windows[static_cast<std::size_t>(item.window)].window == moved
                                           : item.window < 0 && item.pin >= 0 && g.pins[static_cast<std::size_t>(item.pin)].path == pinned;
        if (same) {
            return static_cast<int>(i);
        }
    }
    return std::nullopt;
}

DWORD bar_ex() {
    return static_cast<DWORD>(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (g.replace ? WS_EX_TOPMOST : 0) | (g_gpu ? WS_EX_NOREDIRECTIONBITMAP : 0));
}

/// Our own glass for one bar: the screen behind it and a little around it, through the shader. Nothing where that
/// cannot be done: the bar is solid then. `only_new`: the glass stays as it is where the screen behind the bar is
/// what it was made from. True when the bar has another glass now.
bool make_bar_glass(Bar& bar, bool only_new) {
    RECT r{};
    const bool can = g_glass && IsWindowVisible(bar.window) && GetWindowRect(bar.window, &r);
    const int margin = px(24); // the glass bends what is close_by its outline, from a little outside it too
    const RECT area{r.left - margin, r.top - margin, r.right + margin, r.bottom + margin};
    const std::vector<std::uint8_t> screen = can ? copy_behind(bar.window, area) : std::vector<std::uint8_t>();
    const std::uint64_t mark = tb::mark_of(screen.data(), screen.size());
    if (only_new && (screen.empty() || (bar.glass && mark == bar.behind))) {
        return false;
    }
    bar.glass.reset();
    bar.glass_stale = false;
    bar.behind = mark;
    if (screen.empty()) {
        return true;
    }
    gpu::Glass look;
    look.tint = palette().bg;
    look.tint_part = static_cast<float>(current_look().tint) / 100.0F;
    look.corner = g_dock ? static_cast<float>(r.bottom - r.top) / 2.0F : 0.0F;
    look.bezel = static_cast<float>(px(12));
    look.bend = static_cast<float>(px(10));
    bar.glass = gpu::glass(screen.data(), area.right - area.left, area.bottom - area.top, margin, look);
    return true;
}

/// What lies behind the bars may be something else now: each bar whose piece of the screen changed gets its glass
/// anew and is drawn again, the others are left alone.
void check_glass() {
    for (Bar& bar : g_bars) {
        if (!IsWindowVisible(bar.window)) {
            bar.glass_stale = true; // when it shows again
        } else if (!bar.glass_stale && make_bar_glass(bar, true)) {
            InvalidateRect(bar.window, nullptr, FALSE);
        }
    }
}

void paint(Surface& s, const RECT& r, bool background);

/// WM_PAINT of a bar that is drawn with the graphics card.
void paint_gpu(Bar& bar) {
    if (!bar.canvas) {
        bar.canvas = gpu::Canvas::make(bar.window, true);
        if (!bar.canvas) {
            return;
        }
    }
    if (bar.glass_stale) {
        make_bar_glass(bar, false);
    }
    gpu::Canvas& canvas = *bar.canvas;
    if (!canvas.begin()) {
        return;
    }
    const RECT r{0, 0, canvas.size().cx, canvas.size().cy};
    canvas.clear_through();
    GpuSurface surface(canvas);
    if (bar.glass) {
        canvas.draw(bar.glass, r);
        paint(surface, r, false);
    } else if (g_dock) {
        canvas.round(r, static_cast<float>(r.bottom) / 2.0F, palette().bg); // a pill with soft ends
        paint(surface, r, false);
    } else {
        paint(surface, r, true);
    }
    if (!canvas.end()) {
        // the graphics card was taken away (a new driver, a remote session): everything made on it is void
        for (Bar& other : g_bars) {
            other.canvas.reset();
            other.glass.reset();
            other.glass_stale = true;
        }
        gpu::forget();
        redraw_all();
    }
}

/// The look from the settings, for every bar: glass or solid, a dock or a bar from edge to edge.
void apply_look() {
    g_wishes = read_wishes();
    const Look look = current_look();
    const Style style = current_style();
    const bool glass = glass_on(look, style), dock = dock_on(look, style), moved = dock != g_dock;
    g_dock = dock;
    g_glass = glass;
    for (const HWND bar : bar_windows()) {
        // drawn with the graphics card, a bar has glass of our own and soft edges: nothing is asked of Windows
        if (!g_gpu && !blur_behind(bar, glass, palette().bg, look.tint)) {
            g_glass = false; // this Windows cannot: the bars are painted solid
        }
        round_window(bar, false); // the dock cuts its own shape, a pill: Windows' corners would show inside it
        if (moved) {
            const Use use(bar);
            take_place();
        }
    }
    for (const HWND bar : bar_windows()) {
        pill_window(bar, dock && !g_gpu);
    }
    glass_stale();
    if (glass && !g_glass) {
        for (const HWND bar : bar_windows()) {
            blur_behind(bar, false, palette().bg, look.tint);
        }
    }
    redraw_all();
    SetTimer(g_bars.front().window, kRefresh, 120, nullptr); // a dock is as wide as its buttons, and hides where a bar does not
}

void close_other_bars() {
    const std::vector<HWND> all = bar_windows();
    for (std::size_t i = 1; i < all.size(); ++i) {
        DestroyWindow(all[i]);
    }
}

BOOL CALLBACK each_screen(HMONITOR screen, HDC, LPRECT, LPARAM out) {
    reinterpret_cast<std::vector<HMONITOR>*>(out)->push_back(screen);
    return TRUE;
}

/// A bar on every screen but the first bar's.
void open_other_bars() {
    std::vector<HMONITOR> screens;
    EnumDisplayMonitors(nullptr, nullptr, each_screen, reinterpret_cast<LPARAM>(&screens));
    for (const HMONITOR screen : screens) {
        if (g_bars.empty() || screen == g_bars.front().screen || g_bars.size() >= 16) {
            continue;
        }
        const HWND bar = window(kClass, t(Text::tb_title), 800, kHeight, proc, WS_POPUP | WS_CLIPCHILDREN, bar_ex());
        if (bar == nullptr) {
            continue;
        }
        hook_theme(bar);
        paints_itself(bar);
        g_bars.push_back({bar, screen, {}, {}, false, false, false, nullptr, nullptr, true});
        {
            const Use use(bar);
            if (g.replace) {
                APPBARDATA data = {sizeof(data)};
                data.hWnd = bar;
                data.uCallbackMessage = kAppBar;
                g.appbar = SHAppBarMessage(ABM_NEW, &data) != 0;
            }
            take_place();
        }
        ShowWindow(bar, SW_SHOWNOACTIVATE);
    }
    apply_look();
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    const Use use(h);
    if (msg == tb::start::apps_message()) {
        tb::start::apps_came();
        return 0;
    }
    if (msg == settings_message()) {
        if (!g_bars.empty() && h == g_bars.front().window) {
            apply_look(); // once for all bars
            tb::widgets::load(h, kWidgets);
        }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    switch (msg) {
    case kWidgets:
        if (tb::widgets::take()) {
            refresh(); // a dock is as wide as what is on it
        }
        return 0;
    case WM_SIZE:
    case WM_MOVE:
        if (msg == WM_SIZE) {
            pill_window(h, g_dock && !g_gpu);
        }
        if (Bar* bar = bar_of(h)) {
            bar->glass_stale = true; // another piece of the screen is behind it now
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_SETTINGCHANGE:
        glass_stale(); // the wallpaper, perhaps
        return DefWindowProcW(h, msg, wp, lp);
    case WM_PAINT:
        if (Bar* bar = g_gpu ? bar_of(h) : nullptr) {
            ValidateRect(h, nullptr);
            paint_gpu(*bar);
        } else if (g_glass) {
            paint_glass(h, palette().bg, [](HDC dc, const RECT& r) {
                GdiSurface surface(dc);
                paint(surface, r, true);
            });
        } else {
            paint_buffered(h, [](HDC dc, const RECT& r) {
                GdiSurface surface(dc);
                paint(surface, r, true);
            });
        }
        return 0;
    case WM_PRINTCLIENT: {
        RECT r{};
        GetClientRect(h, &r);
        GdiSurface surface(reinterpret_cast<HDC>(wp));
        paint(surface, r, true);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
        if (wp == kRefresh) {
            KillTimer(h, kRefresh);
            refresh(false);
        } else if (wp == kGlass) {
            KillTimer(h, kGlass);
            check_glass();
        } else if (wp == kTip) {
            show_tip();
        } else if (wp == kPeek) {
            peek_docks();
        } else if (wp == kInputLook) {
            if (read_input()) {
                redraw_all(); // another language, or an input method between its script and Latin letters
            }
        } else if (wp == kTick) {
            if (g.replace) {
                // Explorer shows its taskbar again now and then (a new screen, Explorer restarted)
                if (windows_taskbar_shown()) {
                    show_windows_taskbars(SW_HIDE);
                }
                hold_minimized(g_bars.front().window);
                end_unwanted();
                for (const HWND bar : bar_windows()) {
                    const Use of_bar(bar);
                    hold_strip();
                }
            }
            ++g.ticks;
            if (g.ticks % 60 == 15) {
                rest_memory(); // a quarter of a minute after the start, when everything is read and drawn, and every minute after
            }
            if (g.ticks % 30 == 0) {
                open_speakers();
            }
            // an icon whose program is gone without a word
            const std::size_t icons = g.tray.size();
            std::erase_if(g.tray, [](const tb::TrayIcon& icon) { return !IsWindow(reinterpret_cast<HWND>(static_cast<ULONG_PTR>(icon.window))); });
            bool changed = read_status() || g.tray.size() != icons;
            if (std::wstring clock = clock_now(); clock != g_clock) {
                g_clock = std::move(clock);
                changed = true;
            }
            if (g_gpu && g_glass && g.ticks % 5 == 0) {
                check_glass(); // what no event tells of: a video playing behind the dock, a wallpaper that changes
            }
            if (changed) {
                redraw_all(); // most seconds leave the bar as it is
            }
        }
        return 0;
    case WM_MOUSEMOVE: {
        const tb::Hit now = tb::hit(layout_now(), client(h).cx, px(kGap), GET_X_LPARAM(lp));
        if (g_drag >= 0 && (wp & MK_LBUTTON) != 0) {
            g_dragging = g_dragging || std::abs(GET_X_LPARAM(lp) - g_drag_from) > GetSystemMetrics(SM_CXDRAG) * 2;
            if (g_dragging && now.part == tb::Part::window && now.window != g_drag) {
                // the buttons are all as wide: the moved one is under the mouse again, and stays until the next one
                if (const auto at = move_button(g_drag, now.window)) {
                    g_drag = *at;
                }
            }
        }
        const tb::SideHit side = now.part == tb::Part::clock ? side_at(GET_X_LPARAM(lp)) : tb::SideHit{};
        if (now != g.hover || side != g.side) {
            g.hover = now;
            g.side = side;
            InvalidateRect(h, nullptr, FALSE);
            arm_tip();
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
        hide_tip();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        hide_tip();
        g_pressed_at = GetTickCount64();
        const tb::Hit at = tb::hit(layout_now(), client(h).cx, px(kGap), GET_X_LPARAM(lp));
        if (at.part == tb::Part::window) { // it may be the start of a drag along the bar
            g_drag = at.window;
            g_drag_from = GET_X_LPARAM(lp);
            g_dragging = false;
            SetCapture(h);
        }
        return 0;
    }
    case WM_RBUTTONDOWN:
        hide_tip();
        return 0;
    case WM_CAPTURECHANGED:
        g_drag = -1;
        g_dragging = false;
        return 0;
    case WM_LBUTTONUP: {
        const bool dragged = g_dragging;
        const ULONGLONG pressed = g_pressed_at;
        if (g_drag >= 0) {
            ReleaseCapture(); // forgets the drag
        }
        if (dragged) {
            return 0; // the button was moved: no click
        }
        const tb::Hit at = tb::hit(layout_now(), client(h).cx, px(kGap), GET_X_LPARAM(lp));
        if (at.part == tb::Part::start) {
            // the press on the button took the front from an open menu, which shut it: the release must not open it again
            if (tb::start::closed_at() + 200 < pressed) {
                tb::start::toggle(h);
            }
        } else if (at.part == tb::Part::window && static_cast<std::size_t>(at.window) < g.items.size()) {
            const tb::Item item = g.items[static_cast<std::size_t>(at.window)];
            if (item.window >= 0 && !item.others.empty()) {
                show_preview(h, at.window); // several windows: which one is chosen from their pictures
            } else if (item.window >= 0) {
                close_preview();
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
        if (const tb::Side side = side_at(GET_X_LPARAM(lp)).side; at.part == tb::Part::clock && (side == tb::Side::tray || side == tb::Side::input)) {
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
        if (!g_bars.empty() && h == g_bars.front().window) {
            // screens came or went: the other bars are made anew, each on a screen that is there now
            close_other_bars();
            g_bars.front().screen = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
            take_place();
            open_other_bars();
        } else {
            take_place();
        }
        return 0;
    case kKey: {
        // Windows gives the front only to who was typed or clicked at, and a hook sees the key without getting it: a
        // mouse move of no distance counts as ours
        INPUT nothing = {};
        nothing.type = INPUT_MOUSE;
        SendInput(1, &nothing, sizeof(nothing));
        if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::run) {
            open_run_box();
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::settings) {
            ShellExecuteW(nullptr, L"open", g.settings.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::files) {
            ShellExecuteW(nullptr, L"open", g.files.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::snip) {
            if (!g.snip.empty()) {
                ShellExecuteW(nullptr, L"open", g.snip.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else {
                ShellExecuteW(nullptr, L"open", L"ms-screenclip:", nullptr, nullptr, SW_SHOWNORMAL); // Windows' own snip of the screen
            }
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::clip) {
            ShellExecuteW(nullptr, L"open", g.clip.c_str(), L"--show", nullptr, SW_SHOWNORMAL);
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::start && !g_bars.empty()) {
            call_up_bar();
            tb::start::toggle(g_bars.front().window); // the Windows key: the menu of the main screen's bar
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::desktop) {
            show_desktop();
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::minimize_all) {
            lower_all(nullptr);
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::restore_all) {
            raise_all();
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::others_down) {
            lower_others();
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::notices) {
            ShellExecuteW(nullptr, L"open", g.notify.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::number || static_cast<tb::KeyAction>(wp) == tb::KeyAction::number_new) {
            close_preview();
            press_number(static_cast<std::size_t>(lp), static_cast<tb::KeyAction>(wp) == tb::KeyAction::number_new);
        }
        return 0;
    }
    case kBalloon:
        balloon_done(static_cast<std::uint32_t>(wp));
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
    case WM_CLOSE:
        // whichever screen's bar is asked to close: the bars are one taskbar, and the first one ends it
        DestroyWindow(g_bars.empty() ? h : g_bars.front().window);
        return 0;
    case WM_DESTROY:
        if (!g_bars.empty() && h != g_bars.front().window) {
            // one of the other screens' bars: it gives its place back, the rest stays
            if (g.appbar) {
                APPBARDATA bar = {sizeof(bar)};
                bar.hWnd = h;
                SHAppBarMessage(ABM_REMOVE, &bar);
                g.appbar = false;
            }
            std::erase_if(g_bars, [h](const Bar& bar) { return bar.window == h; });
            return 0;
        }
        RemovePropW(h, shellmarks::kTaskbarMark);
        close_other_bars();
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
    if (rest == L"--task") {
        return start_copy(L"--signin") ? 0 : 1;
    }
    if (rest == L"--signin") {
        // Explorer is still starting. A taskbar hidden before Explorer shows it would be shown after all, and the
        // note of how it was would be taken before Explorer has read its settings: so until it is there to see,
        // and at most a minute, after which the bar starts as from the `Run` list
        for (int i = 0; i < 3000 && !windows_taskbar_shown() && FindWindowW(kClass, nullptr) == nullptr; ++i) {
            Sleep(20);
        }
        rest = L"--replace";
    }
    if (!rest.empty() && rest != L"--replace") {
        info(nullptr, t(Text::tb_usage));
        return 2;
    }
    g.replace = rest == L"--replace";
    if (FindWindowW(kClass, nullptr) != nullptr) {
        return 0; // one bar
    }
    g_gpu = gpu::asked_for() && gpu::see_through_works(); // a bar is made as a see-through window, or not, from the start
    g.main = window(kClass, t(Text::tb_title), 800, kHeight, proc, WS_POPUP | WS_CLIPCHILDREN, bar_ex());
    if (g.main == nullptr) {
        return 1;
    }
    hook_theme(g.main); // the right-click menus are drawn in the style
    paints_itself(g.main);
    g_bars.push_back({g.main, MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), {}, {}, false, false, false, nullptr, nullptr, true});
    g_dock = dock_on(current_look(), current_style()); // before the bar takes its place: the dock's strip is higher
    g_wishes = read_wishes();
    g.clock_font = make_font(font_face(current_style()), 8);
    if (g.replace) {
        if (!hide_windows_taskbar()) {
            info(nullptr, t(Text::tb_no_note));
            return 1; // without a way back nothing was changed
        }
        start_watchdog();
        SetPropW(g.main, shellmarks::kTaskbarMark, reinterpret_cast<HANDLE>(1)); // wincpp-shell looks for it
        APPBARDATA bar = {sizeof(bar)};
        bar.hWnd = g.main;
        bar.uCallbackMessage = kAppBar;
        g.appbar = SHAppBarMessage(ABM_NEW, &bar) != 0;
        hold_minimized(g.main);
    }
    wil::unique_hhook keyboard;
    if (g.replace) {
        start_tray();
        g.settings = our_program(L"settings", L"wincpp-settings.exe");
        g.files = our_program(L"files", L"wincpp-files.exe");
        g.clip = our_program(L"clip", L"wincpp-clip.exe");
        g.snip = our_program(L"snip", L"wincpp-snip.exe");
        g.notify = our_program(L"notify", L"wincpp-notify.exe");
        keyboard.reset(SetWindowsHookExW(WH_KEYBOARD_LL, key_hook, GetModuleHandleW(nullptr), 0));
    }
    start_tips();
    load_pins();
    open_speakers();
    g.network = wil::CoCreateInstanceNoThrow<INetworkListManager>(CLSID_NetworkListManager);
    read_status();
    take_place();
    refresh();
    const wil::unique_hwineventhook windows(SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND, nullptr, on_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
    const wil::unique_hwineventhook objects(SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_NAMECHANGE, nullptr, on_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
    SetTimer(g.main, kTick, 1000, nullptr);
    read_input();
    SetTimer(g.main, kInputLook, 300, nullptr); // Windows tells only the window that types; three looks a second are near enough
    tb::start::warm(g.main);
    ShowWindow(g.main, SW_SHOWNOACTIVATE);
    open_other_bars();
    tb::widgets::load(g.main, kWidgets);
    if (!g.replace && GetEnvironmentVariableW(L"WINCPP_TASKBAR_START", nullptr, 0) != 0) {
        tb::start::toggle(g.main); // for a look at the Start menu without a click
    }
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    tb::widgets::end();
    // before COM goes: a pointer released after it crashes the process on its way out
    g.speakers.reset();
    g.network.reset();
    return static_cast<int>(m.wParam);
}
