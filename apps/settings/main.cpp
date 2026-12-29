// wincpp-settings [page]: settings without Explorer or the Store's Settings app. `page` is a page's name or one of
// Windows' ms-settings: addresses. The areas are Windows 11's (System, Bluetooth and devices, Network, Personalization,
// Apps, Accounts, Time and language, Gaming, Accessibility, Privacy and security, Windows Update); an area lists the
// pages inside it (setmodel.h) and may have rows of its own under them.
//
// Here are the pages that need more than a row and its value: Display (a new mode is kept only after a question, else
// undone after 15 seconds), Network, Wi-Fi, Bluetooth, Windows Update, Security, Sound, Power, Storage, Personalization,
// Startup apps (switched as the task manager does), Time and language, Right-click menu, Installed apps and About. The
// many smaller settings of Windows come from pages.h, which adds its rows to these and makes the other pages alone.
//
// Changed is only what a click on a row names, in the user's own settings. What holds for the whole PC is done by a
// second process that Windows asks about: `--clock <job>` (setregion.h) and `--machine <job>` (settweaks.h). Deleted are
// only, after a question: the Recycle Bin's contents (Windows asks), files in the user's temporary folder older than a
// day, a saved Wi-Fi network, a Store app. Started are only a program's own installer (to remove, change or repair it),
// winget to install a program the user picked, after a question, and the tools the rows name.
#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/livewall.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>

#include <wil/com.h>

#include "account.h"
#include "audio.h"
#include "autostart.h"
#include "homeview.h"
#include "hotspot.h"
#include "btaudio.h"
#include "ctxmenu.h"
#include "display.h"
#include "extcore.h"
#include "extensions.h"
#include "net.h"
#include "netextras.h"
#include "machine.h"
#include "packages.h"
#include "pages.h"
#include "setnet.h"
#include "power.h"
#include "radios.h"
#include "region.h"
#include "rowsview.h"
#include "security.h"
#include "setapps.h"
#include "setmodel.h"
#include "sysinfo.h"
#include "update.h"
#include "updates.h"
#include "wifi.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace st = wincpp::settings;
namespace tmg = wincpp::taskmgr;

namespace {

constexpr UINT kNavFirst = 10, kHomeButton = 9, kAppSearch = 8, kBackButton = 7, kForwardButton = 6, kSearch = 5;
constexpr UINT kGoBack = 30000, kGoForward = 30001, kGoSearch = 30002; // from the keys
enum RowId : unsigned {
    kStyle = 1, kLanguage, kDarkApps, kDarkSystem, kTransparency,
    kOutDevice, kOutVolume, kOutMute, kInDevice, kInVolume, kInMute, kPlan, kScreenOff, kSleepAfter, kRecycle, kTemp,
    kMonitor, kResolution, kRate, kOrientation, kScale, kHdr, kWifiScan,
    kWifiSwitch, kBtSwitch, kAirplane, kBtScan,
    kProxyOn, kProxyAddress, kProxyScript, kHotspotOn, kHotspotName, kHotspotPassword, kNight,
    kVideo, kVideoFit, kVideoPause, kVideoSpeed,
    kTbDock, kTbGlass, kTbTint, kTbLeft, kTbAside, kTbSeconds, kTbTray,
    kUpdCheck, kUpdInstall, kUpdInstallPicked, kQuickScan, kFullScan, kDefinitions, kWindowsSecurity, kAboutCheck, kAboutGet,
    kMenuFirst = 200, kMenuLast = 299, kUpdOptionalFirst = 300, kUpdOptionalLast = 399, kStartupFirst = 400, kStartupLast = 499,
    kWifiFirst = 500, kWifiLast = 899, kBtPairedFirst = 900, kBtPairedLast = 949, kBtNearFirst = 950, kBtNearLast = 999,
    kVpnFirst = 100, kVpnLast = 149,
    kTlNow = 150, kTlAuto, kTlZoneAuto, kTlZone, kTlSummer, kTlSync, kTlByHand, kTlCountry, kTlFormat, kTlFirstDay, kTlShortDate, kTlLongDate, kTlShortTime, kTlLongTime, kTlDisplay, kTlAdd,
    kTlLanguageFirst = 170, kTlLanguageLast = 199,
    kAppFirst = 1000,
    kStoreFirst = 40000, kAddFirst = 50000, kAddLast = 50999, kGetWinget = 51000,
    kLinkFirst = 90000 // a page inside the area shown: its place in st::Page is added. From st::kMoreFirst on are the rows of pages.h
};
constexpr UINT kUpdateDone = WM_APP + 33, kSecurityDone = WM_APP + 34; // from their workers
constexpr UINT kHotspotDone = WM_APP + 35, kVpnDone = WM_APP + 36; // from their workers
constexpr UINT kRadioDone = WM_APP + 32; // from the radio worker: the state was read again
constexpr UINT kWifiEvent = WM_APP + 31; // see wifi_watch
constexpr UINT kTempDone = WM_APP + 30; // from the worker: wParam says whether it deleted
constexpr UINT kRegionDone = WM_APP + 39; // from its worker
constexpr UINT kIconsDone = WM_APP + 37, kAboutDone = WM_APP + 38; // from their workers
constexpr UINT kBinDone = WM_APP + 42; // from its worker: how much is in the Recycle Bin
constexpr UINT kStoreDone = WM_APP + 43, kFoundDone = WM_APP + 44, kAddDone = WM_APP + 45; // from their workers
constexpr UINT_PTR kSoundTimer = 1, kRevertTimer = 2, kClockTimer = 3, kAddTimer = 4;
constexpr UINT kRevertAfter = 15000; // ms: a mode that shows nothing must go away by itself
constexpr UINT kStyleFirst = 2001, kLanguageFirst = 2101; // menu commands

constexpr wchar_t kPersonalize[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

/// A switch of Windows kept as a number under HKCU.
struct Switch {
    RowId id;
    Text label;
    const wchar_t* key;
    const wchar_t* name;
    std::uint32_t on_when, fallback;
};
constexpr Switch kSwitches[] = {{kDarkApps, Text::set_dark_apps, kPersonalize, L"AppsUseLightTheme", 0, 1},
    {kDarkSystem, Text::set_dark_system, kPersonalize, L"SystemUsesLightTheme", 0, 1}, {kTransparency, Text::set_transparency, kPersonalize, L"EnableTransparency", 1, 1}};

struct Language {
    const char* code;
    const wchar_t* name; // in the language itself
};
// every language of common/lang, under the name it has in that language
constexpr Language kLanguages[] = {{"en", L"English"}, {"cs", L"\u010Ce\u0161tina"}, {"de", L"Deutsch"}, {"es", L"Espa\u00F1ol"}, {"fr", L"Fran\u00E7ais"},
    {"pt", L"Portugu\u00EAs"}, {"tr", L"T\u00FCrk\u00E7e"}, {"ru", L"\u0420\u0443\u0441\u0441\u043A\u0438\u0439"}, {"ja", L"\u65E5\u672C\u8A9E"},
    {"ko", L"\uD55C\uAD6D\uC5B4"}, {"zh", L"\u7B80\u4F53\u4E2D\u6587"}, {"zh-TW", L"\u7E41\u9AD4\u4E2D\u6587"}};
static_assert(std::size(kLanguages) == kLangCount, "a language of common/lang is missing from the Settings menu");

/// The pages in the order of st::Page, the areas first: a glyph of the icon font, a line about the page, and for an area
/// the colour of its picture in the list, as Windows 11 tells its areas apart; read on dark and on light.
struct PageInfo {
    st::Page page;
    Text title;
    const wchar_t* glyph;
    Text hint;
    Colour colour = {};
};
constexpr PageInfo kPageInfo[] = {{st::Page::system, Text::set_system, L"\xE770", Text::set_home_system, rgb(38, 160, 218)},
    {st::Page::devices, Text::set_devices, L"\xE772", Text::set_home_devices, rgb(110, 120, 225)},
    {st::Page::network, Text::set_network, L"\xE774", Text::set_home_network, rgb(46, 134, 222)},
    {st::Page::personalization, Text::set_personalization, L"\xE771", Text::set_home_personalization, rgb(224, 108, 60)},
    {st::Page::programs, Text::set_apps, L"\xE71D", Text::set_home_programs, rgb(70, 140, 200)},
    {st::Page::accounts, Text::set_accounts, L"\xE77B", Text::set_home_accounts, rgb(60, 170, 90)},
    {st::Page::time, Text::set_time, L"\xE775", Text::set_home_time, rgb(150, 110, 215)},
    {st::Page::gaming, Text::set_gaming, L"\xE7FC", Text::set_home_gaming, rgb(30, 170, 140)},
    {st::Page::access, Text::set_access, L"\xE776", Text::set_home_access, rgb(40, 120, 235)},
    {st::Page::privacy, Text::set_privacy, L"\xEA18", Text::set_home_privacy, rgb(120, 140, 165)},
    {st::Page::update, Text::set_update, L"\xE895", Text::set_home_update, rgb(20, 145, 230)},
    {st::Page::display, Text::set_display, L"\xE7F4", Text::set_home_display},
    {st::Page::sound, Text::set_sound, L"\xE767", Text::set_home_sound},
    {st::Page::notify, Text::nt_title, L"\xEA8F", Text::set_home_notify},
    {st::Page::power, Text::set_power, L"\xE7E8", Text::set_home_power},
    {st::Page::storage, Text::set_storage, L"\xEDA2", Text::set_home_storage},
    {st::Page::multitask, Text::set_multitask, L"\xE7C4", Text::set_home_multitask},
    {st::Page::recovery, Text::set_recovery, L"\xE777", Text::set_home_recovery},
    {st::Page::about, Text::set_about, L"\xE946", Text::set_home_about},
    {st::Page::bluetooth, Text::set_bluetooth, L"\xE702", Text::set_home_bluetooth},
    {st::Page::mouse, Text::set_mouse, L"\xE962", Text::set_home_mouse},
    {st::Page::keyboard, Text::set_keyboard, L"\xE765", Text::set_home_keyboard},
    {st::Page::printers, Text::set_printers, L"\xE749", Text::set_home_printers},
    {st::Page::wifi, Text::set_wifi, L"\xE701", Text::set_home_wifi},
    {st::Page::taskbar, Text::set_taskbar, L"\xE90E", Text::set_home_taskbar},
    {st::Page::menu, Text::set_menu, L"\xE8FD", Text::set_home_menu},
    {st::Page::apps, Text::set_installed, L"\xE74C", Text::set_home_apps},
    {st::Page::add, Text::set_add, L"\xE710", Text::set_home_add},
    {st::Page::defaults, Text::set_defaults, L"\xE7AC", Text::set_home_defaults},
    {st::Page::startup, Text::set_startup, L"\xE768", Text::set_home_startup},
    {st::Page::security, Text::set_security, L"\xE83D", Text::set_home_security},
    {st::Page::extensions, Text::set_ext, L"\xEA86", Text::set_home_ext}};
static_assert(std::size(kPageInfo) == st::kPageCount);
constexpr bool pages_in_order() {
    for (std::size_t i = 0; i < std::size(kPageInfo); ++i) {
        if (static_cast<std::size_t>(kPageInfo[i].page) != i) {
            return false;
        }
    }
    return true;
}
static_assert(pages_in_order(), "a page is looked up by its number");

enum class AboutOffer { none, open, install };

/// What the About page says about a newer WinCpp.
struct AboutUpdate {
    std::wstring note;    // what is happening, or how it ended
    std::wstring version; // of the newer one, when it is offered
    std::wstring folder;  // where its files were downloaded to
    AboutOffer offer = AboutOffer::none;
};

struct State {
    HWND main = nullptr, rows = nullptr;
    HWND nav[st::kAreaCount] = {};
    HWND home_button = nullptr, home = nullptr; // the way back to the grid, and the grid
    HWND back = nullptr, forward = nullptr;     // over both
    st::History history;
    HWND app_search = nullptr;                  // over the rows of the Apps page
    HWND search = nullptr;                      // finds a setting on any page
    bool finding = false;                       // the rows are what it found
    std::vector<st::Setting> found;             // in the order of those rows
    bool at_home = false;
    st::Page page = st::Page::personalization;
    std::vector<st::App> apps; // of the Apps page: a row's id is a place in here
    std::vector<st::StoreApp> store, store_result; // likewise; the second under `lock`
    std::atomic<bool> store_removal = false; // a worker is removing a package just now
    bool store_busy = false, store_again = false; // the list is asked for once more
    std::wstring store_removing;             // the package that is being removed
    std::wstring store_next;                 // the same, while it waits for the list to be read
    std::wstring store_note;                 // under `lock`: why it was not
    // Add an app
    std::vector<st::Package> add_rows;       // in the order of the page's rows
    std::optional<std::vector<st::Package>> add_found, add_result; // what the last search found; the second under `lock`
    std::wstring add_asked;                  // the text it was for
    std::wstring add_error, add_error_result; // why it found nothing; the second under `lock`
    bool add_searching = false, add_busy = false;
    st::Package adding;                      // what is being installed
    std::map<std::wstring, Text> add_notes;  // how that ended, by id
    st::Install add_end = st::Install::done; // under `lock`, and so is the next
    std::wstring add_code;
    std::vector<tmg::StartupItem> startup; // of the Startup page, in the order of its rows
    std::map<std::wstring, wil::unique_hicon> icons; // by where they lie; null: there is none
    std::vector<std::pair<std::wstring, wil::unique_hicon>> icons_result; // under `lock`
    bool icons_busy = false;
    std::jthread icon_worker;
    bool about_busy = false;
    bool about_looked = false;       // the About page looks for a newer WinCpp by itself once
    AboutUpdate about, about_result; // the second under `lock`
    HMENU styles = nullptr, languages = nullptr;
    wchar_t point = L'.';
    std::vector<st::Network> wifi; // of the Wi-Fi page, in the order of its rows
    std::size_t wifi_near = 0; // the first so many of them are in range, the rest are saved ones
    bool wifi_hidden = false;  // Windows does not tell what is in range
    std::wstring wifi_new;         // the profile just made for a new network: forgotten again if connecting fails
    // Windows Update: the list and the picks belong to the window's thread, the worker hands over through `lock`
    std::optional<std::vector<st::Update>> updates; // nothing: not looked yet
    std::vector<std::wstring> update_picks;         // the optional updates picked to install, by id
    std::wstring update_note;                       // how the last action ended
    Text update_doing = Text::set_upd_checking;     // while update_busy
    bool update_busy = false;
    std::function<void()> update_result;            // under `lock`: applies what the worker found, on the window's thread
    // Security
    std::optional<std::vector<st::Threat>> threats; // nothing: not read yet
    bool threats_busy = false, defender_busy = false;
    std::vector<st::Threat> threats_result;         // under `lock`
    std::wstring security_note;                     // under `lock`: how a scan or an update of the definitions ended
    // Time and language
    std::vector<st::UserLanguage> languages_list; // in the order of its rows
    std::vector<st::Row> time_page;               // its rows as last shown: the clock's row changes every second
    bool region_busy = false;
    std::wstring region_note;                     // under `lock`: what to say when the worker is done
    std::vector<st::MenuEntry> menu; // of the Right-click menu page, in the order of its rows
    std::optional<st::Radios> radios; // nothing until read for the first time
    std::vector<st::BtDevice> nearby; // found by the last search
    bool radio_busy = false, bt_searching = false;
    st::Radios radios_result;             // under `lock`: what the radio worker read
    std::vector<st::BtDevice> nearby_result; // under `lock`
    std::wstring radio_note;              // under `lock`: the outcome of a pairing or removal, to show
    std::size_t monitor = 0; // which display the Display page acts on
    bool reverted = false;   // the 15 seconds ran out while the question was open
    std::optional<st::TempUse> temp; // what cleaning would free; nothing while it is measured
    bool temp_busy = false;
    std::optional<std::uint64_t> bin; // bytes in the Recycle Bin; nothing until Windows has counted them
    bool bin_known = false, bin_busy = false;
    std::optional<std::uint64_t> bin_result; // under `lock`
    std::mutex lock;
    std::optional<st::Hotspot> hotspot; // nothing until read for the first time
    st::Hotspot hotspot_result;         // under `lock`: what the worker read
    bool hotspot_busy = false;
    std::vector<st::Vpn> vpn_list;      // of the Network page, in the order of its rows
    bool vpn_busy = false;
    st::Dialled vpn_result;             // under `lock`
    st::TempUse worker_result; // under `lock`
    std::jthread worker;       // measures or cleans the temporary folder
};
State g;

/// What a row has in the Windows 11 styles besides its name: a picture, a line of explanation, and whether its
/// value is one of a list.
struct Dress {
    unsigned id;
    wchar_t picture;
    std::optional<Text> hint{};
    bool combo = false;
};
constexpr Dress kDress[] = {
    {kStyle, L'\xE790', Text::set_d_style, true}, {kLanguage, L'\xF2B7', Text::set_d_language, true}, {kDarkApps, L'\xE708', Text::set_d_dark_apps}, {kDarkSystem, L'\xE770', Text::set_d_dark_system},
    {kTransparency, L'\xE81E', Text::set_d_transparency}, {kOutDevice, L'\xE7F5', Text::set_d_out, true}, {kOutVolume, L'\xE767'}, {kOutMute, L'\xE74F'},
    {kInDevice, L'\xE720', Text::set_d_in, true}, {kInVolume, L'\xE767'}, {kInMute, L'\xE74F'}, {kPlan, L'\xE945', Text::set_d_plan, true}, {kScreenOff, L'\xE7F4', {}, true},
    {kSleepAfter, L'\xE708', {}, true}, {kRecycle, L'\xE74D'}, {kTemp, L'\xE7C3'}, {kMonitor, L'\xE7F4', Text::set_d_monitor, true}, {kResolution, L'\xE740', Text::set_d_resolution, true},
    {kRate, L'\xE916', Text::set_d_rate, true}, {kOrientation, L'\xE7AD', {}, true}, {kScale, L'\xE8A3', Text::set_d_scale, true}, {kHdr, L'\xE706', Text::set_d_hdr}, {kNight, L'\xF08C', {}, true},
    {kWifiScan, L'\xE721'}, {kWifiSwitch, L'\xE701'}, {kBtSwitch, L'\xE702'}, {kAirplane, L'\xE709', Text::set_d_airplane}, {kBtScan, L'\xE721'}, {kProxyOn, L'\xE774'}, {kProxyAddress, L'\xE71B'},
    {kProxyScript, L'\xE943'}, {kHotspotOn, L'\xE88A'}, {kHotspotName, L'\xE8AC'}, {kHotspotPassword, L'\xE72E'}, {kVideo, L'\xE714'}, {kVideoFit, L'\xE9A6'}, {kVideoPause, L'\xE769'},
    {kVideoSpeed, L'\xEC4A', {}, true}, {kTbDock, L'\xE90E', Text::set_d_dock}, {kTbGlass, L'\xE81E'}, {kTbTint, L'\xE790', {}, true}, {kTbLeft, L'\xE8E4'}, {kTbAside, L'\xED1A'}, {kTbSeconds, L'\xE823'},
    {kTbTray, L'\xE712'}, {kUpdCheck, L'\xE895'}, {kUpdInstall, L'\xE896'}, {kUpdInstallPicked, L'\xE896'}, {kQuickScan, L'\xEA18', Text::set_d_quick}, {kFullScan, L'\xE9D9'}, {kDefinitions, L'\xE896'},
    {kWindowsSecurity, L'\xE83D'}, {kAboutCheck, L'\xE895'}, {kAboutGet, L'\xE896'},
    {kTlNow, L'\xE823'}, {kTlAuto, L'\xE895', Text::set_d_tl_auto}, {kTlZoneAuto, L'\xE81D', Text::set_d_tl_zone_auto}, {kTlZone, L'\xE774', {}, true}, {kTlSummer, L'\xE706'}, {kTlSync, L'\xE895'}, {kTlByHand, L'\xE70F'},
    {kTlCountry, L'\xE909', Text::set_d_tl_country, true}, {kTlFormat, L'\xE8C1', Text::set_d_tl_format, true}, {kTlFirstDay, L'\xE787', {}, true}, {kTlShortDate, L'\xE787', {}, true}, {kTlLongDate, L'\xE787', {}, true},
    {kTlShortTime, L'\xE823', {}, true}, {kTlLongTime, L'\xE823', {}, true}, {kTlDisplay, L'\xF2B7', Text::set_d_tl_display, true}, {kTlAdd, L'\xE710', Text::set_d_tl_add}};

std::vector<st::Row> dressed(std::vector<st::Row> rows) {
    for (st::Row& row : rows) {
        if (row.kind == st::RowKind::header) {
            continue;
        }
        if (row.fill) {
            row.picture = L'\xEDA2'; // a drive
        }
        for (const Dress& dress : kDress) {
            if (row.id == dress.id) {
                row.picture = dress.picture;
                row.combo = dress.combo && row.kind == st::RowKind::choice;
                if (dress.hint) {
                    row.hint = t(*dress.hint);
                }
            }
        }
        const auto within = [&row](unsigned first, unsigned last) { return row.id >= first && row.id <= last; };
        if (row.picture == 0) {
            row.picture = within(kWifiFirst, kWifiLast) ? L'\xE701' : within(kBtPairedFirst, kBtNearLast) ? L'\xE702' : within(kMenuFirst, kMenuLast) ? L'\xE8FD' : within(kVpnFirst, kVpnLast) ? L'\xE705' : within(kTlLanguageFirst, kTlLanguageLast) ? L'\xE765'
                : within(kUpdOptionalFirst, kUpdOptionalLast) ? L'\xE896' : L'\0';
        }
    }
    return st::as_cards(std::move(rows));
}

bool background(bool& busy, UINT message, std::function<void()> work);

/// The older styles have no pictures at the names and no drop-down boxes.
std::vector<st::Row> undressed(std::vector<st::Row> rows) {
    for (st::Row& row : rows) {
        row.picture = 0;
        row.combo = false;
    }
    return rows;
}

/// Measures the temporary folder, or cleans it, off the window's thread; kTempDone says when.
void start_temp(bool clean) {
    if (g.temp_busy) {
        return;
    }
    g.temp_busy = true;
    g.temp.reset();
    g.worker = std::jthread([main = g.main, clean](std::stop_token stop) { // the one before has finished: it is not busy
        const st::TempUse use = clean ? st::clean_temp(stop) : st::measure_temp(stop);
        if (stop.stop_requested()) {
            return; // the window is gone
        }
        {
            const std::lock_guard guard(g.lock);
            g.worker_result = use;
        }
        PostMessageW(main, kTempDone, clean ? 1 : 0, 0);
    });
}

/// Asks how much is in the Recycle Bin, off the window's thread: Windows counts every file in it.
void read_bin() {
    background(g.bin_busy, kBinDone, [] {
        const auto bytes = st::recycle_bin_bytes();
        const std::lock_guard guard(g.lock);
        g.bin_result = bytes;
    });
}

constexpr std::wstring_view kShellApp = L"shell:AppsFolder\\"; // before a Store app's id: its name in the shell

/// The picture Windows shows for something in its shell.
wil::unique_hicon shell_picture(const std::wstring& name, int size) {
    wil::com_ptr_nothrow<IShellItemImageFactory> factory;
    wil::unique_hbitmap colour;
    if (FAILED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(&factory))) || FAILED(factory->GetImage(SIZE{size, size}, SIIGBF_ICONONLY, &colour))) {
        return {};
    }
    const wil::unique_hbitmap mask(CreateBitmap(size, size, 1, 1, nullptr));
    ICONINFO info = {};
    info.fIcon = TRUE;
    info.hbmColor = colour.get();
    info.hbmMask = mask.get();
    return wil::unique_hicon(mask ? CreateIconIndirect(&info) : nullptr);
}

