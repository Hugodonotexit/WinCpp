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

#include <wincpp/barwidgets.h>
#include <wincpp/config.h>
#include <wincpp/utf16.h>
#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/ui/gpu.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/surface.h>
#include <wincpp/shellmarks.h>
#include <wincpp/ui/ui.h>

#include "barcore.h"
#include "startmenu.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace tb = wincpp::taskbar;

namespace {

constexpr wchar_t kClass[] = L"WinCppTaskbar";
constexpr UINT kAppBar = WM_APP + 1, kKey = WM_APP + 2; // kKey: the keyboard hook asks for wparam = a KeyAction
constexpr UINT_PTR kRefresh = 1, kTick = 2, kTip = 3, kGlass = 4; // kTip: the mouse rested long enough for a tooltip; kGlass: what is behind the bars may have changed
constexpr int kHeight = 44, kGap = 4, kStart = 44, kClock = 96, kMinButton = 44, kMaxButton = 220, kTrayIcon = 28, kStatus = 34, kBattery = 58;
constexpr wchar_t kTrayClass[] = L"Shell_TrayWnd";
constexpr int kDockGap = 8, kDockButton = 170; // the dock floats this far off the edge, and wants this much per button

struct Entry {
    HWND window = nullptr;
    std::wstring title;
    HICON icon = nullptr; // the window's own, or one of g_made_icons: not this entry's to destroy
    std::wstring program; // its exe, empty when Windows does not tell
    bool own_icon = true; // false: the window gave none, and `icon` stands in until it does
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
    int ticks = 0;
    tb::KeyState keys;
    std::filesystem::path launcher, settings; // our programs for Win+R and Win+I, empty when not installed
    bool stepped_aside = false;               // hidden while a full-screen window is in front
    std::vector<std::wstring> widgets;        // the texts of the mods' widgets, left of the tray
    std::vector<int> widget_widths;           // each with its gap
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
};
std::vector<Bar> g_bars;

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
    return px(kGap) * 3 + px(kStart) + static_cast<int>(g.items.size()) * (px(kDockButton) + px(kGap)) + side_now();
}

RECT bar_rect() {
    MONITORINFO monitor = {sizeof(monitor)};
    GetMonitorInfoW(screen_of_bar(), &monitor);
    // the preview sits on top of the work area's lower edge, above the Windows taskbar; the real bar takes the screen's edge
    const RECT& area = g.replace ? monitor.rcMonitor : monitor.rcWork;
    return RECT{area.left, area.bottom - strip_height(), area.right, area.bottom};
}