/// Reads the pictures that are not there yet off the window's thread, a few at a time: a disk that sleeps or a
/// program of hundreds of megabytes takes its time.
void want_icons(std::vector<std::wstring> places) {
    std::erase_if(places, [](const std::wstring& place) { return place.empty() || g.icons.contains(place); });
    if (g.icons_busy || places.empty()) {
        return;
    }
    g.icons_busy = true;
    g.icon_worker = std::jthread([main = g.main, size = px(20), places = std::move(places)](std::stop_token stop) {
        const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED); // a shortcut is asked through the shell
        std::size_t since = 0;
        for (const std::wstring& place : places) {
            if (stop.stop_requested()) {
                return;
            }
            wil::unique_hicon icon;
            if (place.starts_with(kShellApp)) {
                icon = shell_picture(place, size);
            } else if (const auto at = st::split_icon(place)) {
                wchar_t file[MAX_PATH] = {};
                const DWORD n = ExpandEnvironmentStringsW(at->file.c_str(), file, MAX_PATH);
                if (n != 0 && n <= MAX_PATH) {
                    if (SHDefExtractIconW(file, at->index, 0, &icon, nullptr, static_cast<UINT>(size)) != S_OK) {
                        icon.reset();
                    }
                    SHFILEINFOW info = {};
                    if (!icon && GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES && SHGetFileInfoW(file, 0, &info, sizeof(info), SHGFI_ICON | SHGFI_SMALLICON) != 0) {
                        icon.reset(info.hIcon);
                    }
                }
            }
            const std::lock_guard guard(g.lock);
            g.icons_result.emplace_back(place, std::move(icon));
            if (++since == 40) {
                since = 0;
                PostMessageW(main, kIconsDone, 0, 0);
            }
        }
        PostMessageW(main, kIconsDone, 1, 0);
    });
}

HICON icon_of(const std::wstring& place) {
    const auto found = g.icons.find(place);
    return found != g.icons.end() ? found->second.get() : nullptr;
}

std::wstring duration_text(std::uint32_t seconds) {
    const st::Duration d = st::duration_of(seconds);
    if (d.count == 0) {
        return std::wstring(t(Text::set_never));
    }
    return d.hours ? tf<Text::set_hours>(std::to_wstring(d.count)) : tf<Text::set_minutes>(std::to_wstring(d.count));
}

void endpoint_rows(std::vector<st::Row>& rows, bool microphone) {
    rows.push_back({st::RowKind::header, std::wstring(t(microphone ? Text::set_input : Text::set_output)), L"", false, true, 0});
    const auto device = st::endpoint(microphone);
    if (!device) {
        rows.push_back({st::RowKind::info, std::wstring(t(Text::set_audio_device)), std::wstring(t(Text::set_no_device)), false, false, 0});
        return;
    }
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_audio_device)), device->name, false, true, microphone ? kInDevice : kOutDevice});
    rows.push_back({st::RowKind::slider, std::wstring(t(Text::set_volume)), L"", false, true, microphone ? kInVolume : kOutVolume, device->volume});
    rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_mute)), L"", device->muted, true, microphone ? kInMute : kOutMute});
}

std::vector<st::Row> sound_rows() {
    std::vector<st::Row> rows;
    endpoint_rows(rows, false);
    endpoint_rows(rows, true);
    return rows;
}

std::vector<st::Row> power_rows() {
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_power_title)), L"", false, true, 0});
    const st::BatteryInfo battery = st::battery();
    rows.push_back({st::RowKind::info, std::wstring(t(Text::set_battery)),
        battery.state == st::Battery::none ? std::wstring(t(Text::set_no_battery))
            : battery.state == st::Battery::plugged_in ? tf<Text::set_plugged_in>(std::to_wstring(battery.percent)) : tf<Text::set_on_battery>(std::to_wstring(battery.percent)),
        false, true, 0});
    const st::Plans plans = st::power_plans();
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_plan)), plans.active ? plans.names[*plans.active] : L"?", false, !plans.names.empty(), kPlan});
    const auto screen = st::timeout(st::Timeout::screen), sleep = st::timeout(st::Timeout::sleep);
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_screen_off)), screen ? duration_text(*screen) : L"?", false, screen.has_value(), kScreenOff});
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_sleep_after)), sleep ? duration_text(*sleep) : L"?", false, sleep.has_value(), kSleepAfter});
    return rows;
}

std::vector<st::Row> storage_rows() {
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_storage)), L"", false, true, 0});
    for (const st::Drive& drive : st::drives()) {
        rows.push_back({st::RowKind::info, tf<Text::set_drive>(std::wstring(1, drive.letter)),
            tf<Text::set_drive_free>(st::format_size(drive.free_bytes, g.point), st::format_size(drive.total, g.point)), false, true, 0});
        if (drive.total != 0) {
            rows.back().fill = 1.0F - static_cast<float>(static_cast<double>(drive.free_bytes) / static_cast<double>(drive.total));
        }
    }
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_recycle_bin)), g.bin_known ? g.bin ? st::format_size(*g.bin, g.point) : L"?" : std::wstring(t(Text::set_measuring)), false,
        g.bin_known && g.bin.value_or(1) != 0, kRecycle, 0, std::wstring(t(Text::set_do_empty))});
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_temp)),
        g.temp ? tf<Text::set_temp_value>(std::to_wstring(g.temp->files), st::format_size(g.temp->bytes, g.point)) : std::wstring(t(Text::set_measuring)), false,
        g.temp && g.temp->files != 0, kTemp, 0, std::wstring(t(Text::set_do_delete))});
    return rows;
}

constexpr Text kOrientations[] = {Text::set_landscape, Text::set_portrait, Text::set_landscape_flipped, Text::set_portrait_flipped};

/// The display the page acts on; the first one when the picked one was unplugged.
std::optional<st::Display> picked_display() {
    const std::vector<st::Display> all = st::displays();
    if (all.empty()) {
        return std::nullopt;
    }
    if (g.monitor >= all.size()) {
        g.monitor = 0;
    }
    return all[g.monitor];
}

std::wstring display_label(const st::Display& display, std::size_t index) {
    return std::to_wstring(index + 1) + L" \xB7 " + (display.name.empty() ? std::wstring(t(Text::set_display)) : display.name);
}

std::wstring resolution_text(std::uint32_t width, std::uint32_t height) {
    return std::to_wstring(width) + L" \xD7 " + std::to_wstring(height);
}

std::vector<st::Row> display_rows() {
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_display)), L"", false, true, 0});
    const std::vector<st::Display> all = st::displays();
    const auto display = picked_display();
    if (!display) {
        rows.push_back({st::RowKind::info, std::wstring(t(Text::set_display)), L"?", false, false, 0});
        return rows;
    }
    rows.push_back({all.size() > 1 ? st::RowKind::choice : st::RowKind::info, std::wstring(t(Text::set_display)), display_label(*display, g.monitor), false, true, kMonitor});
    const auto mode = st::current_mode(display->device);
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_resolution)), mode ? resolution_text(mode->width, mode->height) : L"?", false, mode.has_value(), kResolution});
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_rate)), mode ? tf<Text::set_hz>(std::to_wstring(mode->hz)) : L"?", false, mode.has_value(), kRate});
    const auto turn = st::orientation(display->device);
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_orientation)), turn ? std::wstring(t(kOrientations[*turn % 4])) : L"?", false, turn.has_value(), kOrientation});
    if (const auto scales = st::scales(display->device)) {
        rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_scale)), std::to_wstring(scales->percents[scales->current]) + L"%", false, true, kScale});
    }
    if (const auto hdr = st::hdr(display->device)) {
        rows.push_back({st::RowKind::toggle, L"HDR", L"", *hdr, true, kHdr});
    }
    const std::uint32_t night = st::night_kelvin(); // for all displays
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_night)), night == 0 ? std::wstring(t(Text::set_wifi_off)) : std::to_wstring(night) + L" K", false, true, kNight});
    return rows;
}

/// After a mode was set for this run only: keeps it when the user says so within 15 seconds, else goes back.
void keep_or_revert(const std::function<bool()>& save) {
    g.reverted = false;
    SetTimer(g.main, kRevertTimer, kRevertAfter, nullptr);
    const bool keep = confirm(g.main, t(Text::set_keep_ask));
    KillTimer(g.main, kRevertTimer);
    if (g.reverted) {
        return; // the time ran out: already back
    }
    if (!keep || !save()) {
        st::revert();
    }
}

/// The 15 seconds are over while the question is still open.
void revert_now(HWND main) {
    KillTimer(main, kRevertTimer);
    st::revert();
    g.reverted = true;
    if (const HWND box = GetLastActivePopup(main); box != nullptr && box != main) {
        EndDialog(box, IDNO);
    }
}

void display_clicked(unsigned id, POINT at) {
    const std::vector<st::Display> all = st::displays();
    const auto display = picked_display();
    if (!display) {
        return;
    }
    const std::wstring device = display->device;
    if (id == kMonitor) {
        std::vector<std::wstring> names;
        for (std::size_t i = 0; i < all.size(); ++i) {
            names.push_back(display_label(all[i], i));
        }
        if (const auto picked = pick(g.main, names, g.monitor, at.x, at.y)) {
            g.monitor = *picked;
        }
    } else if (id == kResolution || id == kRate) {
        const auto now = st::current_mode(device);
        const std::vector<st::Mode> modes = st::modes(device);
        if (!now) {
            return;
        }
        std::vector<st::Mode> offered;
        std::vector<std::wstring> names;
        if (id == kResolution) {
            for (const auto& [width, height] : st::resolutions(modes)) {
                offered.push_back(st::with_resolution(modes, *now, width, height));
                names.push_back(resolution_text(width, height));
            }
        } else {
            for (const std::uint32_t hz : st::rates_at(modes, now->width, now->height)) {
                offered.push_back({now->width, now->height, hz});
                names.push_back(tf<Text::set_hz>(std::to_wstring(hz)));
            }
        }
        std::optional<std::size_t> current;
        for (std::size_t i = 0; i < offered.size(); ++i) {
            if (id == kResolution ? offered[i].width == now->width && offered[i].height == now->height : offered[i] == *now) {
                current = i;
            }
        }
        const auto picked = pick(g.main, names, current, at.x, at.y);
        if (picked && picked != current) {
            const st::Mode mode = offered[*picked];
            if (!st::apply_mode(device, mode, false)) {
                info(g.main, t(Text::set_display_refused));
            } else {
                keep_or_revert([&] { return st::apply_mode(device, mode, true); });
            }
        }
    } else if (id == kOrientation) {
        std::vector<std::wstring> names;
        for (const Text name : kOrientations) {
            names.emplace_back(t(name));
        }
        const auto now = st::orientation(device);
        const auto picked = pick(g.main, names, now ? std::optional<std::size_t>(*now) : std::nullopt, at.x, at.y);
        if (picked && now && *picked != *now) {
            const auto to = static_cast<unsigned>(*picked);
            if (!st::set_orientation(device, to, false)) {
                info(g.main, t(Text::set_display_refused));
            } else {
                keep_or_revert([&] { return st::set_orientation(device, to, true); });
            }
        }
    } else if (id == kScale) {
        if (const auto scales = st::scales(device)) {
            std::vector<std::wstring> names;
            for (const std::uint32_t percent : scales->percents) {
                names.push_back(std::to_wstring(percent) + L"%");
            }
            const auto picked = pick(g.main, names, scales->current, at.x, at.y);
            if (picked && *picked != scales->current && !st::set_scale(device, *picked)) {
                info(g.main, t(Text::set_display_refused));
            }
        }
    } else if (id == kHdr) {
        if (const auto hdr = st::hdr(device); hdr && !st::set_hdr(device, !*hdr)) {
            info(g.main, t(Text::set_display_refused));
        }
    }
}

std::wstring status_text(st::NetStatus status) {
    switch (status) {
    case st::NetStatus::not_connected: return std::wstring(t(Text::set_net_off));
    case st::NetStatus::internet: return std::wstring(t(Text::set_net_internet));
    case st::NetStatus::no_address: return std::wstring(t(Text::set_net_no_address));
    case st::NetStatus::no_internet: return std::wstring(t(Text::set_net_no_internet));
    case st::NetStatus::connected: break;
    }
    return std::wstring(t(Text::set_net_connected));
}

std::vector<st::Row> network_rows() {
    std::vector<st::Row> rows;
    const auto fact = [&rows](std::wstring label, std::wstring value) { rows.push_back({st::RowKind::info, std::move(label), std::move(value), false, true, 0}); };
    const std::vector<st::Adapter> all = st::adapters();
    if (all.empty()) {
        rows.push_back({st::RowKind::header, std::wstring(t(Text::set_network)), L"", false, true, 0});
        fact(std::wstring(t(Text::set_net_status)), std::wstring(t(Text::set_net_none)));
    }
    for (const st::Adapter& a : all) {
        rows.push_back({st::RowKind::header, a.name, L"", false, true, 0});
        std::wstring kind = a.wifi ? L"Wi-Fi" : L"Ethernet";
        if (const auto speed = a.up ? st::link_speed(a.bits_per_second, g.point) : std::nullopt) {
            kind += L" \xB7 " + (speed->second ? tf<Text::set_gbps>(speed->first) : tf<Text::set_mbps>(speed->first));
        }
        fact(std::wstring(t(Text::set_net_status)), status_text(st::status(a)) + L" \xB7 " + kind);
        fact(std::wstring(t(Text::set_net_description)), a.description);
        if (a.up) { // an unplugged card keeps a link-local address and placeholder DNS: noise
            std::vector<std::wstring> v4;
            for (const st::Ipv4& ip : a.ipv4) {
                v4.push_back(st::ipv4_text(ip));
            }
            fact(L"IPv4", st::joined(v4));
            if (!a.ipv6.empty()) {
                fact(L"IPv6", st::joined(a.ipv6));
            }
            fact(std::wstring(t(Text::set_net_gateway)), st::joined(a.gateways));
            fact(L"DNS", st::joined(a.dns));
        }
        fact(std::wstring(t(Text::set_net_assignment)), std::wstring(t(a.dhcp ? Text::set_net_dhcp : Text::set_net_manual)));
        fact(L"MAC", a.mac);
        fact(std::wstring(t(Text::set_net_traffic)), st::format_size(a.received, g.point) + L" / " + st::format_size(a.sent, g.point));
    }

    const std::wstring unset(t(Text::set_not_set));
    const st::Proxy proxy = st::proxy();
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_proxy)), L"", false, true, 0});
    rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_proxy_use)), L"", proxy.on, !proxy.address.empty(), kProxyOn});
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_proxy_address)), proxy.address.empty() ? unset : proxy.address, false, true, kProxyAddress});
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_proxy_script)), proxy.script.empty() ? unset : proxy.script, false, true, kProxyScript});

    rows.push_back({st::RowKind::header, L"VPN", L"", false, true, 0});
    g.vpn_list = st::vpns();
    if (g.vpn_list.size() > kVpnLast - kVpnFirst + 1) {
        g.vpn_list.resize(kVpnLast - kVpnFirst + 1);
    }
    if (g.vpn_list.empty()) {
        fact(std::wstring(t(Text::set_vpn_none)), L"");
    }
    for (std::size_t i = 0; i < g.vpn_list.size(); ++i) {
        const st::Vpn& vpn = g.vpn_list[i];
        rows.push_back({st::RowKind::action, vpn.name, std::wstring(t(g.vpn_busy ? Text::set_vpn_connecting : vpn.on ? Text::set_net_connected : Text::set_net_off)), false, !g.vpn_busy,
            kVpnFirst + static_cast<unsigned>(i)});
    }

    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_hotspot)), L"", false, true, 0});
    if (!g.hotspot) {
        fact(std::wstring(t(Text::set_hotspot_reading)), L"");
    } else if (!g.hotspot->on) {
        fact(std::wstring(t(Text::set_hotspot_none)), L"");
    } else {
        rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_hotspot_share)), L"", *g.hotspot->on, !g.hotspot_busy, kHotspotOn});
        rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_hotspot_name)), g.hotspot->name, false, !g.hotspot_busy, kHotspotName});
        rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_hotspot_password)), g.hotspot->password, false, !g.hotspot_busy, kHotspotPassword});
    }
    return rows;
}

void show(bool keep_place);

/// Runs `work` (may be empty) and then reads the radios again, off the window's thread: Windows' radio and
/// Bluetooth calls wait. One at a time; kRadioDone says when. False when the worker is still busy.
bool radio_job(std::function<void()> work) {
    if (g.radio_busy) {
        return false;
    }
    g.radio_busy = true;
    // detached: a Bluetooth search cannot be interrupted, and the exit must not wait ten seconds for it (see wWinMain)
    std::thread([main = g.main, work = std::move(work)] {
        st::radio_thread_init();
        if (work) {
            work();
        }
        st::Radios read = st::read_radios();
        {
            const std::lock_guard guard(g.lock);
            g.radios_result = std::move(read);
        }
        PostMessageW(main, kRadioDone, 0, 0);
    }).detach();
    return true;
}

/// Reads the hotspot again after `work` (may be empty), off the window's thread: its calls wait for Windows.
void hotspot_job(std::function<st::Hotspot()> work) {
    background(g.hotspot_busy, kHotspotDone, [work = std::move(work)] {
        st::radio_thread_init();
        st::Hotspot read = work ? work() : st::read_hotspot();
        const std::lock_guard guard(g.lock);
        g.hotspot_result = std::move(read);
    });
}

void hotspot_done() {
    g.hotspot_busy = false;
    {
        const std::lock_guard guard(g.lock);
        g.hotspot = g.hotspot_result;
    }
    if (g.page == st::Page::network) {
        show(true);
    }
    if (g.hotspot->failed) {
        info(g.main, g.hotspot->note.empty() ? std::wstring(t(Text::set_hotspot_none)) : g.hotspot->note);
    }
}

void vpn_done() {
    g.vpn_busy = false;
    st::Dialled result;
    {
        const std::lock_guard guard(g.lock);
        result = g.vpn_result;
    }
    if (g.page == st::Page::network) {
        show(true);
    }
    if (result.code != 0) {
        info(g.main, result.no_password ? std::wstring(t(Text::set_vpn_no_password)) : result.message.empty() ? tf<Text::set_vpn_failed>(std::to_wstring(result.code)) : result.message);
    }
}

/// A click on one of the Network page's proxy, VPN and hotspot rows.
void network_clicked(unsigned id) {
    const auto failed = [](Text what, unsigned long code) {
        if (code != ERROR_SUCCESS) {
            os_error(g.main, t(what), code);
        }
    };
    if (id == kProxyOn) {
        failed(Text::set_proxy, st::set_proxy_on(!st::proxy().on));
    } else if (id == kProxyAddress || id == kProxyScript) {
        const bool script = id == kProxyScript;
        const st::Proxy now = st::proxy();
        if (const auto typed = prompt(g.main, t(script ? Text::set_proxy_script_ask : Text::set_proxy_address_ask), script ? now.script : now.address)) {
            if (!(script ? st::valid_proxy_script(*typed) : st::valid_proxy(*typed))) {
                info(g.main, t(script ? Text::set_proxy_script_bad : Text::set_proxy_address_bad));
            } else {
                failed(Text::set_proxy, script ? st::set_proxy_script(*typed) : st::set_proxy_address(*typed));
            }
        }
    } else if (id >= kVpnFirst && id <= kVpnLast && id - kVpnFirst < g.vpn_list.size()) {
        const st::Vpn vpn = g.vpn_list[id - kVpnFirst];
        if (vpn.on) {
            st::vpn_hang_up(vpn.name);
        } else {
            background(g.vpn_busy, kVpnDone, [vpn] {
                st::Dialled result = st::vpn_dial(vpn);
                const std::lock_guard guard(g.lock);
                g.vpn_result = std::move(result);
            });
        }
    } else if (id == kHotspotOn && g.hotspot && g.hotspot->on) {
        hotspot_job([on = !*g.hotspot->on] { return st::switch_hotspot(on); });
    } else if ((id == kHotspotName || id == kHotspotPassword) && g.hotspot) {
        const bool name = id == kHotspotName;
        if (const auto typed = prompt(g.main, t(name ? Text::set_hotspot_name : Text::set_hotspot_password), name ? g.hotspot->name : g.hotspot->password)) {
            if (!(name ? st::valid_hotspot_name(*typed) : st::valid_hotspot_password(*typed))) {
                info(g.main, t(name ? Text::set_hotspot_name_bad : Text::set_hotspot_password_bad));
            } else {
                hotspot_job([name, text = *typed] {
                    return name ? st::configure_hotspot(text, std::nullopt) : st::configure_hotspot(std::nullopt, text);
                });
            }
        }
    }
    show(true);
}

/// Runs `work` off the window's thread and posts `message` when it is done. One at a time per `busy` flag.
bool background(bool& busy, UINT message, std::function<void()> work) {
    if (busy) {
        return false;
    }
    busy = true;
    // detached, as the radio worker: a search for updates or a scan cannot be interrupted (see wWinMain)
    std::thread([main = g.main, message, work = std::move(work)] {
        work();
        PostMessageW(main, message, 0, 0);
    }).detach();
    return true;
}

// ---- right-click menu ----

std::vector<st::Row> menu_rows() {
    std::vector<st::Row> rows;
    g.menu = st::menu_entries();
    if (g.menu.size() > kMenuLast - kMenuFirst + 1) {
        g.menu.resize(kMenuLast - kMenuFirst + 1);
    }
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_menu)), L"", false, true, 0});
    rows.push_back({st::RowKind::info, std::wstring(t(g.menu.empty() ? Text::set_menu_none : Text::set_menu_hint)), L"", false, true, 0});
    for (std::size_t i = 0; i < g.menu.size(); ++i) {
        const std::size_t from = g.menu[i].name.find_first_not_of(L' '); // some programs sort themselves first with spaces
        rows.push_back({st::RowKind::toggle, from == std::wstring::npos ? g.menu[i].name : g.menu[i].name.substr(from), L"", g.menu[i].on, true, kMenuFirst + static_cast<unsigned>(i)});
    }
    return rows;
}

void menu_clicked(std::size_t index) {
    if (index >= g.menu.size()) {
        return;
    }
    if (const unsigned long code = st::set_menu_entry(g.menu[index].clsid, !g.menu[index].on); code != ERROR_SUCCESS) {
        os_error(g.main, g.menu[index].name, code);
    }
}

// ---- Windows Update ----

std::wstring update_state() {
    return g.update_busy ? std::wstring(t(g.update_doing)) : !g.update_note.empty() ? g.update_note : std::wstring(t(Text::set_upd_not_checked));
}

std::vector<st::Row> update_rows() {
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_update)), L"", false, true, 0});
    rows.push_back({st::RowKind::info, update_state(), L"", false, true, 0});
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_upd_check)), L"", false, !g.update_busy, kUpdCheck, 0, std::wstring(t(Text::set_do_check))});
    if (!g.updates) {
        return rows;
    }
    const std::size_t count = st::available(*g.updates);
    if (count != 0) {
        rows.push_back({st::RowKind::header, tf<Text::set_upd_available>(std::to_wstring(count)), L"", false, true, 0});
        for (const st::Update& u : *g.updates) {
            if (!u.optional) {
                rows.push_back({st::RowKind::info, u.title, L"", false, true, 0});
            }
        }
        rows.push_back({st::RowKind::action, std::wstring(t(Text::set_upd_install)), L"", false, !g.update_busy, kUpdInstall, 0, std::wstring(t(Text::set_do_install))});
    }
    if (count != g.updates->size()) {
        rows.push_back({st::RowKind::header, tf<Text::set_upd_optional>(std::to_wstring(g.updates->size() - count)), L"", false, true, 0});
        unsigned id = kUpdOptionalFirst;
        for (const st::Update& u : *g.updates) {
            if (u.optional && id <= kUpdOptionalLast) {
                const bool picked = std::find(g.update_picks.begin(), g.update_picks.end(), u.id) != g.update_picks.end();
                rows.push_back({st::RowKind::toggle, u.title, L"", picked, !g.update_busy, id++});
            }
        }
        rows.push_back({st::RowKind::action, std::wstring(t(Text::set_upd_install_picked)), L"", false, !g.update_busy && !g.update_picks.empty(), kUpdInstallPicked, 0, std::wstring(t(Text::set_do_install))});
    }
    return rows;
}

std::wstring update_error(Text what, bool denied, const std::wstring& code) {
    return tf<Text::set_upd_failed>(std::wstring(t(what)), denied ? std::wstring(t(Text::set_upd_admin)) : code);
}

void check_for_updates() {
    g.update_doing = Text::set_upd_checking;
    background(g.update_busy, kUpdateDone, [] {
        st::UpdateCheck check = st::check_updates();
        const std::lock_guard guard(g.lock);
        g.update_result = [check = std::move(check)] {
            if (!check.ok) {
                g.update_note = update_error(Text::set_upd_check, check.denied, check.error);
                return;
            }
            const std::size_t count = st::available(check.found);
            g.update_note = check.found.empty() ? std::wstring(t(Text::set_upd_none)) : tf<Text::set_upd_found>(std::to_wstring(count), std::to_wstring(check.found.size() - count));
            st::keep_picks(g.update_picks, check.found); // a pick survives a new search
            g.updates = check.found;
        };
    });
}

void install_updates(bool picked) {
    if (!confirm(g.main, t(picked ? Text::set_upd_install_picked_ask : Text::set_upd_install_ask))) {
        return;
    }
    g.update_doing = Text::set_upd_installing;
    background(g.update_busy, kUpdateDone, [picked, picks = g.update_picks] {
        st::InstallRun run = st::install_updates(picked, picks);
        const std::lock_guard guard(g.lock);
        g.update_result = [run = std::move(run)] {
            switch (run.outcome) {
            case st::Installed::done: g.update_note = t(Text::set_upd_installed); break;
            case st::Installed::restart_needed: g.update_note = t(Text::set_upd_restart); break;
            case st::Installed::nothing_to_do: g.update_note = t(Text::set_upd_nothing); break;
            case st::Installed::failed: g.update_note = update_error(Text::set_upd_install, run.denied, run.error); break;
            }
            const auto installed = [&run](const std::wstring& id) { return std::find(run.ids.begin(), run.ids.end(), id) != run.ids.end(); };
            if (g.updates) {
                std::erase_if(*g.updates, [&](const st::Update& u) { return installed(u.id); });
            }
            std::erase_if(g.update_picks, installed);
        };
    });
}

void update_clicked(unsigned id) {
    if (g.update_busy) {
        return;
    }
    if (id == kUpdCheck) {
        check_for_updates();
    } else if (id == kUpdInstall || id == kUpdInstallPicked) {
        install_updates(id == kUpdInstallPicked);
    } else if (g.updates) {
        unsigned row = kUpdOptionalFirst;
        for (const st::Update& u : *g.updates) {
            if (u.optional && row++ == id) {
                st::toggle_pick(g.update_picks, u.id);
                break;
            }
        }
    }
}

// ---- Security ----

std::wstring health_text(st::Health health) {
    return std::wstring(t(health == st::Health::ok ? Text::set_sec_ok : health == st::Health::attention ? Text::set_sec_attention : Text::set_sec_unknown));
}

void read_threat_history() {
    background(g.threats_busy, kSecurityDone, [] {
        std::vector<st::Threat> found = st::read_threats();
        const std::lock_guard guard(g.lock);
        g.threats_result = std::move(found);
    });
}

std::vector<st::Row> security_rows() {
    std::vector<st::Row> rows;
    const auto fact = [&rows](std::wstring label, std::wstring value) { rows.push_back({st::RowKind::info, std::move(label), std::move(value), false, true, 0}); };
    const auto on = [](bool is) { return std::wstring(t(is ? Text::ui_on : Text::ui_off)); };
    const st::Protection p = st::protection();
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_sec_protection)), L"", false, true, 0});
    fact(std::wstring(t(Text::set_sec_antivirus)), health_text(p.antivirus));
    fact(std::wstring(t(Text::set_sec_firewall)), health_text(p.firewall));
    fact(std::wstring(t(Text::set_sec_realtime)), on(p.realtime));
    fact(std::wstring(t(Text::set_sec_definitions)), p.definitions.empty() ? std::wstring(t(Text::set_sec_unknown)) : p.definitions);
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_sec_actions)), L"", false, true, 0});
    const std::wstring working = g.defender_busy ? std::wstring(t(Text::set_sec_working)) : L"";
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_sec_quick)), working, false, !g.defender_busy, kQuickScan, 0, std::wstring(t(Text::set_do_scan))});
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_sec_full)), g.defender_busy ? working : std::wstring(t(Text::set_sec_hours)), false, !g.defender_busy, kFullScan, 0, std::wstring(t(Text::set_do_scan))});
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_sec_update)), working, false, !g.defender_busy, kDefinitions, 0, std::wstring(t(Text::set_do_update))});
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_sec_windows)), std::wstring(t(Text::set_sec_windows_hint)), false, true, kWindowsSecurity, 0, std::wstring(t(Text::set_do_open))});
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_sec_device)), L"", false, true, 0});
    fact(L"SmartScreen", on(p.smartscreen));
    fact(std::wstring(t(Text::set_sec_memory)), on(p.memory_integrity));
    fact(std::wstring(t(Text::set_sec_boot)), on(p.secure_boot));
    fact(L"TPM", p.tpm ? *p.tpm : std::wstring(t(Text::set_sec_none)));
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_sec_history)), L"", false, true, 0});
    if (!g.threats) {
        fact(std::wstring(t(Text::set_sec_reading)), L"");
    } else if (g.threats->empty()) {
        fact(std::wstring(t(Text::set_sec_no_threats)), L"");
    } else {
        for (const st::Threat& threat : *g.threats) {
            fact(threat.name, threat.date + L" \xB7 " + threat.action);
            // the end of a long path says the most
            fact(threat.path.size() > 70 ? L"\x2026" + threat.path.substr(threat.path.size() - 70) : threat.path, L"");
        }
    }
    return rows;
}

void security_clicked(unsigned id) {
    if (id == kWindowsSecurity) {
        st::open_windows_security();
        return;
    }
    const st::DefenderJob job = id == kQuickScan ? st::DefenderJob::quick_scan : id == kFullScan ? st::DefenderJob::full_scan : st::DefenderJob::update_definitions;
    background(g.defender_busy, kSecurityDone, [job] {
        const bool ok = st::run_defender(job);
        std::wstring note(t(!ok ? Text::set_sec_failed : job == st::DefenderJob::update_definitions ? Text::set_sec_updated : Text::set_sec_clean));
        std::vector<st::Threat> found = st::read_threats(); // a scan may have added to the history
        const std::lock_guard guard(g.lock);
        g.security_note = std::move(note);
        g.threats_result = std::move(found);
    });
}