void take_place() {
    RECT r = bar_rect();
    if (g.replace) {
        APPBARDATA bar = {sizeof(bar)};
        bar.hWnd = g.main;
        bar.uEdge = ABE_BOTTOM;
        bar.rc = r;
        SHAppBarMessage(ABM_QUERYPOS, &bar);
        bar.rc.top = bar.rc.bottom - strip_height();
        SHAppBarMessage(ABM_SETPOS, &bar);
        r = bar.rc;
    }
    if (g_dock) {
        g_dock_wanted = dock_wanted();
        const tb::Box dock = tb::dock_place({r.left, r.top, r.right, r.bottom}, g_dock_wanted, px(kDockGap));
        r = RECT{dock.left, dock.top, dock.right, dock.bottom};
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

int widgets_width() {
    int all = 0;
    for (const int width : g.widget_widths) {
        all += width;
    }
    return all;
}

/// The widgets' texts as the search card, which runs the mods, last wrote them.
void load_widgets() {
    g.widgets.clear();
    g.widget_widths.clear();
    wil::unique_cotaskmem_string local;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        return;
    }
    wchar_t trial[MAX_PATH] = {}; // WINCPP_BAR_WIDGETS: another file, for trying the look without the card running
    const DWORD given = GetEnvironmentVariableW(L"WINCPP_BAR_WIDGETS", trial, MAX_PATH);
    const auto file = read_file(given > 0 && given < MAX_PATH ? std::filesystem::path(trial) : std::filesystem::path(local.get()) / L"WinCpp" / barwidgets::kFile);
    if (!file || !file.value()) {
        return;
    }
    const auto texts = barwidgets::parse(*file.value());
    if (!texts) {
        return; // a file of another version: no widgets, no guess
    }
    const wil::unique_hdc_window dc(GetDC(g.main));
    const auto font = wil::SelectObject(dc.get(), ui_font());
    for (const std::string& text : *texts) {
        g.widgets.push_back(to_wide(text));
        g.widget_widths.push_back(text_width(dc.get(), g.widgets.back()) + px(16));
    }
}

int side_now() {
    return widgets_width() + tb::side_width(static_cast<int>(tray_shown().size()), g.battery, px(kTrayIcon), px(kStatus), px(kBattery), px(kClock));
}

tb::Layout layout_now() {
    const SIZE c = client(g.main);
    if (is_fluent(current_style()) && !g_dock) { // Windows 11: icons without names, in the middle of the bar
        return tb::centred(tb::lay_out(c.cx, static_cast<int>(g.items.size()), px(kStart), side_now(), px(kGap), px(kMinButton), px(kMinButton)), c.cx, px(kGap));
    }
    return tb::lay_out(c.cx, static_cast<int>(g.items.size()), px(kStart), side_now(), px(kGap), px(kMinButton), px(kMaxButton));
}

/// Which part of the right side is at client x.
tb::SideHit side_at(int x) {
    const int left = client(g.main).cx - px(kGap) - side_now() + widgets_width();
    if (x < left) {
        return {}; // a widget: text only
    }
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

/// What the tooltip says about the part under the mouse; empty for none.
std::wstring tip_now() {
    if (g.hover.part == tb::Part::start) {
        return std::wstring(t(Text::tb_tip_search));
    }
    if (g.hover.part == tb::Part::window && static_cast<std::size_t>(g.hover.window) < g.items.size()) {
        const tb::Item item = g.items[static_cast<std::size_t>(g.hover.window)];
        return item.window >= 0 ? g.windows[static_cast<std::size_t>(item.window)].title : g.pins[static_cast<std::size_t>(item.pin)].name;
    }
    if (g.hover.part != tb::Part::clock) {
        return {};
    }
    switch (g.side.side) {
    case tb::Side::tray: {
        const auto shown = tray_shown();
        return static_cast<std::size_t>(g.side.tray) < shown.size() ? shown[static_cast<std::size_t>(g.side.tray)]->tip : std::wstring();
    }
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
        SetTimer(g.main, kTip, GetDoubleClickTime(), nullptr);
    }
}

void show_tip() {
    KillTimer(g.main, kTip);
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
    std::vector<tb::start::Pinned> pinned;
    for (const Pin& one : g.pins) {
        pinned.push_back({one.path, one.name});
    }
    tb::start::set_pins(std::move(pinned));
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
    for (Bar& bar : g_bars) {
        if (bar.canvas) {
            bar.canvas->forget_icons(); // an icon's handle can come to mean another picture
        }
    }
    std::vector<HWND> now;
    EnumWindows(collect, reinterpret_cast<LPARAM>(&now));
    std::erase_if(g.windows, [&now](const Entry& e) { return std::find(now.begin(), now.end(), e.window) == now.end(); });
    for (const HWND h : now) {
        auto at = std::find_if(g.windows.begin(), g.windows.end(), [h](const Entry& e) { return e.window == h; });
        if (at == g.windows.end()) {
            g.windows.push_back({h, {}, icon_of(h), program_of(h)});
            at = g.windows.end() - 1;
        } else if (!at->own_icon) {
            at->icon = icon_of(h); // some windows get their icon a moment after they open
        }
        at->own_icon = at->icon != nullptr;
        if (!at->own_icon) {
            at->icon = stand_in_icon(h, at->program);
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
        // a film or a game that covers a whole screen: that screen's bar is out of its way while it is in front
        wchar_t name[64] = {};
        RECT window{};
        const bool candidate = g.active != nullptr && GetClassNameW(g.active, name, static_cast<int>(std::size(name))) != 0 && std::wstring_view(name) != L"Progman" &&
                               std::wstring_view(name) != L"WorkerW" && GetWindowRect(g.active, &window);
        for (const HWND bar : bar_windows()) {
            const Use use(bar);
            bool aside = false;
            MONITORINFO monitor = {sizeof(monitor)};
            if (candidate && GetMonitorInfoW(screen_of_bar(), &monitor) && MonitorFromWindow(g.active, MONITOR_DEFAULTTONULL) == screen_of_bar()) {
                const RECT& s = monitor.rcMonitor;
                aside = tb::fills({window.left, window.top, window.right, window.bottom}, {s.left, s.top, s.right, s.bottom});
            }
            if (aside != g.stepped_aside) {
                g.stepped_aside = aside;
                ShowWindow(g.main, aside ? SW_HIDE : SW_SHOWNOACTIVATE);
            }
        }
    }
    if (g_dock && dock_wanted() != g_dock_wanted) {
        // a window came or went: the dock grows or shrinks around its buttons
        for (const HWND bar : bar_windows()) {
            const Use use(bar);
            take_place();
        }
    }
    redraw_all();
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
    if (fluent) { // four tiles of the accent colour
        const int tile = px(9), gap = px(2), x0 = (start.left + start.right) / 2 - tile - gap / 2, y0 = (top + bottom) / 2 - tile - gap / 2;
        for (int i = 0; i < 4; ++i) {
            const int x = x0 + (i % 2) * (tile + gap), y = y0 + (i / 2) * (tile + gap);
            s.round(RECT{x, y, x + tile, y + tile}, px(3), p.accent);
        }
    } else {
        s.glyph(L"\xE700", start, p.accent, 14);
    }

    for (int i = 0; i < lay.shown; ++i) {
        const tb::Item& item = g.items[static_cast<std::size_t>(i)];
        // a pin whose program does not run shows the program itself, dimmed; a window shows itself
        const Entry idle{nullptr, item.window < 0 ? g.pins[static_cast<std::size_t>(item.pin)].name : std::wstring(), item.window < 0 ? g.pins[static_cast<std::size_t>(item.pin)].icon.get() : nullptr, {}, true};
        const Entry& e = item.window < 0 ? idle : g.windows[static_cast<std::size_t>(item.window)];
        const int left = lay.first + i * (lay.button + px(kGap));
        const RECT button{left, top, left + lay.button, bottom};
        const bool hovered = g.hover == tb::Hit{tb::Part::window, i};
        if (fluent) {
            const bool active = item.window >= 0 && e.window == g.active;
            if (active || hovered) {
                s.round(button, px(8), hovered ? soft : softer, active ? std::optional<Colour>(soft) : std::nullopt);
            }
            const int big = px(24), middle = (left + left + lay.button) / 2;
            if (e.icon != nullptr) {
                s.icon(e.icon, middle - big / 2, (top + bottom - big) / 2 - px(1), big);
            }
            if (item.window >= 0) { // a running program has a mark under it: long and coloured for the one in use
                const int half = active ? px(8) : px(3);
                s.round(RECT{middle - half, bottom - px(3), middle + half, bottom}, px(3), active ? p.accent : p.dim);
            }
            continue;
        }
        if (item.window >= 0 && e.window == g.active) {
            s.round(button, px(6), p.active);
            s.fill(RECT{left + px(14), bottom - px(3), left + lay.button - px(14), bottom - 1}, p.accent);
        } else if (hovered) {
            s.round(button, px(6), p.hover);
        }
        const int icon = px(20);
        if (e.icon != nullptr) {
            s.icon(e.icon, left + px(10), (top + bottom - icon) / 2, icon);
        }
        if (lay.button > px(70)) {
            s.label(e.title, RECT{left + px(10) + icon + px(8), top, left + lay.button - px(8), bottom}, item.window < 0 ? p.dim : p.text, DT_END_ELLIPSIS);
        }
    }

    wchar_t time[32] = {}, date[32] = {};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, time, static_cast<int>(std::size(time)));
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, date, static_cast<int>(std::size(date)), nullptr);
    // the right side: tray icons, network, volume, battery, clock
    int x = r.right - px(kGap) - side_now();
    for (std::size_t i = 0; i < g.widgets.size(); ++i) {
        s.label(g.widgets[i], RECT{x + px(8), top, x + g.widget_widths[i] - px(8), bottom}, p.dim, 0);
        x += g.widget_widths[i];
    }
    const auto hovered_side = [&](tb::Side side, int tray = 0) { return g.hover.part == tb::Part::clock && g.side == tb::SideHit{side, tray}; };
    int number = 0;
    for (const tb::TrayIcon* icon : tray_shown()) {
        const RECT cell{x, top, x + px(kTrayIcon), bottom};
        if (hovered_side(tb::Side::tray, number)) {
            s.round(cell, px(6), p.hover);
        }
        const int size = px(16);
        s.icon(reinterpret_cast<HICON>(static_cast<ULONG_PTR>(icon->icon)), x + (px(kTrayIcon) - size) / 2, (top + bottom - size) / 2, size);
        x += px(kTrayIcon);
        ++number;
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
    // a second start of the launcher shows the running one's card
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
    const std::wstring items[] = {std::wstring(t(Text::tb_search)), std::wstring(t(g.replace ? Text::tb_exit_replace : Text::tb_exit))};
    const auto picked = pick(g.main, items, std::nullopt, where.x, where.y);
    if (picked == 0U) {
        open_search();
    } else if (picked == 1U && !g_bars.empty()) {
        DestroyWindow(g_bars.front().window); // the first bar takes the others with it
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
            redraw_all();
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
        if (g_gpu && g_glass) {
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
        restore_windows_taskbar();
    }
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

DWORD bar_ex() {
    return static_cast<DWORD>(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (g.replace ? WS_EX_TOPMOST : 0) | (g_gpu ? WS_EX_NOREDIRECTIONBITMAP : 0));
}

/// Our own glass for one bar: the screen behind it and a little around it, through the shader. Nothing where that
/// cannot be done: the bar is solid then.
void make_bar_glass(Bar& bar) {
    bar.glass.reset();
    bar.glass_stale = false;
    RECT r{};
    if (!g_glass || !IsWindowVisible(bar.window) || !GetWindowRect(bar.window, &r)) {
        return;
    }
    const int margin = px(24); // the glass bends what is near its outline, from a little outside it too
    const RECT area{r.left - margin, r.top - margin, r.right + margin, r.bottom + margin};
    const std::vector<std::uint8_t> screen = copy_behind(bar.window, area);
    if (screen.empty()) {
        return;
    }
    gpu::Glass look;
    look.tint = palette().bg;
    look.tint_part = static_cast<float>(current_look().tint) / 100.0F;
    look.corner = g_dock ? static_cast<float>(r.bottom - r.top) / 2.0F : 0.0F;
    look.bezel = static_cast<float>(px(12));
    look.bend = static_cast<float>(px(10));
    bar.glass = gpu::glass(screen.data(), area.right - area.left, area.bottom - area.top, margin, look);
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
        make_bar_glass(bar);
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
    static const UINT widgets_changed = RegisterWindowMessageW(barwidgets::kMessage);
    if (msg == widgets_changed) {
        load_widgets();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    if (msg == settings_message()) {
        if (!g_bars.empty() && h == g_bars.front().window) {
            apply_look(); // once for all bars
        }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    switch (msg) {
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
            refresh();
        } else if (wp == kGlass) {
            KillTimer(h, kGlass);
            glass_stale();
        } else if (wp == kTip) {
            show_tip();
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
            if (g_gpu && g_glass && g.ticks % 5 == 0) {
                glass_stale(); // what no event tells of: a video playing behind the dock, a wallpaper that changes
            } else {
                redraw_all(); // the clock
            }
        }
        return 0;
    case WM_MOUSEMOVE: {
        const tb::Hit now = tb::hit(layout_now(), client(h).cx, px(kGap), GET_X_LPARAM(lp));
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
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        hide_tip();
        return 0;
    case WM_LBUTTONUP: {
        const tb::Hit at = tb::hit(layout_now(), client(h).cx, px(kGap), GET_X_LPARAM(lp));
        if (at.part == tb::Part::start) {
            tb::start::toggle(h);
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
    case kKey:
        if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::run) {
            ShellExecuteW(nullptr, L"open", g.launcher.c_str(), L"--run", nullptr, SW_SHOWNORMAL);
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::settings) {
            ShellExecuteW(nullptr, L"open", g.settings.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (static_cast<tb::KeyAction>(wp) == tb::KeyAction::start && !g_bars.empty()) {
            tb::start::toggle(g_bars.front().window); // the Windows key: the menu of the main screen's bar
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
    if (!rest.empty() && rest != L"--replace") {
        info(nullptr, t(Text::tb_usage));
        return 2;
    }
    g.replace = rest == L"--replace";
    if (FindWindowW(kClass, nullptr) != nullptr) {
        return 0; // one bar
    }
    g_gpu = gpu::see_through_works(); // a bar is made as a see-through window, or not, from the start
    g.main = window(kClass, t(Text::tb_title), 800, kHeight, proc, WS_POPUP | WS_CLIPCHILDREN, bar_ex());
    if (g.main == nullptr) {
        return 1;
    }
    hook_theme(g.main); // the right-click menus are drawn in the style
    paints_itself(g.main);
    g_bars.push_back({g.main, MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), {}, {}, false, false, false, nullptr, nullptr, true});
    g_dock = dock_on(current_look(), current_style()); // before the bar takes its place: the dock's strip is higher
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
    }
    wil::unique_hhook keyboard;
    if (g.replace) {
        start_tray();
        g.launcher = our_program(L"launcher", L"wincpp-launcher.exe");
        g.settings = our_program(L"settings", L"wincpp-settings.exe");
        keyboard.reset(SetWindowsHookExW(WH_KEYBOARD_LL, key_hook, GetModuleHandleW(nullptr), 0));
    }
    start_tips();
    load_pins();
    load_widgets();
    open_speakers();
    g.network = wil::CoCreateInstanceNoThrow<INetworkListManager>(CLSID_NetworkListManager);
    read_status();
    take_place();
    refresh();
    const wil::unique_hwineventhook windows(SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND, nullptr, on_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
    const wil::unique_hwineventhook objects(SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_NAMECHANGE, nullptr, on_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
    SetTimer(g.main, kTick, 1000, nullptr);
    ShowWindow(g.main, SW_SHOWNOACTIVATE);
    open_other_bars();
    if (!g.replace && GetEnvironmentVariableW(L"WINCPP_TASKBAR_START", nullptr, 0) != 0) {
        tb::start::toggle(g.main); // for a look at the Start menu without a click
    }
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