/// A security worker has finished: the history, and how a scan ended. Two may run at once (the first reading and
/// a scan); each message finds what is there.
void security_done() {
    std::wstring note;
    {
        const std::lock_guard guard(g.lock);
        g.threats = g.threats_result;
        note = std::move(g.security_note);
        g.security_note.clear();
    }
    g.threats_busy = false;
    if (!note.empty()) {
        g.defender_busy = false;
    }
    if (g.page == st::Page::security) {
        show(true);
    }
    if (!note.empty()) {
        info(g.main, note);
    }
}

void update_done() {
    std::function<void()> apply;
    {
        const std::lock_guard guard(g.lock);
        apply = std::move(g.update_result);
        g.update_result = nullptr;
    }
    g.update_busy = false;
    if (apply) {
        apply();
    }
    if (g.page == st::Page::update) {
        show(true);
    }
}

void radio_note(std::wstring text) {
    const std::lock_guard guard(g.lock);
    g.radio_note = std::move(text);
}

std::vector<st::Row> bluetooth_rows() {
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, L"Bluetooth", L"", false, true, 0});
    if (!g.radios) {
        rows.push_back({st::RowKind::info, std::wstring(t(Text::set_net_status)), std::wstring(t(Text::set_measuring)), false, true, 0});
        return rows;
    }
    if (g.radios->bluetooth) {
        rows.push_back({st::RowKind::toggle, L"Bluetooth", L"", *g.radios->bluetooth, !g.radio_busy, kBtSwitch});
    } else {
        rows.push_back({st::RowKind::info, std::wstring(t(Text::set_net_status)), std::wstring(t(Text::set_bt_none)), false, false, 0});
    }
    if (g.radios->airplane) {
        rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_airplane)), L"", *g.radios->airplane, !g.radio_busy, kAirplane});
    }
    if (g.radios->bluetooth != true) {
        return rows;
    }
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_bt_paired)), L"", false, true, 0});
    const std::size_t paired = std::min<std::size_t>(g.radios->paired.size(), kBtPairedLast - kBtPairedFirst + 1);
    for (std::size_t i = 0; i < paired; ++i) {
        const st::BtDevice& d = g.radios->paired[i];
        rows.push_back({st::RowKind::choice, d.name, std::wstring(t(d.connected ? Text::set_net_connected : Text::set_bt_is_paired)), false, true, kBtPairedFirst + static_cast<unsigned>(i)});
    }
    if (paired == 0) {
        rows.push_back({st::RowKind::info, std::wstring(t(Text::set_bt_no_devices)), L"", false, false, 0});
    }
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_bt_nearby)), L"", false, true, 0});
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_bt_search)), g.bt_searching ? std::wstring(t(Text::set_bt_searching)) : L"", false, !g.radio_busy, kBtScan, 0, std::wstring(t(Text::set_do_search))});
    const std::size_t close_by = std::min<std::size_t>(g.nearby.size(), kBtNearLast - kBtNearFirst + 1);
    for (std::size_t i = 0; i < close_by; ++i) {
        rows.push_back({st::RowKind::action, g.nearby[i].name, L"", false, !g.radio_busy, kBtNearFirst + static_cast<unsigned>(i), 0, std::wstring(t(Text::set_bt_pair))});
    }
    return rows;
}

std::wstring pair_text(const st::PairResult& result) {
    switch (result.outcome) {
    case st::PairOutcome::paired: return std::wstring(t(Text::set_bt_done));
    case st::PairOutcome::already_paired: return std::wstring(t(Text::set_bt_already));
    case st::PairOutcome::refused: return std::wstring(t(Text::set_bt_refused));
    case st::PairOutcome::needs_typed_pin: return std::wstring(t(Text::set_bt_needs_pin));
    case st::PairOutcome::cancelled: return std::wstring(t(Text::set_bt_cancelled));
    case st::PairOutcome::failed: break;
    }
    return tf<Text::set_bt_failed>(result.error.empty() ? std::to_wstring(result.code) : result.error);
}

void bluetooth_clicked(unsigned id, POINT at) {
    if (!g.radios) {
        return;
    }
    if (g.radio_busy) {
        info(g.main, t(Text::set_bt_busy));
        return;
    }
    if (id == kBtSwitch && g.radios->bluetooth) {
        radio_job([on = !*g.radios->bluetooth] { st::set_radio(st::RadioKind::bluetooth, on); });
    } else if (id == kAirplane && g.radios->airplane) {
        radio_job([on = !*g.radios->airplane] { st::set_airplane(on); });
    } else if (id == kBtScan) {
        g.bt_searching = true;
        radio_job([] {
            std::vector<st::BtDevice> found = st::nearby_devices();
            const std::lock_guard guard(g.lock);
            g.nearby_result = std::move(found);
        });
    } else if (id >= kBtPairedFirst && id <= kBtPairedLast && id - kBtPairedFirst < g.radios->paired.size()) {
        const st::BtDevice device = g.radios->paired[id - kBtPairedFirst];
        const std::wstring names[] = {std::wstring(t(Text::set_bt_connect)), std::wstring(t(Text::set_bt_remove))};
        const auto picked = pick(g.main, names, std::nullopt, at.x, at.y);
        if (picked == 0) {
            radio_job([device] {
                const std::size_t asked = st::connect_bt_audio(device.id);
                radio_note(asked != 0 ? tf<Text::set_bt_connect_sent>(device.name) : tf<Text::set_bt_connect_none>(device.name));
            });
        } else if (picked == 1 && confirm(g.main, tf<Text::set_bt_remove_ask>(device.name))) {
            radio_job([device] {
                const st::UnpairResult result = st::unpair_device(device.id);
                radio_note(result.removed ? std::wstring(t(Text::set_bt_removed)) : tf<Text::set_bt_not_removed>(result.error.empty() ? device.name : result.error));
            });
        }
    } else if (id >= kBtNearFirst && id <= kBtNearLast && id - kBtNearFirst < g.nearby.size()) {
        const st::BtDevice device = g.nearby[id - kBtNearFirst];
        if (confirm(g.main, tf<Text::set_bt_pair_ask>(device.name))) {
            radio_job([device, main = g.main, ask = std::wstring(t(Text::set_bt_pin_ask)), show_pin = std::wstring(t(Text::set_bt_pin_show))] {
                radio_note(pair_text(st::pair_device(device.id, main, ask, show_pin)));
            });
        }
    }
}

/// The radio worker has finished: its reading, and what it found or did.
void radio_done() {
    std::wstring note;
    {
        const std::lock_guard guard(g.lock);
        g.radios = g.radios_result;
        if (g.bt_searching) {
            g.nearby = g.nearby_result;
        }
        note = std::move(g.radio_note);
        g.radio_note.clear();
    }
    g.radio_busy = false;
    g.bt_searching = false;
    if (g.radios && g.radios->bluetooth != true) {
        g.nearby.clear();
    }
    // a device that is paired now is no longer "nearby"
    std::erase_if(g.nearby, [](const st::BtDevice& found) {
        return g.radios && std::any_of(g.radios->paired.begin(), g.radios->paired.end(), [&found](const st::BtDevice& p) { return p.id == found.id; });
    });
    if (g.page == st::Page::bluetooth || g.page == st::Page::wifi) {
        show(true);
    }
    if (!note.empty()) {
        info(g.main, note);
    }
}

std::vector<st::Row> wifi_rows() {
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, L"Wi-Fi", L"", false, true, 0});
    g.wifi.clear();
    const auto radio = st::wifi_radio();
    if (!radio) {
        rows.push_back({st::RowKind::info, std::wstring(t(Text::set_net_status)), std::wstring(t(Text::set_wifi_none)), false, false, 0});
        return rows;
    }
    const bool on = radio->software_on && radio->hardware_on;
    if (radio->hardware_on) {
        rows.push_back({st::RowKind::toggle, L"Wi-Fi", L"", on, !g.radio_busy, kWifiSwitch});
    } else {
        rows.push_back({st::RowKind::info, std::wstring(t(Text::set_net_status)), std::wstring(t(Text::set_wifi_switch_off)), false, true, 0});
    }
    if (!on) {
        return rows;
    }
    st::WifiList list = st::wifi_networks();
    if (list.denied) { // the switch for it is on our own privacy page
        rows.push_back({st::RowKind::action, std::wstring(t(Text::set_wifi_denied)), L"", false, true, kLinkFirst + static_cast<unsigned>(st::Page::privacy), 0,
            std::wstring(t(Text::sq_wifi_allow))});
    }
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_wifi_scan)), L"", false, true, kWifiScan, 0, std::wstring(t(Text::set_do_search))});
    constexpr std::size_t kMost = kWifiLast - kWifiFirst + 1;
    g.wifi = std::move(list.networks);
    g.wifi.resize(std::min(g.wifi.size(), kMost));
    g.wifi_near = g.wifi.size();
    if (!list.denied) {
        rows.push_back({st::RowKind::header, tf<Text::set_wifi_count>(std::to_wstring(g.wifi_near)), L"", false, true, 0});
    }
    for (std::size_t i = 0; i < g.wifi_near; ++i) {
        const st::Network& n = g.wifi[i];
        const Text state = n.connected ? Text::set_net_connected : n.profile ? Text::set_wifi_saved : !n.security ? Text::set_wifi_company
            : st::needs_key(*n.security) ? Text::set_wifi_secured : Text::set_wifi_open;
        rows.push_back({st::RowKind::choice, n.name, std::wstring(t(state)) + L" \xB7 " + std::to_wstring(n.quality) + L"%", false, true, kWifiFirst + static_cast<unsigned>(i)});
    }
    for (st::Network& known : st::wifi_known()) {
        const auto near_end = g.wifi.begin() + static_cast<std::ptrdiff_t>(g.wifi_near);
        if (g.wifi.size() < kMost && std::none_of(g.wifi.begin(), near_end, [&known](const st::Network& n) { return n.profile == known.profile; })) {
            g.wifi.push_back(std::move(known));
        }
    }
    if (g.wifi.size() > g.wifi_near) {
        rows.push_back({st::RowKind::header, tf<Text::sq_wifi_known>(std::to_wstring(g.wifi.size() - g.wifi_near)), L"", false, true, 0});
    }
    g.wifi_hidden = list.denied;
    for (std::size_t i = g.wifi_near; i < g.wifi.size(); ++i) { // with the networks hidden, it may well be in range
        rows.push_back({st::RowKind::choice, g.wifi[i].name, std::wstring(t(list.denied ? Text::set_wifi_saved : Text::sq_wifi_away)), false, true, kWifiFirst + static_cast<unsigned>(i)});
    }
    return rows;
}

/// Joins a network Windows has no profile for: asks for the password when it needs one.
void wifi_join(const st::Network& network) {
    if (!network.security) {
        info(g.main, t(Text::set_wifi_company_hint));
        return;
    }
    std::wstring key;
    if (st::needs_key(*network.security)) {
        Field password[] = {{Field::Kind::secret, std::wstring(t(Text::set_wifi_password_field)), {}, {}, 0}};
        if (!form(g.main, tf<Text::set_wifi_password>(network.name), password)) {
            return;
        }
        key = std::move(password[0].value);
    }
    const st::WifiAddResult result = st::wifi_add_and_connect(network, std::move(key));
    switch (result.outcome) {
    case st::WifiAdd::started: g.wifi_new = network.name; break;
    case st::WifiAdd::bad_key: info(g.main, t(result.key == st::KeyCheck::bad_wep ? Text::set_wifi_bad_wep : Text::set_wifi_bad_password)); break;
    case st::WifiAdd::no_adapter: info(g.main, t(Text::set_wifi_none)); break;
    case st::WifiAdd::policy: info(g.main, t(Text::set_wifi_policy)); break;
    case st::WifiAdd::exists: info(g.main, tf<Text::set_wifi_exists>(network.name)); break;
    case st::WifiAdd::refused: info(g.main, tf<Text::set_wifi_refused>(result.detail)); break;
    case st::WifiAdd::not_started: info(g.main, t(Text::set_wifi_not_started)); break;
    }
}

void wifi_clicked(std::size_t index, POINT at) {
    if (index >= g.wifi.size()) {
        return;
    }
    const st::Network network = g.wifi[index]; // a copy: an event may rebuild the list while a menu is open
    enum Deed { connect, disconnect, forget };
    std::vector<Deed> deeds;
    std::vector<std::wstring> names;
    const auto offer = [&](Deed deed, Text name) {
        deeds.push_back(deed);
        names.emplace_back(t(name));
    };
    if (network.connected) {
        offer(disconnect, Text::set_wifi_disconnect);
    } else if (index < g.wifi_near || g.wifi_hidden) {
        offer(connect, Text::set_wifi_connect);
    }
    if (network.profile) {
        offer(forget, Text::set_wifi_forget);
    }
    const auto picked = pick(g.main, names, std::nullopt, at.x, at.y);
    if (!picked) {
        return;
    }
    switch (deeds[*picked]) {
    case connect:
        if (!network.profile) {
            wifi_join(network);
        } else if (!st::wifi_connect(*network.profile, network.adapter)) {
            info(g.main, t(Text::set_wifi_not_started));
        }
        break;
    case disconnect: st::wifi_disconnect(); break;
    case forget:
        if (confirm(g.main, tf<Text::set_wifi_forget_ask>(*network.profile))) {
            st::wifi_forget(*network.profile);
        }
        break;
    }
}

/// A watched Wi-Fi event: the list changed, or a connection attempt ended.
void wifi_event(unsigned what, unsigned long reason) {
    if (what == st::kWifiConnected) {
        const std::wstring made = std::move(g.wifi_new);
        g.wifi_new.clear();
        if (reason != 0) { // 0: connected
            if (!made.empty()) {
                st::wifi_forget(made); // a wrong password is not kept
            }
            info(g.main, tf<Text::set_wifi_failed>(st::wifi_reason(reason)));
        }
    }
    if (g.page == st::Page::wifi) {
        show(true);
    }
}

/// One of the offered times for the screen or for sleep, from a list at the pointer.
void pick_timeout(st::Timeout which, Text what, POINT at) {
    std::vector<std::wstring> names;
    for (const std::uint32_t seconds : st::kTimeouts) {
        names.push_back(duration_text(seconds));
    }
    const auto now = st::timeout(which);
    if (const auto picked = pick(g.main, names, now ? st::timeout_index(*now) : std::nullopt, at.x, at.y)) {
        if (const unsigned long code = st::set_timeout(which, st::kTimeouts[*picked]); code != ERROR_SUCCESS) {
            os_error(g.main, t(what), code);
        }
    }
}

void clean_temp_asked() {
    if (!g.temp || g.temp->files == 0 || g.temp_busy) {
        return;
    }
    if (confirm(g.main, tf<Text::set_temp_ask>(std::to_wstring(g.temp->files), st::format_size(g.temp->bytes, g.point)))) {
        start_temp(true);
    }
}

std::string language_code() {
    if (const auto config = load_config(config_path())) {
        if (const auto code = config.value().get("general", "language")) {
            return *code;
        }
    }
    return std::string(kLangCodes[static_cast<std::size_t>(current_lang())]);
}

livewall::Choice video_choice() {
    const auto config = load_config(config_path());
    return config ? livewall::read(config.value()) : livewall::Choice{};
}

void set_video_choice(const livewall::Choice& choice) {
    auto config = load_config(config_path());
    if (!config) {
        info(g.main, config.error().message); // a settings file of another version is not written over
        return;
    }
    livewall::write(config.value(), choice);
    if (const auto saved = save_config(config_path(), config.value()); !saved) {
        info(g.main, saved.error().message);
        return;
    }
    announce_settings(); // the desktop reads the file again
}

/// The file dialog of Windows, for videos. Nothing when the user gave up.
std::optional<std::wstring> ask_video() {
    wil::com_ptr_nothrow<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return std::nullopt;
    }
    const std::wstring name(t(Text::set_video_files));
    const COMDLG_FILTERSPEC kinds[] = {{name.c_str(), L"*.mp4;*.m4v;*.mov;*.mkv;*.webm;*.avi;*.wmv"}};
    (void)dialog->SetFileTypes(1, kinds);
    wil::com_ptr_nothrow<IShellItem> item;
    wil::unique_cotaskmem_string path;
    if (FAILED(dialog->Show(g.main)) || FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        return std::nullopt;
    }
    return std::wstring(path.get());
}

void video_clicked(unsigned id, POINT at) {
    livewall::Choice choice = video_choice();
    if (id == kVideo) {
        const std::vector<std::wstring> names = {std::wstring(t(Text::set_video_choose)), std::wstring(t(Text::set_wifi_off))};
        const auto picked = pick(g.main, names, choice.video.empty() ? std::optional<std::size_t>(1) : std::nullopt, at.x, at.y);
        if (!picked) {
            return;
        }
        if (*picked == 1) {
            choice.video.clear();
        } else if (const auto file = ask_video()) {
            choice.video = *file;
        } else {
            return;
        }
    } else if (id == kVideoFit) {
        choice.fit = !choice.fit;
    } else if (id == kVideoPause) {
        choice.pause = !choice.pause;
    } else {
        std::vector<std::wstring> names;
        std::optional<std::size_t> current;
        for (std::size_t i = 0; i < std::size(livewall::kSpeeds); ++i) {
            names.push_back(std::to_wstring(livewall::kSpeeds[i]) + L"%");
            if (livewall::kSpeeds[i] == choice.speed) {
                current = i;
            }
        }
        const auto picked = pick(g.main, names, current, at.x, at.y);
        if (!picked) {
            return;
        }
        choice.speed = livewall::kSpeeds[*picked];
    }
    set_video_choice(choice);
}

/// A style's name as it is shown; the settings file has its own (style_name).
std::wstring style_title(Style style) {
    switch (style) {
    case Style::win11_dark: return std::wstring(t(Text::set_style_dark));
    case Style::win11_light: return std::wstring(t(Text::set_style_light));
    case Style::win98: return L"Windows 98";
    case Style::win7: return L"Windows 7";
    default: break;
    }
    std::wstring name = to_wide(style_name(style));
    if (!name.empty()) {
        name.front() = static_cast<wchar_t>(towupper(name.front()));
    }
    return name;
}

std::vector<st::Row> personalization_rows() {
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, L"WinCpp", L"", false, true, 0});
    const std::wstring worn = st::extension_look();
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_style)), worn.empty() ? style_title(current_style()) : worn, false, true, kStyle});
    const std::string code = language_code();
    std::wstring language;
    for (const Language& l : kLanguages) {
        if (code == l.code) {
            language = l.name;
        }
    }
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_language)), language, false, true, kLanguage});
    // played by the WinCpp desktop (wincpp-desktop), behind its icons
    const livewall::Choice video = video_choice();
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_desktop)), L"", false, true, 0});
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_video)),
        video.video.empty() ? std::wstring(t(Text::set_wifi_off)) : std::filesystem::path(video.video).filename().native(), false, true, kVideo});
    rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_video_fit)), L"", video.fit, true, kVideoFit});
    rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_video_pause)), L"", video.pause, true, kVideoPause});
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_video_speed)), std::to_wstring(video.speed) + L"%", false, true, kVideoSpeed});
    rows.push_back({st::RowKind::header, L"Windows", L"", false, true, 0});
    for (const Switch& s : kSwitches) {
        rows.push_back({st::RowKind::toggle, std::wstring(t(s.label)), L"", st::toggle_on(st::user_number(s.key, s.name), s.on_when, s.fallback), true, s.id});
    }
    return rows;
}

/// The switches of [taskbar] in the settings file (apps/taskbar/main.cpp reads them): what the file holds when a
/// switch is on, and when it is off. A missing value is `fallback`.
struct BarSwitch {
    RowId id;
    Text label;
    const char *key, *on, *off;
    bool fallback;
};
constexpr BarSwitch kBarSwitches[] = {{kTbLeft, Text::set_tb_left, "align", "left", "centre", false}, {kTbAside, Text::set_tb_aside, "hide", "on", "off", true},
    {kTbSeconds, Text::set_tb_seconds, "seconds", "on", "off", false}, {kTbTray, Text::set_tb_tray, "tray", "menu", "bar", true}};

bool bar_switch(const BarSwitch& which) {
    const auto config = load_config(config_path());
    const auto value = config ? config.value().get("taskbar", which.key) : std::nullopt;
    return !value ? which.fallback : which.fallback ? *value != which.off : *value == which.on;
}

std::vector<st::Row> taskbar_rows() {
    const Look look = current_look();
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, L"WinCpp", L"", false, true, 0});
    rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_tb_dock)), L"", dock_on(look, current_style()), true, kTbDock});
    rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_tb_glass)), L"", glass_on(look, current_style()), true, kTbGlass});
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_tb_tint)), std::to_wstring(look.tint) + L"%", false, glass_on(look, current_style()), kTbTint});
    for (const BarSwitch& s : kBarSwitches) {
        rows.push_back({st::RowKind::toggle, std::wstring(t(s.label)), L"", bar_switch(s), true, s.id});
    }
    return rows;
}

void taskbar_clicked(unsigned id, POINT at) {
    Look look = current_look();
    if (id == kTbDock) {
        look.dock = dock_on(look, current_style()) ? Choice::off : Choice::on;
    } else if (id == kTbGlass) {
        look.glass = glass_on(look, current_style()) ? Choice::off : Choice::on;
    } else if (id == kTbTint) {
        std::vector<int> tints;
        std::vector<std::wstring> names;
        std::optional<std::size_t> current;
        for (int tint = kMinTint; tint <= kMaxTint; tint += tint < 90 ? 10 : 5) {
            if (tint == look.tint) {
                current = tints.size();
            }
            tints.push_back(tint);
            names.push_back(std::to_wstring(tint) + L"%");
        }
        const auto picked = pick(g.main, names, current, at.x, at.y);
        if (!picked) {
            return;
        }
        look.tint = tints[*picked];
    } else {
        auto config = load_config(config_path());
        if (!config) {
            info(g.main, config.error().message); // a settings file of another version is not written over
            return;
        }
        for (const BarSwitch& s : kBarSwitches) {
            if (s.id == id) {
                config.value().set("taskbar", s.key, bar_switch(s) ? s.off : s.on);
            }
        }
        if (const auto saved = save_config(config_path(), config.value()); !saved) {
            info(g.main, saved.error().message);
            return;
        }
    }
    set_look(look); // writes the look and tells every WinCpp window to read the file again
}

std::vector<st::Row> apps_rows() {
    g.apps = st::installed_apps(st::read_uninstall_keys());
    const std::wstring typed = text(g.app_search);
    std::vector<st::Row> rows;
    for (std::size_t i = 0; i < g.apps.size(); ++i) {
        // a row keeps the program's place in g.apps as its number, whatever the search leaves out
        if (typed.empty() || StrStrIW(g.apps[i].name.c_str(), typed.c_str()) != nullptr || StrStrIW(g.apps[i].publisher.c_str(), typed.c_str()) != nullptr) {
            const bool more = !g.apps[i].change.empty() || !g.apps[i].repair.empty(); // then a click offers all of it
            const bool any = more || !g.apps[i].uninstall.empty();
            rows.push_back({st::RowKind::action, g.apps[i].name, st::app_details(g.apps[i], g.point), false, any, kAppFirst + static_cast<unsigned>(i), 0,
                std::wstring(t(more ? Text::set_do_manage : Text::set_do_uninstall)), icon_of(g.apps[i].icon), L'\xE71D'});
        }
    }
    std::vector<std::wstring> places;
    for (std::size_t i = 0; i < g.store.size(); ++i) {
        const st::StoreApp& app = g.store[i];
        places.push_back(std::wstring(kShellApp) + app.id);
        if (typed.empty() || StrStrIW(app.name.c_str(), typed.c_str()) != nullptr || StrStrIW(app.publisher.c_str(), typed.c_str()) != nullptr) {
            const std::wstring details = app.version + (app.publisher.empty() ? L"" : L" \xB7 " + app.publisher) + L" \xB7 " + std::wstring(t(Text::set_store_app));
            rows.push_back({st::RowKind::action, app.name, app.package == g.store_removing ? std::wstring(t(Text::set_store_removing)) : details, false, g.store_removing.empty(),
                kStoreFirst + static_cast<unsigned>(i), 0, std::wstring(t(Text::set_do_uninstall)), icon_of(places.back()), L'\xE71D'});
        }
    }
    std::stable_sort(rows.begin(), rows.end(), [](const st::Row& a, const st::Row& b) { return StrCmpLogicalW(a.label.c_str(), b.label.c_str()) < 0; });
    for (const st::App& app : g.apps) {
        places.push_back(app.icon);
    }
    want_icons(std::move(places));
    rows.insert(rows.begin(), {st::RowKind::header, tf<Text::set_apps_count>(std::to_wstring(rows.size())), L"", false, true, 0});
    return rows;
}

/// Reads the Store apps after removing one, or none; kStoreDone says when. While that runs, one more job waits.
void store_job(std::wstring remove) {
    if (g.store_busy) { // when that is done
        if (remove.empty()) {
            g.store_again = true;
        } else if (g.store_removing.empty()) {
            g.store_removing = remove; // the row says so already
            g.store_next = std::move(remove);
        }
        return;
    }
    g.store_again = false;
    g.store_removing = remove;
    g.store_removal = !remove.empty();
    background(g.store_busy, kStoreDone, [remove = std::move(remove)] {
        std::wstring note;
        if (!remove.empty()) {
            if (const auto done = st::remove_store_app(remove); !done) {
                note = done.error().message;
            }
            g.store_removal = false;
            g.store_removal.notify_all();
        }
        std::vector<st::StoreApp> now = st::store_apps();
        const std::lock_guard guard(g.lock);
        g.store_result = std::move(now);
        g.store_note = std::move(note);
    });
}

void store_done() {
    std::wstring note;
    {
        const std::lock_guard guard(g.lock);
        g.store = g.store_result;
        note = std::move(g.store_note);
        g.store_note.clear();
    }
    g.store_busy = false;
    g.store_removing.clear();
    if (const std::wstring next = std::exchange(g.store_next, {}); !next.empty() || g.store_again) {
        store_job(next);
    }
    if (g.page == st::Page::apps && !g.finding) {
        show(true);
    }
    if (!note.empty()) {
        info(g.main, note);
    }
}

// ---- add an app ----

/// What the page offers before anything is typed: names people know, by winget's ids.
constexpr std::pair<const wchar_t*, const wchar_t*> kKnown[] = {{L"7-Zip", L"7zip.7zip"}, {L"Bitwarden", L"Bitwarden.Bitwarden"}, {L"Brave", L"Brave.Brave"}, {L"Discord", L"Discord.Discord"}, {L"GIMP", L"GIMP.GIMP.3"},
    {L"Git", L"Git.Git"}, {L"Google Chrome", L"Google.Chrome"}, {L"LibreOffice", L"TheDocumentFoundation.LibreOffice"}, {L"Mozilla Firefox", L"Mozilla.Firefox"}, {L"Notepad++", L"Notepad++.Notepad++"}, {L"OBS Studio", L"OBSProject.OBSStudio"},
    {L"PowerToys", L"Microsoft.PowerToys"}, {L"Spotify", L"Spotify.Spotify"}, {L"Steam", L"Valve.Steam"}, {L"Visual Studio Code", L"Microsoft.VisualStudioCode"}, {L"VLC media player", L"VideoLAN.VLC"}};

std::vector<st::Row> add_page_rows() {
    std::vector<st::Row> rows;
    const auto head = [&rows](std::wstring name) { rows.push_back({st::RowKind::header, std::move(name), L"", false, true, 0}); };
    g.add_rows.clear();
    if (st::winget().empty()) {
        head(std::wstring(t(Text::set_add)));
        rows.push_back({st::RowKind::action, std::wstring(t(Text::set_add_no_winget)), std::wstring(t(Text::set_add_no_winget_hint)), false, true, kGetWinget, 0, std::wstring(t(Text::set_do_open))});
        return rows;
    }
    const std::wstring typed = text(g.app_search);
    if (!st::search_arguments(typed)) {
        head(std::wstring(t(Text::set_add_known)));
        for (const auto& [name, id] : kKnown) {
            g.add_rows.push_back({name, id, L""});
        }
    } else if (typed != g.add_asked || g.add_searching) {
        head(std::wstring(t(Text::set_add_searching)));
        if (g.add_found) {
            g.add_rows = *g.add_found; // what was there stays until the new list comes
        }
    } else if (!g.add_error.empty()) {
        head(tf<Text::set_add_no_search>(g.add_error));
    } else if (!g.add_found || g.add_found->empty()) {
        head(std::wstring(t(Text::set_found)));
        rows.push_back({st::RowKind::info, tf<Text::set_add_none>(typed), L"", false, false, 0});
    } else {
        head(tf<Text::set_add_count>(std::to_wstring(g.add_found->size())));
        g.add_rows = *g.add_found;
    }
    if (g.add_rows.size() > kAddLast - kAddFirst + 1) {
        g.add_rows.resize(kAddLast - kAddFirst + 1);
    }
    for (std::size_t i = 0; i < g.add_rows.size(); ++i) {
        const st::Package& one = g.add_rows[i];
        std::wstring details = one.id + (one.version.empty() ? L"" : L" \xB7 " + one.version);
        if (g.add_busy && g.adding.id == one.id) {
            details = t(Text::set_add_installing);
        } else if (const auto note = g.add_notes.find(one.id); note != g.add_notes.end()) {
            details = std::wstring(t(note->second)) + L" \xB7 " + details;
        }
        rows.push_back({st::RowKind::action, one.name, std::move(details), false, !g.add_busy, kAddFirst + static_cast<unsigned>(i), 0, std::wstring(t(Text::set_do_install)), nullptr, L'\xE71D'});
    }
    return rows;
}

/// Searches for what is typed, when that is new. One search at a time: the next begins when it is done.
void search_winget() {
    const std::wstring typed = text(g.app_search);
    const auto arguments = st::search_arguments(typed);
    if (!arguments || typed == g.add_asked || g.add_searching || st::winget().empty()) {
        return;
    }
    g.add_asked = typed;
    g.add_error.clear();
    background(g.add_searching, kFoundDone, [arguments = *arguments] {
        auto found = st::search_packages(arguments);
        const std::lock_guard guard(g.lock);
        g.add_error_result = found ? std::wstring() : found.error().message;
        g.add_result = found ? std::optional(std::move(found.value())) : std::nullopt;
    });
}

void add_clicked(std::size_t index) {
    if (index >= g.add_rows.size() || g.add_busy) {
        return;
    }
    const st::Package one = g.add_rows[index];
    const auto arguments = st::install_arguments(one.id);
    if (!arguments || !confirm(g.main, tf<Text::set_add_ask>(one.name, one.id)) || g.add_busy) {
        return;
    }
    g.adding = one;
    g.add_notes.erase(one.id); // how it ended last time
    background(g.add_busy, kAddDone, [arguments = *arguments] {
        const auto run = st::install_package(arguments);
        wchar_t code[16] = {};
        swprintf_s(code, L"0x%08lX", run ? run.value() : 0UL);
        const std::lock_guard guard(g.lock);
        g.add_end = run ? st::install_result(run.value()) : st::Install::failed;
        g.add_code = run ? std::wstring(code) : run.error().message;
    });
}

void add_done() {
    st::Install end = st::Install::done;
    std::wstring code;
    {
        const std::lock_guard guard(g.lock);
        end = g.add_end;
        code = g.add_code;
    }
    g.add_busy = false;
    if (end == st::Install::done || end == st::Install::restart || end == st::Install::already) {
        g.add_notes.insert_or_assign(g.adding.id, end == st::Install::done ? Text::set_add_done : end == st::Install::restart ? Text::set_add_restart : Text::set_add_already);
    }
    if (g.page == st::Page::apps) {
        store_job({}); // some packages are Store apps
    }
    if ((g.page == st::Page::add || g.page == st::Page::apps) && !g.finding) {
        show(true);
    }
    if (end == st::Install::failed) {
        info(g.main, tf<Text::set_add_failed>(g.adding.name, code));
    }
}

// ---- startup apps ----

/// Where a startup entry's picture lies: its program, or the file of the Startup folder itself.
std::wstring startup_icon(const tmg::StartupItem& item) {
    if (item.source == tmg::Source::folder_user || item.source == tmg::Source::folder_machine) {
        return item.command;
    }
    const auto command = st::split_command(item.command);
    return command ? command->exe : std::wstring();
}

std::vector<st::Row> startup_rows() {
    g.startup = tmg::startup_items();
    // this user's entries first, then everybody's; by name
    std::sort(g.startup.begin(), g.startup.end(), [](const tmg::StartupItem& a, const tmg::StartupItem& b) {
        const bool all_a = tmg::needs_admin(a.source), all_b = tmg::needs_admin(b.source);
        return all_a != all_b ? all_b : StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
    });
    if (g.startup.size() > kStartupLast - kStartupFirst + 1) {
        g.startup.resize(kStartupLast - kStartupFirst + 1);
    }
    std::vector<st::Row> rows;
    std::vector<std::wstring> places;
    std::optional<bool> group;
    for (std::size_t i = 0; i < g.startup.size(); ++i) {
        const tmg::StartupItem& item = g.startup[i];
        if (const bool all = tmg::needs_admin(item.source); group != all) {
            group = all;
            rows.push_back({st::RowKind::header, std::wstring(t(all ? Text::set_startup_all : Text::set_startup_user)), L"", false, true, 0});
        }
        std::wstring name = item.name;
        if (name.size() > 4 && iequals(std::wstring_view(name).substr(name.size() - 4), L".lnk")) {
            name.resize(name.size() - 4);
        }
        places.push_back(startup_icon(item));
        rows.push_back({st::RowKind::toggle, std::move(name), L"", item.enabled, true, kStartupFirst + static_cast<unsigned>(i), 0, {}, icon_of(places.back()), L'\xE71D'});
    }
    if (rows.empty()) {
        rows.push_back({st::RowKind::info, std::wstring(t(Text::set_startup_none)), L"", false, true, 0});
    }
    want_icons(std::move(places));
    return rows;
}

void startup_clicked(std::size_t index) {
    if (index >= g.startup.size()) {
        return;
    }
    const tmg::StartupItem item = g.startup[index];
    const unsigned long code = tmg::set_startup_enabled(item, !item.enabled);
    if (code == ERROR_ACCESS_DENIED && tmg::needs_admin(item.source)) {
        if (confirm(g.main, tf<Text::set_startup_admin>(item.name)) && relaunch_elevated(L"startup")) {
            DestroyWindow(g.main);
        }
    } else if (code != ERROR_SUCCESS) {
        os_error(g.main, item.name, code);
    }
}

// ---- time and language ----

constexpr std::pair<unsigned, st::Pattern> kPatterns[] = {{kTlShortDate, st::Pattern::short_date}, {kTlLongDate, st::Pattern::long_date}, {kTlShortTime, st::Pattern::short_time}, {kTlLongTime, st::Pattern::long_time}};
constexpr Text kPatternNames[] = {Text::set_tl_short_date, Text::set_tl_long_date, Text::set_tl_short_time, Text::set_tl_long_time};

std::vector<st::Row> time_rows() {
    std::vector<st::Row> rows;
    const bool free = !g.region_busy; // one change at a time
    const auto head = [&rows](Text name) { rows.push_back({st::RowKind::header, std::wstring(t(name)), L"", false, true, 0}); };
    const auto choice = [&rows, free](Text name, std::wstring value, unsigned id) { rows.push_back({st::RowKind::choice, std::wstring(t(name)), std::move(value), false, free, id}); };
    head(Text::set_tl_clock);
    rows.push_back({st::RowKind::info, std::wstring(t(Text::set_tl_now)), st::clock_text(), false, true, kTlNow});
    const st::ZoneNow zone = st::zone_now();
    const auto zone_auto = st::zone_automatic();
    rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_tl_auto)), L"", st::clock_automatic(), free, kTlAuto});
    if (zone_auto) {
        rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_tl_zone_auto)), L"", *zone_auto, free, kTlZoneAuto});
    }
    choice(Text::set_tl_zone, zone.name, kTlZone);
    if (zone.has_summer) {
        rows.push_back({st::RowKind::toggle, std::wstring(t(Text::set_tl_summer)), L"", zone.summer, free, kTlSummer});
    }
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_tl_sync)), L"", false, free, kTlSync, 0, std::wstring(t(Text::set_do_sync))});
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_tl_by_hand)), L"", false, free, kTlByHand, 0, std::wstring(t(Text::set_do_open))});

    head(Text::set_tl_region);
    choice(Text::set_tl_country, st::country_name(st::country_now()), kTlCountry);
    choice(Text::set_tl_format, st::language_name(st::format_now()), kTlFormat);
    choice(Text::set_tl_first_day, st::day_name(st::first_day()), kTlFirstDay);
    for (std::size_t i = 0; i < std::size(kPatterns); ++i) {
        choice(kPatternNames[i], st::pattern_text(kPatterns[i].second, st::pattern_now(kPatterns[i].second)), kPatterns[i].first);
    }

    head(Text::set_tl_languages);
    const std::vector<st::Named> shown = st::display_languages();
    rows.push_back({shown.size() > 1 ? st::RowKind::choice : st::RowKind::info, std::wstring(t(Text::set_tl_display)), st::language_name(st::display_language()), false, free, kTlDisplay});
    g.languages_list = st::user_languages();
    if (g.languages_list.size() > kTlLanguageLast - kTlLanguageFirst + 1) {
        g.languages_list.resize(kTlLanguageLast - kTlLanguageFirst + 1);
    }
    for (std::size_t i = 0; i < g.languages_list.size(); ++i) {
        std::vector<std::wstring> boards;
        for (const st::Named& board : g.languages_list[i].keyboards) {
            boards.push_back(board.name);
        }
        rows.push_back({st::RowKind::action, g.languages_list[i].name, boards.empty() ? std::wstring(t(Text::set_tl_no_keyboard)) : st::joined(boards), false, free, kTlLanguageFirst + static_cast<unsigned>(i)});
    }
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_tl_add)), free ? std::wstring() : std::wstring(t(Text::set_tl_working)), false, free, kTlAdd, 0, std::wstring(t(Text::set_do_add))});
    return rows;
}

/// The clock's row alone, once a second.
void tick() {
    for (st::Row& row : g.time_page) {
        if (row.id == kTlNow) {
            row.value = st::clock_text();
        }
    }
    st::set_rows(g.rows, g.time_page, true);
}

/// A list too long for a menu. The id picked; nothing when it is the one there is.
std::optional<std::wstring> ask_named(Text title, const std::vector<st::Named>& items, const std::wstring& now) {
    std::vector<std::wstring> names;
    std::optional<std::size_t> current;
    for (std::size_t i = 0; i < items.size(); ++i) {
        names.push_back(items[i].name);
        if (items[i].id == now) {
            current = i;
        }
    }
    const auto picked = pick_from_list(g.main, t(title), names, current);
    return picked && picked != current ? std::optional<std::wstring>(items[*picked].id) : std::nullopt;
}

/// Runs a change of the languages or formats off the window's thread; `done` is said when Windows took it.
void region_job(std::wstring script, std::wstring done) {
    background(g.region_busy, kRegionDone, [script = std::move(script), done = std::move(done), failed = std::wstring(t(Text::set_tl_failed))] {
        const bool ok = st::run_script(script);
        const std::lock_guard guard(g.lock);
        g.region_note = ok ? done : failed;
    });
}

void clock_clicked(st::ClockJob job) {
    background(g.region_busy, kRegionDone, [job] {
        const unsigned long code = st::run_clock_job(job);
        const bool sync = job == st::ClockJob::sync;
        const std::lock_guard guard(g.lock);
        g.region_note = code == ERROR_CANCELLED ? L"" : code != 0 ? std::wstring(t(sync ? Text::set_tl_sync_failed : Text::set_tl_failed)) : sync ? std::wstring(t(Text::set_tl_sync_done)) : L"";
    });
}

void region_done() {
    std::wstring note;
    {
        const std::lock_guard guard(g.lock);
        note = std::move(g.region_note);
        g.region_note.clear();
    }
    g.region_busy = false;
    if (g.page == st::Page::time) {
        show(true);
    }
    if (!note.empty()) {
        info(g.main, note);
    }
}

/// What can be done with one of the user's languages.
void language_clicked(std::size_t index, POINT at) {
    if (index >= g.languages_list.size()) {
        return;
    }
    enum : UINT { kUp = 1, kDown, kAddBoard, kRemove, kBoardFirst = 100 };
    const std::size_t count = g.languages_list.size();
    const st::UserLanguage language = g.languages_list[index];
    std::size_t boards = 0;
    for (const st::UserLanguage& one : g.languages_list) {
        boards += one.keyboards.size();
    }
    std::vector<MenuLine> lines;
    if (index > 0) {
        lines.push_back({std::wstring(t(Text::set_tl_up)), kUp, false, {}});
    }
    if (index + 1 < count) {
        lines.push_back({std::wstring(t(Text::set_tl_down)), kDown, false, {}});
    }
    if (!lines.empty()) {
        lines.push_back({});
    }
    lines.push_back({std::wstring(t(Text::set_tl_add_keyboard)), kAddBoard, false, {}});
    for (std::size_t i = 0; boards > 1 && i < language.keyboards.size(); ++i) { // one keyboard has to stay to type with
        lines.push_back({tf<Text::set_tl_remove_keyboard>(language.keyboards[i].name), kBoardFirst + static_cast<UINT>(i), false, {}});
    }
    if (count > 1 && boards > language.keyboards.size()) {
        lines.push_back({});
        lines.push_back({std::wstring(t(Text::set_tl_remove)), kRemove, false, {}});
    }
    const UINT picked = choose(g.main, lines, at.x, at.y);
    if (picked == kUp || picked == kDown) {
        region_job(st::language_script(picked == kUp ? st::LanguageDeed::up : st::LanguageDeed::down, language.tag), L"");
    } else if (picked == kAddBoard) {
        if (const auto board = ask_named(Text::set_tl_add_keyboard, st::keyboards_for(language), L"")) {
            region_job(st::language_script(st::LanguageDeed::add_keyboard, language.tag, *board), L"");
        }
    } else if (picked == kRemove) {
        if (confirm(g.main, tf<Text::set_tl_remove_ask>(language.name))) {
            region_job(st::language_script(st::LanguageDeed::remove, language.tag), L"");
        }
    } else if (picked >= kBoardFirst && picked - kBoardFirst < language.keyboards.size()) {
        region_job(st::language_script(st::LanguageDeed::remove_keyboard, language.tag, language.keyboards[picked - kBoardFirst].id), L"");
    }
}

void time_clicked(unsigned id, POINT at) {
    if (g.region_busy) {
        return;
    }
    const auto failed = [](Text what, unsigned long code) {
        if (code != ERROR_SUCCESS) {
            os_error(g.main, t(what), code);
        }
    };
    if (id == kTlAuto) {
        clock_clicked(st::clock_automatic() ? st::ClockJob::auto_off : st::ClockJob::auto_on);
    } else if (id == kTlZoneAuto) {
        clock_clicked(st::zone_automatic().value_or(false) ? st::ClockJob::zone_off : st::ClockJob::zone_on);
    } else if (id == kTlSync) {
        clock_clicked(st::ClockJob::sync);
    } else if (id == kTlZone) {
        if (const auto zone = ask_named(Text::set_tl_zone, st::zones(), st::zone_now().id)) {
            failed(Text::set_tl_zone, st::set_zone(*zone, true));
        }
    } else if (id == kTlSummer) {
        const st::ZoneNow zone = st::zone_now();
        failed(Text::set_tl_summer, st::set_zone(zone.id, !zone.summer));
    } else if (id == kTlByHand) {
        ShellExecuteW(g.main, L"open", L"control.exe", L"timedate.cpl", nullptr, SW_SHOWNORMAL); // Windows' own, which asks for the rights by itself
    } else if (id == kTlCountry) {
        if (const auto country = ask_named(Text::set_tl_country, st::countries(), st::country_now())) {
            failed(Text::set_tl_country, st::set_country(*country));
        }
    } else if (id == kTlFormat) {
        if (const auto format = ask_named(Text::set_tl_format, st::formats(false), st::format_now())) {
            region_job(st::format_script(*format), L"");
        }
    } else if (id == kTlFirstDay) {
        std::vector<std::wstring> days;
        for (unsigned day = 0; day < 7; ++day) {
            days.push_back(st::day_name(day));
        }
        if (const auto picked = pick(g.main, days, st::first_day(), at.x, at.y)) {
            failed(Text::set_tl_first_day, st::set_first_day(static_cast<unsigned>(*picked)));
        }
    } else if (id == kTlDisplay) {
        const std::vector<st::Named> all = st::display_languages();
        std::vector<std::wstring> names;
        std::optional<std::size_t> current;
        for (const st::Named& one : all) {
            if (one.id == st::display_language()) {
                current = names.size();
            }
            names.push_back(one.name);
        }
        if (const auto picked = pick(g.main, names, current, at.x, at.y)) { // also the one in use: that takes back another pick before the sign-out
            region_job(st::display_script(all[*picked].id), std::wstring(t(Text::set_tl_display_done)));
        }
    } else if (id == kTlAdd) {
        std::vector<st::Named> all = st::formats(true);
        std::erase_if(all, [](const st::Named& one) { return std::any_of(g.languages_list.begin(), g.languages_list.end(), [&one](const st::UserLanguage& has) { return iequals(has.tag, one.id); }); });
        if (const auto tag = ask_named(Text::set_tl_add, all, L"")) {
            region_job(st::language_script(st::LanguageDeed::add, *tag), L"");
        }
    } else if (id >= kTlLanguageFirst && id <= kTlLanguageLast) {
        language_clicked(id - kTlLanguageFirst, at);
    } else {
        for (std::size_t i = 0; i < std::size(kPatterns); ++i) {
            if (kPatterns[i].first == id) {
                const std::vector<st::Named> all = st::patterns(kPatterns[i].second);
                std::vector<std::wstring> names;
                for (const st::Named& one : all) {
                    names.push_back(one.name);
                }
                if (const auto picked = pick(g.main, names, 0, at.x, at.y); picked && *picked != 0) { // the first is the one in use
                    failed(kPatternNames[i], st::set_pattern(kPatterns[i].second, all[*picked].id));
                }
            }
        }
    }
}

// ---- about ----

/// Hands a new state to the window; `more`: the worker is still at it.
void tell_about(AboutUpdate now, bool more = false) {
    {
        const std::lock_guard guard(g.lock);
        g.about_result = std::move(now);
    }
    if (more) {
        PostMessageW(g.main, kAboutDone, 1, 0); // the last one is posted by `background`
    }
}

/// Asks the release address for a newer WinCpp and downloads it into the user's own folder; installs nothing.
void look_for_wincpp() {
    g.about_looked = true;
    g.about = {std::wstring(t(Text::set_upd_checking))};
    background(g.about_busy, kAboutDone, [] {
        wil::unique_cotaskmem_string local;
        if (const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local); FAILED(hr)) {
            tell_about({update_error(Text::set_upd_check, false, std::format(L"0x{:08X}", static_cast<unsigned long>(hr)))});
            return;
        }
        const std::filesystem::path cache = std::filesystem::path(local.get()) / L"WinCpp" / L"update";
        std::wstring version; // set when there is a newer one
        const auto got = update::download(update::built_in(), install_root(), cache, [&version](const update::Outcome& found) {
            version = to_wide(found.version);
            tell_about({tf<Text::set_about_loading>(version)}, true);
        });
        if (version.empty()) {
            tell_about({got ? std::wstring(t(Text::set_upd_none)) : got.error().message});
        } else if (!got || got.value().changed.empty()) { // not downloaded, or this copy was never installed
            tell_about({got ? std::wstring() : got.error().message, version, {}, AboutOffer::open});
        } else {
            tell_about({L"", version, (cache / version).wstring(), AboutOffer::install});
        }
    });
}

/// Puts the downloaded files in place, in a process with administrator rights that checks them again.
void install_wincpp() {
    if (g.about_busy || g.about.offer != AboutOffer::install) {
        return;
    }
    const AboutUpdate ready = g.about;
    g.about = {tf<Text::set_about_installing>(ready.version)};
    background(g.about_busy, kAboutDone, [ready] {
        const unsigned long code = st::run_machine_job({st::Machine::update_wincpp, 0, ready.folder});
        AboutUpdate now = ready;
        if (code == ERROR_SUCCESS) {
            now = {tf<Text::set_about_installed>(ready.version)};
        } else {
            now.note = code == ERROR_CANCELLED ? std::wstring() : update_error(Text::set_upd_install, false, std::to_wstring(code));
        }
        tell_about(std::move(now));
    });
}

/// The page of the newest release, which the files of an update lie under.
void open_release() {
    std::wstring address = update::built_in().base_url;
    constexpr std::wstring_view kFiles = L"/download";
    if (address.ends_with(kFiles)) {
        address.resize(address.size() - kFiles.size());
    }
    if (address.starts_with(L"https://")) {
        ShellExecuteW(g.main, L"open", address.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

std::vector<st::Row> about_rows() {
    static constexpr std::pair<st::Fact, Text> kNames[] = {{st::Fact::device, Text::set_device}, {st::Fact::edition, Text::set_edition}, {st::Fact::version, Text::set_version},
        {st::Fact::build, Text::set_build}, {st::Fact::processor, Text::set_processor}, {st::Fact::memory, Text::set_memory}, {st::Fact::system_type, Text::set_system_type}};
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_about)), L"", false, true, 0});
    for (const auto& [fact, value] : st::about_facts(g.point)) {
        for (const auto& [known, name] : kNames) {
            if (known == fact) {
                rows.push_back({st::RowKind::info, std::wstring(t(name)), value, false, true, 0});
            }
        }
    }
    rows.push_back({st::RowKind::header, L"WinCpp", L"", false, true, 0});
    rows.push_back({st::RowKind::info, std::wstring(t(Text::set_version)), to_wide(update::own_version()), false, true, 0});
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_about_update)), g.about.offer == AboutOffer::none ? g.about.note : std::wstring(), false,
        !g.about_busy, kAboutCheck, 0, std::wstring(t(Text::set_do_check))});
    if (g.about.offer != AboutOffer::none) {
        const bool here = g.about.offer == AboutOffer::install;
        rows.push_back({st::RowKind::action, here ? tf<Text::set_about_ready>(g.about.version) : tf<Text::set_about_newer>(g.about.version), g.about.note, false, !g.about_busy, kAboutGet, 0,
            std::wstring(t(here ? Text::set_do_install : Text::set_do_open))});
    }
    return rows;
}

// ---- the search box ----

const PageInfo& info_of(st::Page page) {
    return kPageInfo[static_cast<std::size_t>(page)];
}

std::wstring_view page_title(st::Page page) {
    return t(info_of(page).title);
}

/// The page's name with its area's before it, as Windows 11 writes it: "System > Display".
std::wstring page_path(st::Page page) {
    const st::Page area = st::area_of(page);
    return (area != page ? std::wstring(page_title(area)) + L"  \x203A  " : std::wstring()) + std::wstring(page_title(page));
}

/// Everything the search box finds: the pages, and the settings on them by the names their rows have.
std::vector<st::Setting> all_settings() {
    using enum st::Page;
    static constexpr std::pair<Text, st::Page> kNamed[] = {{Text::set_resolution, display}, {Text::set_rate, display}, {Text::set_orientation, display}, {Text::set_scale, display},
        {Text::set_night, display}, {Text::set_audio_device, sound}, {Text::set_volume, sound}, {Text::set_mute, sound}, {Text::set_proxy_use, network}, {Text::set_proxy_address, network}, {Text::set_proxy_script, network},
        {Text::set_hotspot_share, network}, {Text::set_hotspot_name, network}, {Text::set_hotspot_password, network}, {Text::set_wifi_scan, wifi}, {Text::set_airplane, bluetooth},
        {Text::set_bt_search, bluetooth}, {Text::set_plan, power}, {Text::set_screen_off, power}, {Text::set_sleep_after, power}, {Text::set_recycle_bin, storage}, {Text::set_temp, storage},
        {Text::set_style, personalization}, {Text::set_language, personalization}, {Text::set_video, personalization}, {Text::set_video_fit, personalization},
        {Text::set_video_pause, personalization}, {Text::set_video_speed, personalization}, {Text::set_dark_apps, personalization}, {Text::set_dark_system, personalization},
        {Text::set_transparency, personalization}, {Text::set_tb_dock, taskbar}, {Text::set_tb_glass, taskbar}, {Text::set_tb_tint, taskbar}, {Text::set_tb_left, taskbar},
        {Text::set_tb_aside, taskbar}, {Text::set_tb_seconds, taskbar}, {Text::set_tb_tray, taskbar}, {Text::set_upd_check, st::Page::update}, {Text::set_sec_quick, security},
        {Text::set_sec_full, security}, {Text::set_sec_update, security}, {Text::set_sec_windows, security}, {Text::set_sec_firewall, security}, {Text::set_sec_realtime, security},
        {Text::set_sec_memory, security}, {Text::set_sec_boot, security}, {Text::set_sec_history, security}, {Text::set_edition, about}, {Text::set_build, about},
        {Text::set_processor, about}, {Text::set_memory, about}, {Text::set_about_update, about}, {Text::set_tl_clock, st::Page::time}, {Text::set_tl_auto, st::Page::time}, {Text::set_tl_zone_auto, st::Page::time},
        {Text::set_tl_zone, st::Page::time}, {Text::set_tl_summer, st::Page::time}, {Text::set_tl_sync, st::Page::time}, {Text::set_tl_by_hand, st::Page::time}, {Text::set_tl_country, st::Page::time},
        {Text::set_tl_format, st::Page::time}, {Text::set_tl_first_day, st::Page::time}, {Text::set_tl_short_date, st::Page::time}, {Text::set_tl_long_date, st::Page::time},
        {Text::set_tl_short_time, st::Page::time}, {Text::set_tl_long_time, st::Page::time}, {Text::set_tl_languages, st::Page::time}, {Text::set_tl_display, st::Page::time}, {Text::set_tl_add, st::Page::time}, {Text::set_app_repair, apps}, {Text::set_store_app, apps}};
    std::vector<st::Setting> all;
    for (const PageInfo& page : kPageInfo) {
        all.push_back({std::wstring(t(page.title)), std::wstring(t(page.hint)), page.page});
    }
    for (const auto& [name, page] : kNamed) {
        all.push_back({std::wstring(t(name)), std::wstring(page_title(page)), page});
    }
    for (const auto& [name, page] : {std::pair{L"HDR", display}, std::pair{L"VPN", network}, std::pair{L"SmartScreen", security}, std::pair{L"TPM", security}}) { // the same in every language
        all.push_back({name, std::wstring(page_title(page)), page});
    }
    for (st::Setting& more : st::more_settings()) {
        if (std::none_of(all.begin(), all.end(), [&more](const st::Setting& one) { return one.page == more.page && one.name == more.name; })) {
            more.place = page_title(more.page);
            all.push_back(std::move(more));
        }
    }
    return all;
}

std::vector<st::Row> found_rows() {
    const std::wstring typed = text(g.search);
    const std::vector<st::Setting> all = all_settings();
    g.found.clear();
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_found)), L"", false, true, 0});
    for (const std::size_t i : st::find_settings(all, typed)) {
        g.found.push_back(all[i]);
        rows.push_back({st::RowKind::choice, all[i].name, all[i].name == page_title(all[i].page) ? all[i].place : page_path(all[i].page), false, true, static_cast<unsigned>(g.found.size())});
        rows.back().picture = info_of(all[i].page).glyph[0];
    }
    if (g.found.empty()) {
        rows.push_back({st::RowKind::info, tf<Text::set_found_none>(typed), L"", false, false, 0});
    }
    return rows;
}

/// The pages Installed apps and Add an app have a search box under their title: the title is the window's own there, and the rows start below.
bool apps_head() {
    return (g.page == st::Page::apps || g.page == st::Page::add) && !g.at_home && !g.finding;
}

/// The pages of an area, each a row that opens it.
std::vector<st::Row> area_rows(st::Page area) {
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, std::wstring(page_title(area)), L"", false, true, 0});
    if (area == st::Page::system) {
        std::wstring name, edition;
        for (const auto& [fact, value] : st::about_facts(g.point)) {
            if (fact == st::Fact::device) {
                name = value;
            } else if (fact == st::Fact::edition) {
                edition = value;
            }
        }
        rows.push_back({st::RowKind::info, std::move(name), std::move(edition), false, true, 0});
        rows.back().picture = L'\xE977'; // a PC
    }
    for (const st::Page page : st::pages_in(area)) {
        rows.push_back({st::RowKind::choice, std::wstring(page_title(page)), L"", false, true, kLinkFirst + static_cast<unsigned>(page)});
        rows.back().picture = info_of(page).glyph[0];
        rows.back().hint = t(info_of(page).hint);
    }
    return rows;
}

/// Everything on a page: the pages inside it, the rows made here, and those of pages.h.
std::vector<st::Row> page_rows(st::Page page) {
    std::vector<st::Row> rows;
    switch (page) {
    case st::Page::display: rows = display_rows(); break;
    case st::Page::network: rows = network_rows(); break;
    case st::Page::wifi: rows = wifi_rows(); break;
    case st::Page::bluetooth: rows = bluetooth_rows(); break;
    case st::Page::menu: rows = menu_rows(); break;
    case st::Page::update: rows = update_rows(); break;
    case st::Page::security: rows = security_rows(); break;
    case st::Page::sound: rows = sound_rows(); break;
    case st::Page::power: rows = power_rows(); break;
    case st::Page::storage: rows = storage_rows(); break;
    case st::Page::personalization: rows = personalization_rows(); break;
    case st::Page::taskbar: rows = taskbar_rows(); break;
    case st::Page::apps: rows = apps_rows(); break;
    case st::Page::add: rows = add_page_rows(); break;
    case st::Page::startup: rows = startup_rows(); break;
    case st::Page::time: rows = time_rows(); break;
    case st::Page::about: rows = about_rows(); break;
    default: break; // the areas, and the pages of pages.h alone
    }
    if (!st::pages_in(page).empty()) {
        std::vector<st::Row> links = area_rows(page);
        links.insert(links.end(), std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
        rows = std::move(links);
    }
    return st::with_groups(std::move(rows), st::more_rows(page, g.point));
}

void show(bool keep_place) {
    std::vector<st::Row> rows;
    if (g.finding) {
        rows = found_rows();
        if (is_fluent(current_style())) {
            rows = st::as_cards(st::with_title(std::move(rows), t(Text::set_found))); // the ids are places in the list here
        }
        st::set_rows(g.rows, std::move(rows), keep_place);
        return;
    }
    rows = page_rows(g.page);
    if (is_fluent(current_style())) { // Windows 11 writes the page's name large over its rows
        if (!apps_head()) { // which has the search box under its title
            rows = st::with_title(std::move(rows), page_title(g.page));
            rows.front().label = page_path(g.page);
        }
        rows = dressed(std::move(rows));
    } else {
        rows = undressed(std::move(rows));
    }
    if (g.page == st::Page::time) {
        g.time_page = rows;
    }
    st::set_rows(g.rows, std::move(rows), keep_place);
}

void fill_home() {
    std::vector<st::Tile> tiles;
    for (std::size_t i = 0; i < st::kAreaCount; ++i) {
        tiles.push_back({kPageInfo[i].glyph, std::wstring(t(kPageInfo[i].title)), std::wstring(t(kPageInfo[i].hint)), static_cast<unsigned>(i)});
    }
    st::set_tiles(g.home, std::wstring(t(Text::set_title)), std::move(tiles));
}

/// The strip over the tiles: this PC, the network, the room on the Windows drive and Windows Update.
void fill_home_facts() {
    std::vector<st::Tile> facts;
    const auto add = [&facts](st::Page page, std::wstring title, std::wstring value) {
        facts.push_back({info_of(page).glyph, std::move(title), std::move(value), static_cast<unsigned>(page)});
    };
    std::wstring device, edition;
    for (const auto& [fact, value] : st::about_facts(g.point)) {
        if (fact == st::Fact::device) {
            device = value;
        } else if (fact == st::Fact::edition) {
            edition = value;
        }
    }
    add(st::Page::about, edition, device);
    const std::vector<st::Adapter> adapters = st::adapters(); // connected ones first
    add(st::Page::network, std::wstring(t(Text::set_network)), adapters.empty() ? std::wstring(t(Text::set_net_none)) : status_text(st::status(adapters.front())));
    wchar_t windows[MAX_PATH] = {};
    GetSystemWindowsDirectoryW(windows, MAX_PATH);
    for (const st::Drive& drive : st::drives()) {
        if (drive.letter == windows[0]) {
            add(st::Page::storage, tf<Text::set_drive>(std::wstring(1, drive.letter)),
                tf<Text::set_drive_free>(st::format_size(drive.free_bytes, g.point), st::format_size(drive.total, g.point)));
        }
    }
    add(st::Page::update, std::wstring(t(Text::set_update)), update_state());
    st::set_facts(g.home, std::move(facts));
}

/// The grid over everything, or the page list and the rows.
void show_home_grid(bool on) {
    g.at_home = on;
    if (on) {
        fill_home_facts();
    }
    const int pages = on ? SW_HIDE : SW_SHOW;
    for (const HWND nav : g.nav) {
        ShowWindow(nav, pages);
    }
    ShowWindow(g.home_button, pages);
    ShowWindow(g.rows, pages);
    ShowWindow(g.app_search, apps_head() ? SW_SHOW : SW_HIDE);
    SendMessageW(g.main, WM_SIZE, 0, 0); // the search box is wider over the grid
    st::show_home(g.home, on);
    if (on) {
        KillTimer(g.main, kSoundTimer);
        KillTimer(g.main, kClockTimer);
        SetFocus(g.home);
    }
}

void open_page(st::Page page) {
    if (g.at_home) {
        show_home_grid(false);
    }
    if (page != g.page && GetWindowTextLengthW(g.app_search) != 0) {
        set_text(g.app_search, L""); // what was typed was for the other page
    }
    g.page = page;
    if (page == st::Page::about && !g.about_looked) {
        look_for_wincpp();
    }
    if (apps_head()) {
        SendMessageW(g.app_search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(t(page == st::Page::add ? Text::set_add_search : Text::set_apps_search).data()));
    }
    for (std::size_t i = 0; i < std::size(g.nav); ++i) {
        set_active(g.nav[i], kPageInfo[i].page == st::area_of(page));
    }
    ShowWindow(g.app_search, apps_head() ? SW_SHOW : SW_HIDE);
    SendMessageW(g.main, WM_SIZE, 0, 0); // the Apps page has its search box over the rows
    InvalidateRect(g.main, nullptr, TRUE);
    if (page == st::Page::sound) {
        SetTimer(g.main, kSoundTimer, 1000, nullptr); // the volume keys and other programs change it too
    } else {
        KillTimer(g.main, kSoundTimer);
    }
    if (page == st::Page::time) {
        SetTimer(g.main, kClockTimer, 1000, nullptr);
    } else {
        KillTimer(g.main, kClockTimer);
    }
    if (page == st::Page::storage) {
        read_bin();
        start_temp(false);
    }
    if (page == st::Page::wifi) {
        st::wifi_watch(g.main, kWifiEvent);
    }
    if (page == st::Page::bluetooth) {
        radio_job({}); // a fresh reading
    }
    if (page == st::Page::network) {
        hotspot_job({});
    }
    if (page == st::Page::security) {
        read_threat_history();
    }
    if (page == st::Page::apps) {
        store_job({});
    }
    if (page == st::Page::add) {
        search_winget(); // what stands in the box, when it was not searched for yet
    }
    st::more_opened(g.main, page);
    show(false);
}

/// After the language changed: every text of the window again.
void retitle() {
    set_text(g.main, t(Text::set_title));
    for (std::size_t i = 0; i < std::size(g.nav); ++i) {
        set_text(g.nav[i], t(kPageInfo[i].title));
    }
    set_text(g.home_button, t(Text::set_home));
    SendMessageW(g.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(t(Text::set_search).data()));
    fill_home();
    show(true);
    InvalidateRect(g.main, nullptr, TRUE);
}

void set_language(const char* code) {
    auto config = load_config(config_path());
    if (!config) {
        info(g.main, config.error().message); // a settings file of another version is not written over
        return;
    }
    config.value().set("general", "language", code);
    if (const auto saved = save_config(config_path(), config.value()); !saved) {
        info(g.main, saved.error().message);
        return;
    }
    announce_settings(); // every WinCpp window reads the file again
    retitle();
}

void app_clicked(std::size_t index, POINT at) {
    if (index >= g.apps.size()) {
        return;
    }
    const st::App app = g.apps[index];
    std::vector<std::pair<Text, const std::wstring*>> offered;
    if (!app.change.empty()) {
        offered.emplace_back(Text::set_app_change, &app.change);
    }
    if (!app.repair.empty()) {
        offered.emplace_back(Text::set_app_repair, &app.repair);
    }
    if (!app.uninstall.empty()) {
        offered.emplace_back(Text::set_do_uninstall, &app.uninstall);
    }
    if (offered.empty()) {
        return;
    }
    if (offered.size() > 1 || app.uninstall.empty()) {
        std::vector<std::wstring> names;
        for (const auto& [name, command] : offered) {
            names.emplace_back(t(name));
        }
        const auto picked = pick(g.main, names, std::nullopt, at.x, at.y);
        if (!picked) {
            return;
        }
        if (const auto& [name, command] = offered[*picked]; command != &app.uninstall) {
            if (!confirm(g.main, command == &app.repair ? tf<Text::set_app_repair_ask>(app.name) : tf<Text::set_app_change_ask>(app.name))) {
                return;
            }
            if (const unsigned long code = st::start_uninstaller(*command); code != ERROR_SUCCESS && code != ERROR_CANCELLED) {
                os_error(g.main, app.name, code);
            }
            return;
        }
    }
    if (!confirm(g.main, tf<Text::set_uninstall_ask>(app.name))) {
        return;
    }
    g.add_notes.clear(); // "Installed" may not be true any more
    if (const unsigned long code = st::start_uninstaller(app.uninstall); code != ERROR_SUCCESS && code != ERROR_CANCELLED) {
        os_error(g.main, app.name, code);
    }
}

void go_to(st::Place place);

void row_clicked(unsigned id) {
    POINT at = {};
    GetCursorPos(&at);
    if (g.finding) { // a result: its page, and the setting's row on it
        if (id != 0 && id <= g.found.size()) {
            const st::Setting hit = g.found[id - 1];
            go_to(hit.page);
            st::pick_row(g.rows, hit.name);
        }
        return;
    }
    if (id >= st::kMoreFirst) {
        if (const auto page = st::more_link(id)) {
            go_to(*page);
        } else {
            st::more_clicked(g.main, g.page, id, at);
            show(true);
        }
    } else if (id >= kAddFirst && id <= kAddLast) {
        if (g.page == st::Page::add) {
            add_clicked(id - kAddFirst);
            show(true);
        }
    } else if (id == kGetWinget) {
        ShellExecuteW(g.main, L"open", L"ms-windows-store://pdp/?ProductId=9NBLGGH4NNS1", nullptr, nullptr, SW_SHOWNORMAL); // App Installer
    } else if (id >= kStoreFirst && id < kAddFirst) {
        if (g.page == st::Page::apps && id - kStoreFirst < g.store.size() && g.store_removing.empty()) {
            const st::StoreApp app = g.store[id - kStoreFirst];
            if (confirm(g.main, tf<Text::set_store_ask>(app.name))) {
                g.add_notes.clear(); // "Installed" may not be true any more
                store_job(app.package);
                show(true);
            }
        }
    } else if (id >= kLinkFirst) {
        go_to(static_cast<st::Page>(id - kLinkFirst));
    } else if (id == kStyle) {
        popup(g.styles, g.main, at.x, at.y);
    } else if (id == kLanguage) {
        popup(g.languages, g.main, at.x, at.y);
    } else if (id == kUpdCheck || id == kUpdInstall || id == kUpdInstallPicked || (id >= kUpdOptionalFirst && id <= kUpdOptionalLast)) {
        if (g.page == st::Page::update) {
            update_clicked(id);
            show(true);
        }
    } else if (id >= kMenuFirst && id <= kMenuLast) {
        if (g.page == st::Page::menu) {
            menu_clicked(id - kMenuFirst);
            show(true);
        }
    } else if (id >= kQuickScan && id <= kWindowsSecurity) {
        if (g.page == st::Page::security) {
            security_clicked(id);
            show(true);
        }
    } else if (id >= kStartupFirst && id <= kStartupLast) {
        if (g.page == st::Page::startup) {
            startup_clicked(id - kStartupFirst);
            show(true);
        }
    } else if (id >= kTlNow && id <= kTlLanguageLast) {
        if (g.page == st::Page::time) {
            time_clicked(id, at);
            show(true);
        }
    } else if (id == kAboutCheck) {
        look_for_wincpp();
        show(true);
    } else if (id == kAboutGet) {
        if (g.about.offer == AboutOffer::install) {
            install_wincpp();
            show(true);
        } else {
            open_release();
        }
    } else if (id == kWifiSwitch) {
        if (const auto radio = st::wifi_radio(); g.page == st::Page::wifi && radio && radio->hardware_on) {
            if (!radio_job([on = !radio->software_on] { st::set_radio(st::RadioKind::wifi, on); })) {
                info(g.main, t(Text::set_bt_busy));
            }
            show(true);
        }
    } else if (id == kBtSwitch || id == kAirplane || id == kBtScan || (id >= kBtPairedFirst && id <= kBtNearLast)) {
        if (g.page == st::Page::bluetooth) {
            bluetooth_clicked(id, at);
            show(true);
        }
    } else if (id == kWifiScan || (id >= kWifiFirst && id <= kWifiLast)) {
        if (g.page == st::Page::wifi) {
            if (id == kWifiScan) {
                st::wifi_scan();
            } else {
                wifi_clicked(id - kWifiFirst, at);
            }
            show(true);
        }
    } else if (id >= kTbDock && id <= kTbTray) {
        if (g.page == st::Page::taskbar) {
            taskbar_clicked(id, at);
        }
        show(true);
    } else if (id >= kVideo && id <= kVideoSpeed) {
        if (g.page == st::Page::personalization) {
            video_clicked(id, at);
        }
        show(true);
    } else if (id == kNight) {
        std::vector<std::wstring> names;
        std::optional<std::size_t> current;
        const std::uint32_t now = st::night_kelvin();
        for (std::size_t i = 0; i < std::size(st::kNightSteps); ++i) {
            names.push_back(st::kNightSteps[i] == 0 ? std::wstring(t(Text::set_wifi_off)) : std::to_wstring(st::kNightSteps[i]) + L" K");
            if (st::kNightSteps[i] == now) {
                current = i;
            }
        }
        if (const auto picked = pick(g.main, names, current, at.x, at.y)) {
            st::set_night(st::kNightSteps[*picked]);
        }
        show(true);
    } else if ((id >= kProxyOn && id <= kHotspotPassword) || (id >= kVpnFirst && id <= kVpnLast)) {
        if (g.page == st::Page::network) {
            network_clicked(id);
        }
    } else if (id >= kMonitor && id <= kHdr) {
        if (g.page == st::Page::display) {
            display_clicked(id, at);
            show(true);
        }
    } else if (id == kOutMute || id == kInMute) {
        if (const auto device = st::endpoint(id == kInMute)) {
            st::set_muted(id == kInMute, !device->muted);
        }
        show(true);
    } else if (id == kOutDevice || id == kInDevice) {
        const std::vector<st::AudioDevice> devices = st::audio_devices(id == kInDevice);
        std::vector<std::wstring> names;
        std::optional<std::size_t> current;
        for (const st::AudioDevice& one : devices) {
            if (one.chosen) {
                current = names.size();
            }
            names.push_back(one.name);
        }
        if (const auto picked = pick(g.main, names, current, at.x, at.y); picked && picked != current) {
            if (const long code = st::choose_audio_device(id == kInDevice, devices[*picked].id); code != 0) {
                os_error(g.main, names[*picked], static_cast<unsigned long>(code));
            }
        }
        show(true);
    } else if (id == kPlan) {
        const st::Plans plans = st::power_plans();
        if (const auto picked = pick(g.main, plans.names, plans.active, at.x, at.y)) {
            if (const unsigned long code = st::set_power_plan(*picked); code != ERROR_SUCCESS) {
                os_error(g.main, t(Text::set_plan), code);
            }
        }
        show(true);
    } else if (id == kScreenOff || id == kSleepAfter) {
        pick_timeout(id == kScreenOff ? st::Timeout::screen : st::Timeout::sleep, id == kScreenOff ? Text::set_screen_off : Text::set_sleep_after, at);
        show(true);
    } else if (id == kRecycle) {
        (void)st::empty_recycle_bin(g.main); // Windows asks and reports by itself; "no" is not an error
        read_bin();
        show(true);
    } else if (id == kTemp) {
        clean_temp_asked();
        show(true);
    } else if (id >= kAppFirst) {
        if (g.page == st::Page::apps) {
            app_clicked(id - kAppFirst, at);
        }
    } else {
        for (const Switch& s : kSwitches) {
            if (s.id == id && g.page == st::Page::personalization) {
                const bool on = st::toggle_on(st::user_number(s.key, s.name), s.on_when, s.fallback);
                if (const unsigned long code = st::set_user_number(s.key, s.name, st::toggle_value(!on, s.on_when)); code != ERROR_SUCCESS) {
                    os_error(g.main, t(s.label), code);
                }
                show(true);
            }
        }
    }
}

/// Shows a place without writing it into the history.
void show_place(st::Place place) {
    if (g.finding) {
        g.finding = false; // before the box is emptied: that tells of a change too
        set_text(g.search, L"");
    }
    if (place) {
        open_page(*place);
        SetFocus(g.rows);
    } else {
        show_home_grid(true);
    }
    EnableWindow(g.back, g.history.can_back());
    EnableWindow(g.forward, g.history.can_forward());
}

/// A place the user picked: from here Back leads to where the window was.
void go_to(st::Place place) {
    g.history.go(place);
    show_place(place);
}

void go_back(bool forward) {
    if (forward ? g.history.forward() : g.history.back()) {
        show_place(g.history.current());
    }
}

/// The search box was typed in.
void find_typed() {
    if (!text(g.search).empty()) {
        g.finding = true;
        if (g.at_home) {
            show_home_grid(false);
        }
        ShowWindow(g.app_search, SW_HIDE);
        for (const HWND nav : g.nav) {
            set_active(nav, false);
        }
        SendMessageW(g.main, WM_SIZE, 0, 0);
        InvalidateRect(g.main, nullptr, TRUE);
        show(false);
    } else if (g.finding) { // emptied: back to where the window was, and more may be typed
        show_place(g.history.current());
        SetFocus(g.search);
    }
}

/// Enter opens the first result, the down arrow goes into the list, Esc ends the search.
LRESULT CALLBACK search_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_DOWN)) {
        if (wp == VK_ESCAPE) {
            set_text(h, L"");
        } else if (g.finding && wp == VK_RETURN) {
            row_clicked(1);
        } else if (g.finding) {
            SetFocus(g.rows);
            SendMessageW(g.rows, WM_KEYDOWN, VK_DOWN, 0);
        }
        return 0;
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE)) {
        return 0; // no beep
    }
    return DefSubclassProc(h, msg, wp, lp);
}

void create(HWND h) {
    g.main = h;
    wchar_t point[8] = {};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, point, 8) > 1) {
        g.point = point[0];
    }
    hook_theme(h); // the popup menus are measured in the style
    for (std::size_t i = 0; i < std::size(g.nav); ++i) {
        g.nav[i] = ctl(h, L"BUTTON", t(kPageInfo[i].title), WS_TABSTOP, 0, kNavFirst + static_cast<UINT>(i));
        set_kind(g.nav[i], Kind::nav);
        set_glyph(g.nav[i], kPageInfo[i].glyph[0]);
        set_glyph_colour(g.nav[i], kPageInfo[i].colour);
    }
    g.back = ctl(h, L"BUTTON", L"", WS_TABSTOP, 0, kBackButton);
    g.forward = ctl(h, L"BUTTON", L"", WS_TABSTOP, 0, kForwardButton);
    for (const HWND arrow : {g.back, g.forward}) {
        set_kind(arrow, Kind::nav);
        set_glyph(arrow, arrow == g.back ? L'\xE72B' : L'\xE72A');
        set_tip(arrow, t(arrow == g.back ? Text::fm_m_back : Text::fm_m_forward));
        EnableWindow(arrow, FALSE);
    }
    g.search = ctl(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kSearch);
    SendMessageW(g.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(t(Text::set_search).data()));
    SetWindowSubclass(g.search, search_proc, 1, 0);
    g.home_button = ctl(h, L"BUTTON", t(Text::set_home), WS_TABSTOP, 0, kHomeButton);
    set_kind(g.home_button, Kind::nav);
    set_glyph(g.home_button, L'\xE80F');
    set_glyph_colour(g.home_button, rgb(224, 130, 40));
    g.rows = st::create_rows_view(h);
    g.app_search = ctl(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kAppSearch);
    SendMessageW(g.app_search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(t(Text::set_apps_search).data()));
    ShowWindow(g.app_search, SW_HIDE);
    g.home = st::create_home_view(h);
    fill_home();
    std::vector<MenuItem> styles, languages;
    for (std::size_t i = 0; i < all_styles().size(); ++i) {
        styles.push_back({kStyleFirst + static_cast<UINT>(i), style_title(all_styles()[i])});
    }
    for (std::size_t i = 0; i < std::size(kLanguages); ++i) {
        languages.push_back({kLanguageFirst + static_cast<UINT>(i), kLanguages[i].name});
    }
    const Menu style_menu[] = {{L"", std::move(styles)}}, language_menu[] = {{L"", std::move(languages)}};
    g.styles = GetSubMenu(make_menu(style_menu), 0); // the bars around them live as long as the program
    g.languages = GetSubMenu(make_menu(language_menu), 0);
}

void command(UINT id, UINT code, bool from_control) {
    if (from_control) {
        if (id == kSearch) {
            if (code == EN_CHANGE) {
                find_typed();
            }
        } else if (id == kAppSearch) {
            if (code == EN_CHANGE && g.page == st::Page::apps) {
                show(false);
            } else if (code == EN_CHANGE && g.page == st::Page::add) {
                if (!g.add_error.empty()) { // the text that failed may be asked again
                    g.add_error.clear();
                    g.add_asked.clear();
                }
                SetTimer(g.main, kAddTimer, 500, nullptr); // winget takes seconds: not for every letter
                show(false);
            }
        } else if (id == kHomeButton && code == BN_CLICKED) {
            go_to({});
        } else if ((id == kBackButton || id == kForwardButton) && code == BN_CLICKED) {
            go_back(id == kForwardButton);
        } else if (id >= kNavFirst && id < kNavFirst + std::size(g.nav) && code == BN_CLICKED) {
            go_to(kPageInfo[id - kNavFirst].page);
        }
    } else if (id == kGoSearch) {
        SetFocus(g.search);
        SendMessageW(g.search, EM_SETSEL, 0, -1);
    } else if (id == kGoBack || id == kGoForward) {
        go_back(id == kGoForward);
    } else if (id >= kStyleFirst && id < kStyleFirst + all_styles().size()) {
        set_style(all_styles()[id - kStyleFirst]);
        SendMessageW(g.main, WM_SIZE, 0, 0); // the Windows 11 styles place the search box elsewhere
        InvalidateRect(g.main, nullptr, TRUE);
        show(true);
    } else if (id >= kLanguageFirst && id < kLanguageFirst + std::size(kLanguages)) {
        set_language(kLanguages[id - kLanguageFirst].code);
    }
}

/// The account over the list of pages, in the Windows 11 styles and where the window is high enough for it and the
/// whole list; nothing else gives way for it.
constexpr int kAccountTop = 52, kAccountSize = 48, kNavWidth = 260;
bool account_shown(HWND h) {
    return is_fluent(current_style()) && !g.at_home && client(h).cy >= px(kAccountTop + kAccountSize + 48 + 40 * static_cast<int>(std::size(g.nav) + 1) + 8);
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        const bool titled = is_fluent(current_style());
        const int nav = px(kNavWidth), line = px(40), top = px(8) + line; // the arrows have the first line, in both views
        const int below = !titled || g.at_home ? 0 : account_shown(h) ? px(kAccountTop + kAccountSize + 12) : top + px(4); // the search box under them, as Windows 11 has it
        const int list = below != 0 ? below + px(40) : top;
        const auto pages = static_cast<int>(std::size(g.nav)) + 1;
        const int step = below != 0 ? std::clamp((static_cast<int>(c.cy) - list - px(4)) / pages, px(30), line) : line; // a low window brings the list closer together
        place(g.back, px(8), px(8), px(44), line - px(4));
        place(g.forward, px(8) + px(48), px(8), px(44), line - px(4));
        if (below != 0) {
            place(g.search, px(16), below, nav - px(28), px(30));
        } else {
            place(g.search, px(112), px(12), g.at_home ? px(320) : nav - px(124), px(28));
        }
        place(g.home_button, px(8), list, nav - px(16), step - px(4));
        for (std::size_t i = 0; i < std::size(g.nav); ++i) {
            place(g.nav[i], px(8), list + static_cast<int>(i + 1) * step, nav - px(16), step - px(4));
        }
        place(g.home, 0, top - px(8), static_cast<int>(c.cx), std::max(static_cast<int>(c.cy) - (top - px(8)), 0));
        const RECT strip = {0, px(kAccountTop), nav, list}; // the account comes and goes with the height
        InvalidateRect(h, &strip, TRUE);
        const int search = apps_head() ? px(titled ? 92 : 48) : 0;
        const int room = std::max(static_cast<int>(c.cx) - nav, 0), inset = titled ? px(st::cards_span(MulDiv(room, 96, px(96))).first) : px(24);
        place(g.app_search, nav + inset, px(titled ? 56 : 11), std::clamp(static_cast<int>(c.cx) - nav - px(48), px(40), px(420)), px(26));
        place(g.rows, nav, search, std::max(static_cast<int>(c.cx) - nav, 0), std::max(static_cast<int>(c.cy) - search, 0));
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        const HDC dc = BeginPaint(h, &ps);
        if (account_shown(h)) {
            st::draw_account(dc, {px(16), px(kAccountTop), px(kNavWidth - 12), px(kAccountTop + kAccountSize)});
        }
        if (apps_head() && is_fluent(current_style())) { // as rowsview.cpp writes the other pages' names
            const wil::unique_hfont title = make_font(font_face(current_style()), 21, FW_SEMIBOLD);
            const int left = px(kNavWidth + st::cards_span(MulDiv(std::max(static_cast<int>(client(h).cx) - px(kNavWidth), 0), 96, px(96))).first);
            const auto old = wil::SelectObject(dc, title.get());
            label(dc, page_path(g.page), {left, px(8), client(h).cx - px(24), px(48)}, palette().text, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS | DT_NOCLIP);
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.at_home ? g.home : g.rows);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && g.rows != nullptr && g.page != st::Page::wifi && !st::sliding()) {
            if (g.page == st::Page::apps) {
                store_job({});
            } else if (g.page == st::Page::add) {
                search_winget(); // winget may be there now
            }
            show(true); // a value may have been changed elsewhere meanwhile
        }
        return DefWindowProcW(h, msg, wp, lp);
    case st::kRowClicked:
        row_clicked(static_cast<unsigned>(wp));
        return 0;
    case st::kTilePicked: // a tile or a fact of the home grid: its page opens
        if (wp < st::kPageCount) {
            go_to(kPageInfo[wp].page);
        }
        return 0;
    case WM_APPCOMMAND: // a mouse's thumb buttons and a keyboard's browser keys, wherever the pointer or the focus is
        if (const UINT asked = GET_APPCOMMAND_LPARAM(lp); asked == APPCOMMAND_BROWSER_BACKWARD || asked == APPCOMMAND_BROWSER_FORWARD) {
            go_back(asked == APPCOMMAND_BROWSER_FORWARD);
            return TRUE;
        }
        return DefWindowProcW(h, msg, wp, lp);
    case st::kRowSlid:
        if (g.page == st::Page::sound && (wp == kOutVolume || wp == kInVolume)) {
            st::set_volume(wp == kInVolume, static_cast<float>(lp) / 1000.0F);
        } else if (wp >= st::kMoreFirst && !g.finding) {
            st::more_slid(g.page, static_cast<unsigned>(wp), static_cast<float>(lp) / 1000.0F);
        }
        return 0;
    case WM_TIMER:
        if (wp == kSoundTimer && g.page == st::Page::sound && !st::sliding()) {
            show(true);
        } else if (wp == kClockTimer && g.page == st::Page::time && !g.finding) {
            tick();
        } else if (wp == kAddTimer) {
            KillTimer(h, kAddTimer);
            if (g.page == st::Page::add) {
                search_winget();
            }
        } else if (wp == kRevertTimer) {
            revert_now(h);
        }
        return 0;
    case WM_DISPLAYCHANGE:
        if (g.rows != nullptr && g.page == st::Page::display) {
            show(true);
        }
        return DefWindowProcW(h, msg, wp, lp);
    case kIconsDone: {
        {
            const std::lock_guard guard(g.lock);
            for (auto& [place, icon] : g.icons_result) {
                g.icons.insert_or_assign(place, std::move(icon));
            }
            g.icons_result.clear();
        }
        g.icons_busy = g.icons_busy && wp == 0;
        if (!g.finding && !g.at_home && (g.page == st::Page::apps || g.page == st::Page::startup)) {
            show(true);
        }
        return 0;
    }
    case kAboutDone: {
        {
            const std::lock_guard guard(g.lock);
            g.about = g.about_result;
        }
        g.about_busy = g.about_busy && wp != 0;
        if (g.page == st::Page::about) {
            show(true);
        }
        return 0;
    }
    case st::kMoreDone:
    case st::kMoreBright:
        st::more_done(h, msg, wp, lp);
        if (!g.at_home && !g.finding && !st::sliding()) {
            show(true);
        }
        return 0;
    case kRadioDone:
        radio_done();
        return 0;
    case kHotspotDone:
        hotspot_done();
        return 0;
    case kVpnDone:
        vpn_done();
        return 0;
    case kRegionDone:
        region_done();
        return 0;
    case kUpdateDone:
        update_done();
        if (g.at_home) {
            fill_home_facts();
        }
        return 0;
    case kSecurityDone:
        security_done();
        return 0;
    case kWifiEvent:
        wifi_event(static_cast<unsigned>(wp), static_cast<unsigned long>(lp));
        return 0;
    case kStoreDone:
        store_done();
        return 0;
    case kFoundDone:
        {
            const std::lock_guard guard(g.lock);
            g.add_found = g.add_result;
            g.add_error = g.add_error_result;
        }
        g.add_searching = false;
        if (g.page == st::Page::add) {
            search_winget(); // more was typed meanwhile
            if (!g.finding) {
                show(false);
            }
        }
        return 0;
    case kAddDone:
        add_done();
        return 0;
    case kBinDone: {
        {
            const std::lock_guard guard(g.lock);
            g.bin = g.bin_result;
        }
        g.bin_known = true;
        g.bin_busy = false;
        if (g.page == st::Page::storage) {
            show(true);
        }
        return 0;
    }
    case kTempDone: {
        st::TempUse use;
        {
            const std::lock_guard guard(g.lock);
            use = g.worker_result;
        }
        g.temp_busy = false;
        if (wp != 0) {
            info(h, tf<Text::set_temp_done>(std::to_wstring(use.files), st::format_size(use.bytes, g.point)));
            start_temp(false); // what is left
        } else {
            g.temp = use;
        }
        if (g.page == st::Page::storage) {
            show(true);
        }
        return 0;
    }
    case WM_COMMAND:
        command(LOWORD(wp), HIWORD(wp), lp != 0);
        return 0;
    case WM_DESTROY:
        KillTimer(h, kSoundTimer);
        KillTimer(h, kClockTimer);
        g.icon_worker.request_stop();
        g.worker.request_stop(); // a walk through the temporary folder must not hold up the exit
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    if (arguments != nullptr && std::wstring_view(arguments) == L"--nightlight") {
        return st::night_helper(); // no window: the copy that keeps the night light's colours up
    }
    if (arguments != nullptr && std::wstring_view(arguments).starts_with(L"--clock")) {
        const auto job = st::clock_job_from(arguments); // no window: the copy with administrator rights
        return job ? st::clock_job(*job) : ERROR_INVALID_PARAMETER;
    }
    if (arguments != nullptr && std::wstring_view(arguments).starts_with(L"--machine")) {
        const auto job = st::machine_job_from(arguments); // likewise
        return job ? st::machine_job(*job) : ERROR_INVALID_PARAMETER;
    }
    apply_configured_language();
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED); // the Sound page talks to Core Audio
    const HWND main = window(L"WinCppSettings", t(Text::set_title), 1080, 840, window_proc);
    if (main == nullptr) {
        return 1;
    }
    const std::wstring_view wanted = arguments != nullptr ? arguments : L"";
    if (wanted.starts_with(L"--link")) { // a link on the web, so nothing happens without a question
        g.history = st::History(st::Place(st::Page::extensions));
        if (const auto id = ext::parse_link(wanted)) {
            st::more_install(main, *id); // first, so that the page shows that it is busy
        }
        open_page(st::Page::extensions);
    } else if (st::wants_home(wanted)) {
        g.page = st::Page::personalization; // nothing reads Windows until a tile is picked
        show(false);
        show_home_grid(true);
    } else {
        g.history = st::History(st::Place(st::page_for(wanted)));
        open_page(st::page_for(wanted));
    }
    static constexpr Key kKeys[] = {{false, VK_LEFT, kGoBack, true}, {false, VK_RIGHT, kGoForward, true}, {true, L'F', kGoSearch}};
    const int code = run(main, kKeys);
    g.worker.request_stop();
    if (g.worker.joinable()) {
        g.worker.join();
    }
    if (g.icon_worker.joinable()) {
        g.icon_worker.request_stop();
        g.icon_worker.join();
    }
    st::more_end();
    g.store_removal.wait(true); // the user said Yes to it: it is not cut off, nor forgotten when it still waits
    if (!g.store_next.empty()) {
        std::jthread([] { static_cast<void>(st::remove_store_app(g.store_next)); }).join();
    }
    if (g.about_busy || g.radio_busy || g.update_busy || g.threats_busy || g.defender_busy || g.hotspot_busy || g.vpn_busy || g.region_busy || g.bin_busy || g.store_busy || g.add_searching || g.add_busy || st::more_busy()) {
        // a worker still waits for Windows (a Bluetooth search, a search for updates, a scan) and reads `g` when
        // it is done: the process ends here, before the globals are taken apart under it
        ExitProcess(static_cast<UINT>(code));
    }
    return code;
}
