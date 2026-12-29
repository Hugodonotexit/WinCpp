#include "pages.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>

#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.UserProfile.h>

#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include "extensions.h"
#include "machine.h"
#include "mixer.h"
#include "people.h"
#include "quick.h"
#include "settweaks.h"
#include "sysinfo.h"
#include "updates.h"

#include "../panel/bright.h"

namespace wincpp::settings {

using namespace wincpp::ui;

namespace {

constexpr unsigned kQuickFirst = kMoreFirst, kToolFirst = kMoreFirst + 500, kOwnFirst = kMoreFirst + 700, kSenderFirst = kMoreFirst + 1000, kPrinterFirst = kMoreFirst + 1200, kPermissionFirst = kMoreFirst + 1300,
                   kGameFirst = kMoreFirst + 1400, kKindFirst = kMoreFirst + 1600, kMixerFirst = kMoreFirst + 1700, kFolderFirst = kMoreFirst + 1800, kEnd = kMoreFirst + 1900, kExtensionFirst = kMoreFirst + 2000;

/// Rows that are neither in the table of quick.cpp nor a tool to open.
enum Own : unsigned {
    kBright = kOwnFirst, kScreens, kSounds, kQuiet, kFastStart, kPicture, kAccent, kLockPicture, kGraphicsQueue, kAddGame, kPlaces, kServers, kForgetNames, kNewest, kPause, kHours, kRecovery, kRename, kCopy,
    kHomeFolder, kLock, kLanguages, kClickedLast
};

struct Folder {
    std::wstring name, path;
    std::optional<std::uint64_t> bytes; // nothing while it is counted
};

struct State {
    // of the page that is shown, in the order of its rows
    std::vector<std::pair<std::wstring, std::wstring>> senders; // id, name
    std::vector<Printer> printers;
    std::vector<std::pair<std::wstring, std::wstring>> games; // the program's path or id, its settings
    std::vector<AppVolume> volumes;
    std::optional<int> bright; // nothing: no screen here can be dimmed, or not read yet
    bool bright_started = false;
    std::map<std::wstring, std::wstring> names; // of the senders of notifications; empty: none is known
    bool names_read = false;
    std::vector<Folder> folders;
    std::optional<std::vector<PastUpdate>> history;
    std::wstring facts; // the About page as text
    std::jthread counter; // of the folders
    std::atomic<int> busy = 0; // workers that wait for Windows
    std::mutex lock;
    std::vector<std::function<void(HWND)>> finished; // under `lock`: what the workers leave for the window's thread
};
State g;

/// Runs `work` off the window's thread. What it gives back runs on the window's thread afterwards.
void later(HWND main, std::function<std::function<void(HWND)>()> work) {
    ++g.busy;
    std::thread([main, work = std::move(work)] {
        std::function<void(HWND)> then = work();
        {
            const std::lock_guard guard(g.lock);
            g.finished.push_back(std::move(then));
        }
        --g.busy;
        PostMessageW(main, kMoreDone, 0, 0);
    }).detach();
}

/// A job with administrator rights; `restart`: it counts from the next start of Windows on, and says so.
void machine_later(HWND main, MachineJob job, Text what, bool restart = false) {
    later(main, [job = std::move(job), what, restart]() -> std::function<void(HWND)> {
        const unsigned long code = run_machine_job(job);
        return [code, what, restart](HWND window) {
            if (code != ERROR_SUCCESS && code != ERROR_CANCELLED) {
                os_error(window, t(what), code);
            } else if (code == ERROR_SUCCESS && restart) {
                info(window, t(Text::sq_after_restart));
            }
        };
    });
}

Row header(Text name) {
    return {RowKind::header, std::wstring(t(name))};
}

Row made(RowKind kind, std::wstring label, std::wstring value, unsigned id, wchar_t picture, std::optional<Text> hint = {}) {
    Row row;
    row.kind = kind;
    row.label = std::move(label);
    row.value = std::move(value);
    row.id = id;
    row.picture = picture;
    row.combo = kind == RowKind::choice;
    if (hint) {
        row.hint = t(*hint);
    }
    return row;
}
Row made(RowKind kind, Text label, std::wstring value, unsigned id, wchar_t picture, std::optional<Text> hint = {}) {
    return made(kind, std::wstring(t(label)), std::move(value), id, picture, hint);
}
Row switched(Text label, bool on, unsigned id, wchar_t picture, std::optional<Text> hint = {}) {
    Row row = made(RowKind::toggle, label, L"", id, picture, hint);
    row.on = on;
    return row;
}
Row doing(Text label, Text verb, unsigned id, wchar_t picture, std::optional<Text> hint = {}) {
    Row row = made(RowKind::action, label, L"", id, picture, hint);
    row.verb = t(verb);
    return row;
}
Row fact(std::wstring label, std::wstring value) {
    return {RowKind::info, std::move(label), std::move(value)};
}

// ---- programs that do what this one does not ----

struct Tool {
    Page page;
    Text group, label;
    wchar_t picture;
    const wchar_t *file, *arguments; // in the system folder, or one of WinCpp's own
    std::optional<Text> hint{};
    Text verb = Text::set_do_open;
};
constexpr wchar_t kRunDll[] = L"rundll32.exe", kControl[] = L"control.exe", kConsole[] = L"mmc.exe";
constexpr Tool kTools[] = {
    {Page::sound, Text::sq_sound_more, Text::sq_sound_panel, L'\xE7F6', kControl, L"mmsys.cpl", Text::sq_sound_panel_hint},
    {Page::power, Text::set_power_title, Text::sq_power_panel, L'\xE945', kControl, L"powercfg.cpl"},
    {Page::storage, Text::set_storage, Text::sq_diskmap, L'\xE9F9', L"wincpp-diskmap.exe", L"", Text::sq_diskmap_hint},
    {Page::storage, Text::set_storage, Text::sq_disks, L'\xEDA2', L"wincpp-disks.exe", L""},
    {Page::storage, Text::set_storage, Text::sq_defrag, L'\xE9F5', L"dfrgui.exe", L""},
    {Page::mouse, Text::sq_pointer_group, Text::sq_mouse_panel, L'\xE962', kControl, L"main.cpl", Text::sq_mouse_panel_hint},
    {Page::keyboard, Text::set_keyboard, Text::sq_osk, L'\xE765', L"osk.exe", L"", {}, Text::tm_start},
    {Page::printers, Text::sq_connected, Text::sq_devices, L'\xE772', L"wincpp-devices.exe", L""},
    {Page::personalization, Text::sq_saver_group, Text::sq_screensaver, L'\xE7F4', kControl, L"desk.cpl,,@screensaver"},
    {Page::personalization, Text::sq_effects_group, Text::sq_fonts, L'\xE8D2', L"explorer.exe", L"shell:fonts"},
    {Page::personalization, Text::sq_effects_group, Text::sq_performance_options, L'\xE9F5', L"SystemPropertiesPerformance.exe", L""},
    {Page::programs, Text::sq_windows_parts, Text::sq_features, L'\xE74C', L"OptionalFeatures.exe", L"", Text::sq_features_hint},
    {Page::accounts, Text::sq_signin, Text::sq_manage, L'\xE716', L"netplwiz.exe", L"", Text::sq_manage_hint},
    {Page::accounts, Text::sq_signin, Text::sq_passwords, L'\xE8D7', kRunDll, L"keymgr.dll,KRShowKeyMgr"},
    {Page::access, Text::sq_see_group, Text::sq_magnifier, L'\xE71E', L"Magnify.exe", L"", {}, Text::tm_start},
    {Page::access, Text::sq_see_group, Text::sq_narrator, L'\xE7F3', L"Narrator.exe", L"", Text::sq_narrator_hint, Text::tm_start},
    {Page::access, Text::sq_hear_group, Text::sq_captions, L'\xE7F0', L"LiveCaptions.exe", L"", Text::sq_captions_hint, Text::tm_start},
    {Page::access, Text::sq_keys_group, Text::sq_osk, L'\xE765', L"osk.exe", L"", {}, Text::tm_start},
    {Page::security, Text::sq_more, Text::sq_uac, L'\xEA18', L"UserAccountControlSettings.exe", L"", Text::sq_uac_hint},
    {Page::security, Text::sq_more, Text::sq_firewall, L'\xE785', kConsole, L"wf.msc"},
    {Page::security, Text::sq_more, Text::sq_bitlocker, L'\xE72E', kControl, L"/name Microsoft.BitLockerDriveEncryption"},
    {Page::recovery, Text::set_recovery, Text::sq_restore, L'\xE777', L"rstrui.exe", L"", Text::sq_restore_hint},
    {Page::recovery, Text::set_recovery, Text::sq_points, L'\xE823', L"SystemPropertiesProtection.exe", L"", Text::sq_points_hint},
    {Page::recovery, Text::set_recovery, Text::sq_recovery_drive, L'\xE88E', L"RecoveryDrive.exe", L"", Text::sq_recovery_drive_hint},
    {Page::recovery, Text::set_recovery, Text::sq_file_history, L'\xE81C', kControl, L"/name Microsoft.FileHistory", Text::sq_file_history_hint},
    {Page::network, Text::sq_more, Text::sq_adapters, L'\xE839', kControl, L"ncpa.cpl", Text::sq_adapters_hint},
    {Page::about, Text::sq_more, Text::sq_system_options, L'\xE90F', L"SystemPropertiesAdvanced.exe", L""},
    {Page::about, Text::sq_more, Text::sq_variables, L'\xE943', kRunDll, L"sysdm.cpl,EditEnvironmentVariables"},
    {Page::about, Text::sq_more, Text::sq_remote, L'\xE8AF', L"SystemPropertiesRemote.exe", L"", Text::sq_remote_hint},
    {Page::about, Text::sq_more, Text::sq_manage_pc, L'\xEC7A', kConsole, L"compmgmt.msc"},
    // the pages of Windows' own Settings, for what ours does not have
    {Page::display, Text::sw_group, Text::sw_page, L'\xE7F4', L"ms-settings:display", L""},
    {Page::display, Text::sw_group, Text::sw_display_more, L'\xE9E9', L"ms-settings:display-advanced", L""},
    {Page::display, Text::sw_group, Text::sw_project, L'\xEBC6', L"ms-settings:project", L""},
    {Page::sound, Text::sw_group, Text::sw_page, L'\xE767', L"ms-settings:sound", L""},
    {Page::sound, Text::sw_group, Text::sw_sound_devices, L'\xE7F6', L"ms-settings:sound-devices", L""},
    {Page::notify, Text::sw_group, Text::sw_page, L'\xEA8F', L"ms-settings:notifications", L""},
    {Page::notify, Text::sw_group, Text::sw_focus, L'\xE708', L"ms-settings:quiethours", L""},
    {Page::power, Text::sw_group, Text::sw_page, L'\xE945', L"ms-settings:powersleep", L""},
    {Page::power, Text::sw_group, Text::sw_energy, L'\xE8BE', L"ms-settings:energyrecommendations", L""},
    {Page::storage, Text::sw_group, Text::sw_page, L'\xEDA2', L"ms-settings:storagesense", L""},
    {Page::storage, Text::sw_group, Text::sw_cleanup, L'\xE74D', L"ms-settings:storagerecommendations", L""},
    {Page::storage, Text::sw_group, Text::sw_save_places, L'\xE74E', L"ms-settings:savelocations", L""},
    {Page::storage, Text::sw_group, Text::sw_volumes, L'\xEDA2', L"ms-settings:disksandvolumes", L""},
    {Page::storage, Text::sw_group, Text::sw_backup, L'\xE753', L"ms-settings:backup", L""},
    {Page::multitask, Text::sw_group, Text::sw_page, L'\xE7C4', L"ms-settings:multitasking", L""},
    {Page::multitask, Text::sw_group, Text::sw_nearby, L'\xE72D', L"ms-settings:crossdevice", L""},
    {Page::recovery, Text::sw_group, Text::sw_page, L'\xE777', L"ms-settings:recovery", L""},
    {Page::recovery, Text::sw_group, Text::sw_troubleshoot, L'\xE90F', L"ms-settings:troubleshoot", L""},
    {Page::about, Text::sw_group, Text::sw_page, L'\xE946', L"ms-settings:about", L""},
    {Page::about, Text::sw_group, Text::sw_activation, L'\xE8D7', L"ms-settings:activation", L""},
    {Page::about, Text::sw_group, Text::sw_components, L'\xE74C', L"ms-settings:systemcomponents", L""},
    {Page::about, Text::sw_group, Text::sw_developers, L'\xE943', L"ms-settings:developers", L""},
    {Page::bluetooth, Text::sw_group, Text::sw_page, L'\xE702', L"ms-settings:bluetooth", L""},
    {Page::bluetooth, Text::sw_group, Text::sw_devices, L'\xE772', L"ms-settings:connecteddevices", L""},
    {Page::bluetooth, Text::sw_group, Text::sw_phone, L'\xE8EA', L"ms-settings:mobile-devices", L""},
    {Page::mouse, Text::sw_group, Text::sw_page, L'\xE962', L"ms-settings:mousetouchpad", L""},
    {Page::mouse, Text::sw_group, Text::sw_touch, L'\xE815', L"ms-settings:devices-touch", L""},
    {Page::mouse, Text::sw_group, Text::sw_pen, L'\xE76D', L"ms-settings:pen", L""},
    {Page::keyboard, Text::sw_group, Text::sw_page, L'\xE765', L"ms-settings:typing", L""},
    {Page::keyboard, Text::sw_group, Text::sw_text_input, L'\xE765', L"ms-settings:personalization-textinput", L""},
    {Page::printers, Text::sw_group, Text::sw_page, L'\xE749', L"ms-settings:printers", L""},
    {Page::printers, Text::sw_group, Text::sw_cameras, L'\xE722', L"ms-settings:camera", L""},
    {Page::network, Text::sw_group, Text::sw_page, L'\xE774', L"ms-settings:network-status", L""},
    {Page::network, Text::sw_group, Text::sw_ethernet, L'\xE839', L"ms-settings:network-ethernet", L""},
    {Page::network, Text::sw_group, Text::sw_vpn, L'\xE705', L"ms-settings:network-vpn", L""},
    {Page::network, Text::sw_group, Text::sw_dialup, L'\xE717', L"ms-settings:network-dialup", L""},
    {Page::network, Text::sw_group, Text::sw_data, L'\xE9D2', L"ms-settings:datausage", L""},
    {Page::network, Text::sw_group, Text::sw_net_more, L'\xE713', L"ms-settings:network-advancedsettings", L""},
    {Page::wifi, Text::sw_group, Text::sw_page, L'\xE701', L"ms-settings:network-wifi", L""},
    {Page::wifi, Text::sw_group, Text::sw_known, L'\xE701', L"ms-settings:network-wifisettings", L""},
    {Page::personalization, Text::sw_group, Text::sw_page, L'\xE771', L"ms-settings:personalization", L""},
    {Page::personalization, Text::sw_group, Text::sw_themes, L'\xE790', L"ms-settings:themes", L""},
    {Page::personalization, Text::sw_group, Text::sw_lock, L'\xE72E', L"ms-settings:lockscreen", L""},
    {Page::personalization, Text::sw_group, Text::sw_lighting, L'\xE781', L"ms-settings:personalization-lighting", L""},
    {Page::taskbar, Text::sw_group, Text::sw_page, L'\xE90E', L"ms-settings:taskbar", L""},
    {Page::taskbar, Text::sw_group, Text::sw_start, L'\xE8FC', L"ms-settings:personalization-start", L""},
    {Page::apps, Text::sw_group, Text::sw_page, L'\xE71D', L"ms-settings:appsfeatures", L""},
    {Page::programs, Text::sw_group, Text::sw_optional, L'\xE74C', L"ms-settings:optionalfeatures", L""},
    {Page::programs, Text::sw_group, Text::sw_websites, L'\xE774', L"ms-settings:appsforwebsites", L""},
    {Page::programs, Text::sw_group, Text::sw_maps, L'\xE707', L"ms-settings:maps", L""},
    {Page::defaults, Text::sw_group, Text::sw_page, L'\xE71D', L"ms-settings:defaultapps", L""},
    {Page::startup, Text::sw_group, Text::sw_page, L'\xE7B5', L"ms-settings:startupapps", L""},
    {Page::accounts, Text::sw_group, Text::sw_page, L'\xE77B', L"ms-settings:yourinfo", L""},
    {Page::accounts, Text::sw_group, Text::sw_signin, L'\xE8D7', L"ms-settings:signinoptions", L""},
    {Page::accounts, Text::sw_group, Text::sw_passkeys, L'\xE8D7', L"ms-settings:savedpasskeys", L""},
    {Page::accounts, Text::sw_group, Text::sw_mail, L'\xE715', L"ms-settings:emailandaccounts", L""},
    {Page::accounts, Text::sw_group, Text::sw_family, L'\xE716', L"ms-settings:family-group", L""},
    {Page::accounts, Text::sw_group, Text::sw_work, L'\xE821', L"ms-settings:workplace", L""},
    {Page::time, Text::sw_group, Text::sw_page, L'\xE823', L"ms-settings:dateandtime", L""},
    {Page::time, Text::sw_group, Text::sw_language, L'\xE775', L"ms-settings:regionlanguage", L""},
    {Page::time, Text::sw_group, Text::sw_speech, L'\xE720', L"ms-settings:speech", L""},
    {Page::gaming, Text::sw_group, Text::sw_game_bar, L'\xE7FC', L"ms-settings:gaming-gamebar", L""},
    {Page::gaming, Text::sw_group, Text::sw_captures, L'\xE722', L"ms-settings:gaming-gamedvr", L""},
    {Page::access, Text::sw_group, Text::sw_page, L'\xE776', L"ms-settings:easeofaccess", L""},
    {Page::access, Text::sw_group, Text::sw_filters, L'\xE790', L"ms-settings:easeofaccess-colorfilter", L""},
    {Page::access, Text::sw_group, Text::sw_pointer, L'\xE8B0', L"ms-settings:easeofaccess-mousepointer", L""},
    {Page::access, Text::sw_group, Text::sw_effects, L'\xE771', L"ms-settings:easeofaccess-visualeffects", L""},
    {Page::access, Text::sw_group, Text::sw_hearing, L'\xE7F6', L"ms-settings:easeofaccess-hearingaids", L""},
    {Page::access, Text::sw_group, Text::sw_eye, L'\xE7B3', L"ms-settings:easeofaccess-eyecontrol", L""},
    {Page::access, Text::sw_group, Text::sw_voice, L'\xE720', L"ms-settings:easeofaccess-speechrecognition", L""},
    {Page::privacy, Text::sw_group, Text::sw_page, L'\xE72E', L"ms-settings:privacy", L""},
    {Page::privacy, Text::sw_group, Text::sw_activity, L'\xE81C', L"ms-settings:privacy-activityhistory", L""},
    {Page::security, Text::sw_group, Text::sw_page, L'\xEA18', L"ms-settings:windowsdefender", L""},
    {Page::security, Text::sw_group, Text::sw_find, L'\xE707', L"ms-settings:findmydevice", L""},
    {Page::security, Text::sw_group, Text::sw_encryption, L'\xE72E', L"ms-settings:deviceencryption", L""},
    {Page::update, Text::sw_group, Text::sw_page, L'\xE895', L"ms-settings:windowsupdate", L""},
    {Page::update, Text::sw_group, Text::sw_updates, L'\xE81C', L"ms-settings:windowsupdate-history", L""},
    {Page::update, Text::sw_group, Text::sw_update_more, L'\xE713', L"ms-settings:windowsupdate-options", L""},
    {Page::update, Text::sw_group, Text::sw_delivery, L'\xE896', L"ms-settings:delivery-optimization", L""},
};

/// Where a tool lies; empty when this PC does not have it. An address of Windows' Settings stays as it is. Ours are beside this program, or each in a folder of its
/// own as they are installed.
std::filesystem::path tool_file(const wchar_t* name) {
    std::error_code ec;
    wchar_t folder[MAX_PATH] = {};
    if (std::wstring_view(name).starts_with(L"ms-settings:")) {
        return name;
    }
    if (const std::wstring_view file = name; file.starts_with(L"wincpp-")) {
        const std::filesystem::path here = exe_path().parent_path(), own = file.substr(7, file.size() - 11);
        for (const std::filesystem::path& place : {here / name, here.parent_path() / own / name}) {
            if (std::filesystem::exists(place, ec)) {
                return place;
            }
        }
        return {};
    }
    const bool windows = std::wstring_view(name) == L"explorer.exe";
    if ((windows ? GetWindowsDirectoryW(folder, MAX_PATH) : GetSystemDirectoryW(folder, MAX_PATH)) == 0) {
        return {};
    }
    const std::filesystem::path file = std::filesystem::path(folder) / name;
    return std::filesystem::exists(file, ec) ? file : std::filesystem::path();
}

void start(HWND main, const std::filesystem::path& file, const std::wstring& arguments) {
    SHELLEXECUTEINFOW run = {sizeof(run)};
    run.fMask = SEE_MASK_NOASYNC;
    run.hwnd = main;
    run.lpFile = file.c_str();
    run.lpParameters = arguments.empty() ? nullptr : arguments.c_str();
    run.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&run)) { // Windows shows its own message, but for a "no" to administrator rights
        return;
    }
}

std::vector<Row> tool_rows(Page page) {
    std::vector<Row> rows;
    std::optional<Text> group;
    for (std::size_t i = 0; i < std::size(kTools); ++i) {
        const Tool& tool = kTools[i];
        if (tool.page != page || tool_file(tool.file).empty()) {
            continue;
        }
        if (group != tool.group) {
            group = tool.group;
            rows.push_back(header(tool.group));
        }
        rows.push_back(doing(tool.label, tool.verb, kToolFirst + static_cast<unsigned>(i), tool.picture, tool.hint));
    }
    return rows;
}

// ---- display ----

constexpr std::pair<DISPLAYCONFIG_TOPOLOGY_ID, Text> kTopologies[] = {{DISPLAYCONFIG_TOPOLOGY_INTERNAL, Text::sq_screens_first}, {DISPLAYCONFIG_TOPOLOGY_CLONE, Text::sq_screens_same}, {DISPLAYCONFIG_TOPOLOGY_EXTEND, Text::sq_screens_extend},
    {DISPLAYCONFIG_TOPOLOGY_EXTERNAL, Text::sq_screens_second}};

/// How the screens are used together; nothing with one screen.
std::optional<std::size_t> screens_now() {
    UINT32 paths = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ALL_PATHS, &paths, &modes) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> path(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> mode(modes);
    std::vector<std::pair<LONG, UINT32>> there;
    if (QueryDisplayConfig(QDC_ALL_PATHS, &paths, path.data(), &modes, mode.data(), nullptr) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    for (UINT32 i = 0; i < paths; ++i) {
        const std::pair<LONG, UINT32> one{path[i].targetInfo.adapterId.HighPart ^ static_cast<LONG>(path[i].targetInfo.adapterId.LowPart), path[i].targetInfo.id};
        if (path[i].targetInfo.targetAvailable && std::find(there.begin(), there.end(), one) == there.end()) {
            there.push_back(one);
        }
    }
    DISPLAYCONFIG_TOPOLOGY_ID now = {};
    if (there.size() < 2 || GetDisplayConfigBufferSizes(QDC_DATABASE_CURRENT, &paths, &modes) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    path.resize(paths);
    mode.resize(modes);
    if (QueryDisplayConfig(QDC_DATABASE_CURRENT, &paths, path.data(), &modes, mode.data(), &now) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < std::size(kTopologies); ++i) {
        if (kTopologies[i].first == now) {
            return i;
        }
    }
    return std::size(kTopologies);
}

std::vector<Row> display_more() {
    std::vector<Row> rows;
    if (g.bright) {
        rows.push_back(made(RowKind::slider, Text::sq_bright, L"", kBright, L'\xE706'));
        rows.back().level = static_cast<float>(*g.bright) / 100.0F;
        rows.back().step = 0.05F;
    }
    if (const auto now = screens_now()) {
        rows.push_back(made(RowKind::choice, Text::sq_screens, *now < std::size(kTopologies) ? std::wstring(t(kTopologies[*now].second)) : L"?", kScreens, L'\xEBC6'));
    }
    return rows;
}

// ---- sound ----

constexpr wchar_t kSchemes[] = L"AppEvents\\Schemes", kNoScheme[] = L".None", kUsualScheme[] = L".Default";

/// The sounds for events: every event has the file for each scheme beside the one in use, which is ".Current".
unsigned long set_sounds(bool on) {
    const wchar_t* scheme = on ? kUsualScheme : kNoScheme;
    if (const unsigned long code = set_user_text(kSchemes, nullptr, scheme); code != ERROR_SUCCESS) {
        return code;
    }
    const std::wstring apps = std::wstring(kSchemes) + L"\\Apps";
    const auto below = [](const std::wstring& key) {
        std::vector<std::wstring> names;
        wil::unique_hkey open;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &open) == ERROR_SUCCESS) {
            wchar_t name[256] = {};
            for (DWORD i = 0, length = 256; RegEnumKeyExW(open.get(), i, name, &length, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS; ++i, length = 256) {
                names.push_back(name);
            }
        }
        return names;
    };
    for (const std::wstring& app : below(apps)) {
        for (const std::wstring& event : below(apps + L"\\" + app)) {
            const std::wstring key = apps + L"\\" + app + L"\\" + event + L"\\";
            wchar_t file[MAX_PATH] = {};
            DWORD bytes = sizeof(file);
            if (on && RegGetValueW(HKEY_CURRENT_USER, (key + scheme).c_str(), nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, file, &bytes) != ERROR_SUCCESS) {
                file[0] = L'\0'; // no sound for this one in the scheme either
            }
            if (const unsigned long code = set_user_text(key + L".Current", nullptr, file); code != ERROR_SUCCESS) {
                return code;
            }
        }
    }
    return ERROR_SUCCESS;
}

std::vector<Row> sound_more() {
    std::vector<Row> rows;
    g.volumes = app_volumes();
    if (g.volumes.size() > 100) {
        g.volumes.resize(100);
    }
    if (!g.volumes.empty()) {
        rows.push_back(header(Text::sq_mixer));
    }
    for (std::size_t i = 0; i < g.volumes.size(); ++i) {
        rows.push_back(made(RowKind::slider, g.volumes[i].name, L"", kMixerFirst + static_cast<unsigned>(i), g.volumes[i].muted ? L'\xE74F' : L'\xE767'));
        rows.back().level = g.volumes[i].muted ? 0.0F : g.volumes[i].level;
    }
    rows.push_back(header(Text::sq_sound_more));
    rows.push_back(switched(Text::sq_sounds, user_text(kSchemes, nullptr).value_or(kUsualScheme) != kNoScheme, kSounds, L'\xE8D6', Text::sq_sounds_hint));
    return rows;
}

// ---- notifications ----

constexpr wchar_t kToasts[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings";

std::vector<std::wstring> subkeys(const std::wstring& key) {
    std::vector<std::wstring> out;
    wil::unique_hkey open;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &open) == ERROR_SUCCESS) {
        wchar_t name[512] = {};
        for (DWORD i = 0, length = 512; RegEnumKeyExW(open.get(), i, name, &length, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS; ++i, length = 512) {
            out.push_back(name);
        }
    }
    return out;
}

/// What the sender of notifications with this id is called: a program of the Start menu, or one that registered a
/// name. Empty for the many ids that lead nowhere any more.
std::wstring sender_name(const std::wstring& id) {
    std::wstring name;
    wil::com_ptr_nothrow<IShellItem> item;
    wil::unique_cotaskmem_string shown;
    if (SUCCEEDED(SHCreateItemFromParsingName((L"shell:AppsFolder\\" + id).c_str(), nullptr, IID_PPV_ARGS(&item))) && SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &shown))) {
        name = shown.get();
    } else {
        wchar_t text[256] = {}, plain[256] = {};
        DWORD bytes = sizeof(text);
        if (RegGetValueW(HKEY_CLASSES_ROOT, (L"AppUserModelId\\" + id).c_str(), L"DisplayName", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, text, &bytes) == ERROR_SUCCESS) {
            name = text[0] == L'@' && SUCCEEDED(SHLoadIndirectString(text, plain, 256, nullptr)) ? plain : text;
        }
    }
    return name;
}

/// The names take Windows a second when there are many: read off the window's thread.
void read_names(HWND main) {
    later(main, []() -> std::function<void(HWND)> {
        const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED);
        std::map<std::wstring, std::wstring> names;
        for (const std::wstring& id : subkeys(kToasts)) {
            names.emplace(id, sender_name(id));
        }
        return [names = std::move(names)](HWND) {
            g.names = names;
            g.names_read = true;
        };
    });
}

std::optional<std::filesystem::path> quiet_file() { // as apps/notify keeps it: the file is there, or not
    wchar_t local[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    return n == 0 || n >= MAX_PATH ? std::nullopt : std::optional(std::filesystem::path(local) / L"WinCpp" / L"notifications.quiet");
}

bool is_quiet() {
    const auto file = quiet_file();
    return file && GetFileAttributesW(file->c_str()) != INVALID_FILE_ATTRIBUTES;
}

unsigned long set_quiet(bool on) {
    const auto file = quiet_file();
    if (!file) {
        return ERROR_PATH_NOT_FOUND;
    }
    if (!on) {
        return DeleteFileW(file->c_str()) ? ERROR_SUCCESS : GetLastError();
    }
    std::error_code ec;
    std::filesystem::create_directories(file->parent_path(), ec);
    const wil::unique_hfile made(CreateFileW(file->c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    return made ? ERROR_SUCCESS : GetLastError();
}

std::vector<Row> notify_more() {
    std::vector<Row> rows = {{RowKind::header, L"WinCpp"}, switched(Text::nt_quiet, is_quiet(), kQuiet, L'\xE708', Text::sq_quiet_hint)};
    g.senders.clear();
    for (const std::wstring& id : subkeys(kToasts)) {
        if (const auto known = g.names.find(id); known != g.names.end() && !known->second.empty()) {
            g.senders.emplace_back(id, known->second);
        }
    }
    std::sort(g.senders.begin(), g.senders.end(), [](const auto& a, const auto& b) { return StrCmpLogicalW(a.second.c_str(), b.second.c_str()) < 0; });
    if (g.senders.size() > 200) {
        g.senders.resize(200);
    }
    if (!g.names_read || !g.senders.empty()) {
        rows.push_back(header(Text::sq_senders));
    }
    if (!g.names_read) {
        rows.push_back(fact(std::wstring(t(Text::set_measuring)), L""));
    }
    for (std::size_t i = 0; i < g.senders.size(); ++i) {
        rows.push_back(made(RowKind::toggle, g.senders[i].second, L"", kSenderFirst + static_cast<unsigned>(i), L'\xE71D'));
        rows.back().on = user_number((std::wstring(kToasts) + L"\\" + g.senders[i].first).c_str(), L"Enabled").value_or(1) != 0;
    }
    return rows;
}

// ---- storage: how much the user's own folders hold ----

constexpr std::pair<const GUID*, wchar_t> kFolders[] = {{&FOLDERID_Desktop, L'\xE8FC'}, {&FOLDERID_Documents, L'\xE8A5'}, {&FOLDERID_Downloads, L'\xE896'}, {&FOLDERID_Pictures, L'\xE8B9'}, {&FOLDERID_Music, L'\xE8D6'}, {&FOLDERID_Videos, L'\xE8B2'}};

std::uint64_t bytes_in(const std::wstring& folder, int depth, const std::stop_token& stop) {
    WIN32_FIND_DATAW found = {};
    std::uint64_t bytes = 0;
    const wil::unique_hfind find(FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH));
    if (!find || depth > 64) {
        return 0;
    }
    do {
        const std::wstring_view name = found.cFileName;
        if (name == L"." || name == L".." || (found.dwFileAttributes & (FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_OFFLINE)) != 0) {
            continue; // the last two: only in the cloud, nothing on this disk
        }
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 || (found.dwReserved0 & 0xF000FFFFU) == IO_REPARSE_TAG_CLOUD) { // no links; OneDrive's folders are none
                bytes += bytes_in(folder + L"\\" + found.cFileName, depth + 1, stop);
            }
        } else {
            bytes += (static_cast<std::uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
        }
    } while (!stop.stop_requested() && FindNextFileW(find.get(), &found));
    return bytes;
}

void count_folders(HWND main) {
    g.counter = {}; // the one before ends first
    g.folders.clear();
    for (const auto& [id, picture] : kFolders) {
        wil::com_ptr_nothrow<IShellItem> item;
        wil::unique_cotaskmem_string name, path;
        if (SUCCEEDED(SHGetKnownFolderItem(*id, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&item))) && SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) &&
            SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            g.folders.push_back({name.get(), path.get()});
        } else {
            g.folders.push_back({});
        }
    }
    std::vector<std::wstring> paths;
    for (const Folder& folder : g.folders) {
        paths.push_back(folder.path);
    }
    g.counter = std::jthread([main, paths = std::move(paths)](std::stop_token stop) {
        for (std::size_t i = 0; i < paths.size() && !stop.stop_requested(); ++i) {
            const std::uint64_t bytes = paths[i].empty() ? 0 : bytes_in(paths[i], 0, stop);
            if (stop.stop_requested()) {
                return;
            }
            const std::lock_guard guard(g.lock);
            g.finished.push_back([i, bytes](HWND) {
                if (i < g.folders.size()) {
                    g.folders[i].bytes = bytes;
                }
            });
            PostMessageW(main, kMoreDone, 0, 0);
        }
    });
}

std::vector<Row> storage_more(wchar_t point) {
    std::vector<Row> rows = {header(Text::sq_folders)};
    for (std::size_t i = 0; i < g.folders.size(); ++i) {
        if (const Folder& folder = g.folders[i]; !folder.path.empty()) {
            rows.push_back(made(RowKind::action, folder.name, L"", kFolderFirst + static_cast<unsigned>(i), kFolders[i].second));
            rows.back().hint = folder.bytes ? format_size(*folder.bytes, point) : std::wstring(t(Text::set_measuring));
            rows.back().verb = t(Text::set_do_open);
        }
    }
    return rows;
}

// ---- printers and devices ----

std::vector<Row> printers_more() {
    std::vector<Row> rows = {header(Text::sq_printers)};
    g.printers = printers();
    if (g.printers.size() > 90) {
        g.printers.resize(90);
    }
    for (std::size_t i = 0; i < g.printers.size(); ++i) {
        rows.push_back(made(RowKind::choice, g.printers[i].name, g.printers[i].chosen ? std::wstring(t(Text::sq_printer_default)) : L"", kPrinterFirst + static_cast<unsigned>(i), L'\xE749'));
        rows.back().combo = false; // a menu of deeds, not of values
    }
    if (g.printers.empty()) {
        rows.push_back(fact(std::wstring(t(Text::sq_no_printer)), L""));
    }
    rows.push_back(doing(Text::sq_add_printer, Text::set_do_add, kPrinterFirst + 99, L'\xE710'));
    rows.push_back(header(Text::sq_connected));
    for (const Plugged& one : plugged_in()) {
        rows.push_back(fact(one.name, one.kind));
    }
    return rows;
}

void printer_clicked(HWND main, unsigned id, POINT at) {
    const std::filesystem::path run = tool_file(kRunDll);
    if (id == kPrinterFirst + 99) {
        start(main, run, L"printui.dll,PrintUIEntry /il");
        return;
    }
    if (id - kPrinterFirst >= g.printers.size()) {
        return;
    }
    const Printer printer = g.printers[id - kPrinterFirst];
    enum : UINT { kUse = 1, kQueue, kPreferences, kProperties, kTestPage };
    const MenuLine lines[] = {{std::wstring(t(Text::sq_printer_use)), kUse, printer.chosen}, {}, {std::wstring(t(Text::sq_printer_queue)), kQueue}, {std::wstring(t(Text::sq_printer_preferences)), kPreferences},
        {std::wstring(t(Text::fm_m_properties)), kProperties}, {std::wstring(t(Text::sq_printer_test)), kTestPage}};
    const UINT picked = choose(main, lines, at.x, at.y);
    if (picked == kUse) {
        if (const unsigned long code = choose_printer(printer.name); code != ERROR_SUCCESS) {
            os_error(main, printer.name, code);
        }
    } else if (picked != 0 && printer.name.find(L'"') == std::wstring::npos) {
        start(main, run, std::wstring(L"printui.dll,PrintUIEntry ") + (picked == kQueue ? L"/o" : picked == kPreferences ? L"/e" : picked == kProperties ? L"/p" : L"/k") + L" /n \"" + printer.name + L"\"");
    }
}

// ---- personalization ----

struct Named {
    COLORREF colour;
    Text name;
};
constexpr Named kAccents[] = {{RGB(0, 120, 215), Text::sq_blue}, {RGB(3, 131, 135), Text::sq_turquoise}, {RGB(16, 137, 62), Text::sq_green}, {RGB(255, 185, 0), Text::sq_yellow}, {RGB(218, 59, 1), Text::sq_orange}, {RGB(232, 17, 35), Text::sq_red},
    {RGB(227, 0, 140), Text::sq_pink}, {RGB(116, 77, 169), Text::sq_purple}, {RGB(105, 121, 126), Text::sq_grey}};
constexpr wchar_t kDwm[] = L"Software\\Microsoft\\Windows\\DWM", kAccentKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";

COLORREF accent_now() {
    return user_number(kDwm, L"AccentColor").value_or(RGB(0, 120, 215)) & 0xFFFFFFU; // kept as a COLORREF with a full alpha
}

unsigned long set_accent(COLORREF colour) {
    const std::uint8_t red = GetRValue(colour), green = GetGValue(colour), blue = GetBValue(colour);
    const auto tones = accent_tones(red, green, blue);
    const LSTATUS written = RegSetKeyValueW(HKEY_CURRENT_USER, kAccentKey, L"AccentPalette", REG_BINARY, tones.data(), static_cast<DWORD>(tones.size()));
    if (written != ERROR_SUCCESS) {
        return static_cast<unsigned long>(written);
    }
    const std::uint32_t own = 0xFF000000U | colour, dark = 0xFF000000U | RGB(tones[16], tones[17], tones[18]);
    const std::uint32_t frame = 0xC4000000U | (static_cast<std::uint32_t>(red) << 16) | (static_cast<std::uint32_t>(green) << 8) | blue; // this one the other way round
    for (const auto& [key, name, value] : {std::tuple{L"Control Panel\\Desktop", L"AutoColorization", 0U}, {kAccentKey, L"AccentColorMenu", own}, {kAccentKey, L"StartColorMenu", dark}, {kDwm, L"ColorizationColor", frame},
             {kDwm, L"ColorizationAfterglow", frame}, {kDwm, L"AccentColor", own}}) {
        if (const unsigned long code = set_user_number(key, name, value); code != ERROR_SUCCESS) {
            return code;
        }
    }
    return ERROR_SUCCESS;
}

void accent_clicked(HWND main, POINT at) {
    std::vector<std::wstring> names;
    std::optional<std::size_t> current;
    const COLORREF now = accent_now();
    for (const Named& one : kAccents) {
        if (one.colour == now) {
            current = names.size();
        }
        names.emplace_back(t(one.name));
    }
    names.emplace_back(t(Text::sq_colour_other));
    const auto picked = pick(main, names, current, at.x, at.y);
    if (!picked || picked == current) {
        return;
    }
    COLORREF colour = now;
    if (*picked < std::size(kAccents)) {
        colour = kAccents[*picked].colour;
    } else {
        static COLORREF mixed[16] = {}; // the box remembers them while the window is open
        CHOOSECOLORW box = {sizeof(box)};
        box.hwndOwner = main;
        box.rgbResult = now;
        box.lpCustColors = mixed;
        box.Flags = CC_RGBINIT | CC_FULLOPEN | CC_ANYCOLOR;
        if (!ChooseColorW(&box)) {
            return;
        }
        colour = box.rgbResult;
    }
    if (const unsigned long code = set_accent(colour); code != ERROR_SUCCESS) {
        os_error(main, t(Text::sq_accent), code);
    }
}

std::optional<std::filesystem::path> ask_picture(HWND main) {
    return open_file(main, std::wstring(t(Text::sq_pictures)) + L"|*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.tif;*.tiff;*.webp|");
}

std::vector<Row> personalization_more() {
    std::vector<Row> rows = {header(Text::sq_back_group)};
    wchar_t picture[MAX_PATH] = {};
    (void)SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, picture, 0);
    rows.push_back(made(RowKind::action, Text::sq_picture, L"", kPicture, L'\xE8B9'));
    rows.back().hint = picture[0] != L'\0' ? PathFindFileNameW(picture) : std::wstring(t(Text::sq_none));
    rows.back().verb = t(Text::sq_do_choose);
    rows.push_back(header(Text::sq_colour_group));
    const COLORREF now = accent_now();
    wchar_t code[16] = {};
    swprintf_s(code, L"#%02X%02X%02X", GetRValue(now), GetGValue(now), GetBValue(now));
    const auto known = std::find_if(std::begin(kAccents), std::end(kAccents), [now](const Named& one) { return one.colour == now; });
    rows.push_back(made(RowKind::choice, Text::sq_accent, known != std::end(kAccents) ? std::wstring(t(known->name)) : code, kAccent, L'\xE790', Text::sq_accent_hint));
    rows.back().swatch = now;
    rows.push_back(header(Text::sq_lock_group));
    rows.push_back(doing(Text::sq_lock_picture, Text::sq_do_choose, kLockPicture, L'\xE72E'));
    return rows;
}

void lock_picture_clicked(HWND main) {
    const auto file = ask_picture(main);
    if (!file) {
        return;
    }
    later(main, [path = file->native()]() -> std::function<void(HWND)> {
        const auto com = wil::CoInitializeEx_failfast(COINIT_MULTITHREADED);
        unsigned long code = ERROR_SUCCESS;
        try { // C++/WinRT reports with exceptions
            const auto picture = winrt::Windows::Storage::StorageFile::GetFileFromPathAsync(path).get();
            winrt::Windows::System::UserProfile::LockScreen::SetImageFileAsync(picture).get();
        } catch (const winrt::hresult_error& e) {
            code = static_cast<unsigned long>(static_cast<std::int32_t>(e.code()));
        }
        return [code](HWND window) {
            if (code != ERROR_SUCCESS) {
                os_error(window, t(Text::sq_lock_picture), code);
            }
        };
    });
}

// ---- default apps ----

struct Kind {
    const wchar_t* what; // ".ext", or a link's scheme
    const wchar_t* plain;
    std::optional<Text> name;
    wchar_t picture;
};
constexpr Kind kKinds[] = {{L"http", nullptr, Text::sq_web, L'\xE774'}, {L"mailto", nullptr, Text::sq_mail, L'\xE715'}, {L".html", L"HTML", {}, L'\xE943'}, {L".pdf", L"PDF", {}, L'\xE8A5'}, {L".txt", L"TXT", {}, L'\xE8A5'}, {L".docx", L"DOCX", {}, L'\xE8A5'},
    {L".jpg", L"JPG", {}, L'\xE8B9'}, {L".png", L"PNG", {}, L'\xE8B9'}, {L".gif", L"GIF", {}, L'\xE8B9'}, {L".mp3", L"MP3", {}, L'\xE8D6'}, {L".flac", L"FLAC", {}, L'\xE8D6'}, {L".mp4", L"MP4", {}, L'\xE8B2'}, {L".mkv", L"MKV", {}, L'\xE8B2'}, {L".zip", L"ZIP", {}, L'\xE7B8'}, {L".7z", L"7Z", {}, L'\xE7B8'}};

std::vector<Row> defaults_more() {
    std::vector<Row> rows = {header(Text::sq_kinds)};
    for (std::size_t i = 0; i < std::size(kKinds); ++i) {
        wchar_t name[256] = {};
        DWORD length = 256;
        const bool known = SUCCEEDED(AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN | (kKinds[i].what[0] != L'.' ? ASSOCF_IS_PROTOCOL : 0), ASSOCSTR_FRIENDLYAPPNAME, kKinds[i].what, nullptr, name, &length));
        rows.push_back(made(RowKind::choice, kKinds[i].name ? std::wstring(t(*kKinds[i].name)) : std::wstring(kKinds[i].plain), known && name[0] != L'\0' ? name : std::wstring(t(Text::set_not_set)), kKindFirst + static_cast<unsigned>(i), kKinds[i].picture));
        rows.back().combo = false; // Windows' own list opens: only it may change what opens a kind of file
    }
    return rows;
}

// ---- accounts ----

std::wstring rights_of(const Person& one) {
    return std::wstring(t(one.disabled ? Text::sq_disabled : one.admin ? Text::sq_admin : Text::sq_standard));
}

std::vector<Row> accounts_more() {
    std::vector<Row> rows = {header(Text::sq_you)};
    const std::vector<Person> all = people();
    std::vector<Row> others;
    for (const Person& one : all) {
        if (one.self) {
            if (!one.name.empty()) {
                rows.push_back(fact(std::wstring(t(Text::re_col_name)), one.name));
            }
            rows.push_back(fact(std::wstring(t(Text::sq_login)), one.login));
            rows.push_back(fact(std::wstring(t(Text::sq_rights)), rights_of(one)));
        } else {
            others.push_back(fact(one.name.empty() ? one.login : one.name + L" (" + one.login + L")", rights_of(one)));
        }
    }
    const std::wstring address = microsoft_account();
    rows.push_back(fact(std::wstring(t(Text::sq_microsoft)), address.empty() ? std::wstring(t(Text::sq_none)) : address));
    rows.push_back(doing(Text::sq_home_folder, Text::set_do_open, kHomeFolder, L'\xE8B7'));
    rows.push_back(header(Text::sq_signin));
    rows.push_back(doing(Text::sq_lock_now, Text::sq_do_lock, kLock, L'\xE72E'));
    rows.push_back(header(Text::sq_others));
    if (others.empty()) {
        others.push_back(fact(std::wstring(t(Text::sq_none)), L""));
    }
    rows.insert(rows.end(), std::make_move_iterator(others.begin()), std::make_move_iterator(others.end()));
    return rows;
}

// ---- gaming ----

constexpr wchar_t kDirectX[] = L"Software\\Microsoft\\DirectX\\UserGpuPreferences", kPreference[] = L"GpuPreference";
constexpr Text kCards[] = {Text::sq_card_windows, Text::sq_card_saving, Text::sq_card_fast};

std::vector<Row> gaming_more() {
    std::vector<Row> rows;
    if (const auto on = graphics_queue()) {
        rows.push_back(header(Text::sq_gfx_group));
        rows.push_back(switched(Text::sq_graphics_queue, *on, kGraphicsQueue, L'\xE964', Text::sq_graphics_queue_hint));
    }
    rows.push_back(header(Text::sq_card_group));
    g.games.clear();
    wil::unique_hkey key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kDirectX, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        wchar_t name[1024] = {};
        for (DWORD i = 0, length = 1024; RegEnumValueW(key.get(), i, name, &length, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS && g.games.size() < 190; ++i, length = 1024) {
            if (std::wstring value = user_text(kDirectX, name).value_or(L""); part_of(value, kPreference)) { // Windows keeps notes on other games here too
                g.games.emplace_back(name, std::move(value));
            }
        }
    }
    std::sort(g.games.begin(), g.games.end(), [](const auto& a, const auto& b) { return StrCmpLogicalW(PathFindFileNameW(a.first.c_str()), PathFindFileNameW(b.first.c_str())) < 0; });
    for (std::size_t i = 0; i < g.games.size(); ++i) {
        const auto which = std::wcstoul(part_of(g.games[i].second, kPreference)->c_str(), nullptr, 10);
        rows.push_back(made(RowKind::choice, std::wstring(PathFindFileNameW(g.games[i].first.c_str())), std::wstring(t(kCards[which < 3 ? which : 0])), kGameFirst + static_cast<unsigned>(i), L'\xE7FC'));
        rows.back().hint = g.games[i].first;
    }
    rows.push_back(doing(Text::sq_add_program, Text::set_do_add, kAddGame, L'\xE710', Text::sq_add_program_hint));
    return rows;
}

unsigned long set_card(const std::wstring& program, const std::wstring& settings, std::optional<int> which) {
    const std::wstring now = with_part(settings, kPreference, which ? std::to_wstring(*which) : L"");
    return now.empty() ? static_cast<unsigned long>(RegDeleteKeyValueW(HKEY_CURRENT_USER, kDirectX, program.c_str())) : set_user_text(kDirectX, program.c_str(), now);
}

void game_clicked(HWND main, std::size_t index, POINT at) {
    if (index >= g.games.size()) {
        return;
    }
    const auto [program, settings] = g.games[index];
    std::vector<std::wstring> names;
    for (const Text card : kCards) {
        names.emplace_back(t(card));
    }
    names.emplace_back(t(Text::sq_card_remove));
    const auto picked = pick(main, names, static_cast<std::size_t>(std::wcstoul(part_of(settings, kPreference)->c_str(), nullptr, 10)), at.x, at.y);
    if (!picked) {
        return;
    }
    if (const unsigned long code = set_card(program, settings, *picked < std::size(kCards) ? std::optional(static_cast<int>(*picked)) : std::nullopt); code != ERROR_SUCCESS) {
        os_error(main, program, code);
    }
}

// ---- privacy ----

struct Permission {
    const wchar_t* what; // Windows' name for it
    Text name;
    wchar_t picture;
    bool desktop = false; // of the programs from outside the Store
};
constexpr wchar_t kConsent[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\";
constexpr Permission kPermissions[] = {{L"location", Text::sq_c_location, L'\xE81D'}, {L"webcam", Text::sq_c_camera, L'\xE722'}, {L"microphone", Text::sq_c_microphone, L'\xE720'}, {L"location", Text::sq_d_location, L'\xE81D', true},
    {L"webcam", Text::sq_d_camera, L'\xE722', true}, {L"microphone", Text::sq_d_microphone, L'\xE720', true}, {L"userNotificationListener", Text::sq_c_notifications, L'\xEA8F'}, {L"userAccountInformation", Text::sq_c_account, L'\xE77B'},
    {L"contacts", Text::sq_c_contacts, L'\xE779'}, {L"appointments", Text::sq_c_calendar, L'\xE787'}, {L"phoneCall", Text::sq_c_calls, L'\xE717'}, {L"phoneCallHistory", Text::sq_c_call_history, L'\xE81C'}, {L"email", Text::sq_c_email, L'\xE715'},
    {L"chat", Text::sq_c_messages, L'\xE8BD'}, {L"userDataTasks", Text::sq_c_tasks, L'\xE9D5'}, {L"radios", Text::sq_c_radios, L'\xE701'}, {L"appDiagnostics", Text::sq_c_diagnostics, L'\xE9D9'}, {L"documentsLibrary", Text::sq_c_documents, L'\xE8A5'},
    {L"downloadsFolder", Text::sq_c_downloads, L'\xE896'}, {L"picturesLibrary", Text::sq_c_pictures, L'\xE8B9'}, {L"videosLibrary", Text::sq_c_videos, L'\xE8B2'}, {L"musicLibrary", Text::sq_c_music, L'\xE8D6'}, {L"broadFileSystemAccess", Text::sq_c_files, L'\xE8B7'},
    {L"graphicsCaptureProgrammatic", Text::sq_c_screenshots, L'\xE7C5'}};

std::wstring permission_key(const Permission& one) {
    return std::wstring(kConsent) + one.what + (one.desktop ? L"\\NonPackaged" : L"");
}

/// "cam.exe, 26/12/2026 14:03": who used it last; empty when Windows has no record.
std::wstring last_use(const std::wstring& key) {
    std::uint64_t newest = 0;
    std::wstring who;
    for (const std::wstring& app : subkeys(key)) {
        std::uint64_t begun = 0;
        DWORD bytes = sizeof(begun);
        if (RegGetValueW(HKEY_CURRENT_USER, (key + L"\\" + app).c_str(), L"LastUsedTimeStart", RRF_RT_REG_QWORD, nullptr, &begun, &bytes) == ERROR_SUCCESS && begun > newest) {
            newest = begun;
            who = name_of_use(app);
        }
    }
    if (newest == 0) {
        return {};
    }
    const FILETIME at = {static_cast<DWORD>(newest), static_cast<DWORD>(newest >> 32)};
    SYSTEMTIME utc = {}, local = {};
    wchar_t date[64] = {}, time[64] = {};
    if (!FileTimeToSystemTime(&at, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) || GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr) == 0 ||
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, time, 64) == 0) {
        return who;
    }
    return who + L", " + date + L" " + time;
}

std::vector<Row> privacy_more() {
    std::vector<Row> rows = {header(Text::sq_permissions)};
    for (std::size_t i = 0; i < std::size(kPermissions); ++i) {
        const Permission& one = kPermissions[i];
        const std::wstring key = permission_key(one);
        const auto stored = user_text(key, L"Value");
        if (!stored) {
            continue; // this Windows does not know it, or never asked for it
        }
        wchar_t all[16] = {};
        DWORD bytes = sizeof(all);
        const bool closed = RegGetValueW(HKEY_LOCAL_MACHINE, (std::wstring(kConsent) + one.what).c_str(), L"Value", RRF_RT_REG_SZ, nullptr, all, &bytes) == ERROR_SUCCESS && iequals(all, L"Deny"); // for the whole PC
        const bool above = one.desktop && iequals(user_text(std::wstring(kConsent) + one.what, L"Value").value_or(L""), L"Deny");
        rows.push_back(switched(one.name, !closed && !above && !iequals(*stored, L"Deny"), kPermissionFirst + static_cast<unsigned>(i), one.picture));
        rows.back().enabled = !closed && !above;
        if (i < 6) {
            if (const std::wstring used = last_use(key); !used.empty()) {
                rows.back().hint = tf<Text::sq_used>(used);
            }
        }
    }
    return rows;
}

// ---- network ----

std::vector<Row> network_more() {
    std::vector<Row> rows = {header(Text::set_network)}; // over the adapters: what is changed more often
    if (const auto place = network_place()) {
        rows.push_back(made(RowKind::choice, Text::sq_place, place->domain ? L"?" : std::wstring(t(place->is_private ? Text::sq_private : Text::sq_public)), kPlaces, L'\xE80F', Text::sq_place_hint));
        rows.back().enabled = !place->domain;
        rows.back().hint = place->name + L" \xB7 " + rows.back().hint; // a PC can be in several
    }
    if (const auto adapter = main_adapter()) {
        const auto known = name_servers_index(adapter->servers);
        rows.push_back(made(RowKind::choice, Text::sq_servers, !known ? adapter->servers : *known == 0 ? std::wstring(t(Text::sq_automatic)) : name_servers()[*known].name, kServers, L'\xE968', Text::sq_servers_hint));
        rows.back().hint = adapter->name + L" \xB7 " + rows.back().hint;
    }
    rows.push_back(doing(Text::sq_forget_names, Text::sq_do_clear, kForgetNames, L'\xE74D', Text::sq_forget_names_hint));
    return rows;
}

// ---- Windows Update ----

std::wstring hour_text(int hour) {
    const SYSTEMTIME at = {2026, 1, 0, 1, static_cast<WORD>(hour)};
    wchar_t text[32] = {};
    return GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &at, nullptr, text, 32) != 0 ? text : std::to_wstring(hour) + L":00";
}

std::vector<Row> update_more() {
    std::vector<Row> rows = {header(Text::sq_more)};
    const std::wstring until = updates_paused();
    rows.push_back(made(RowKind::choice, Text::sq_pause, until.empty() ? std::wstring(t(Text::set_wifi_off)) : tf<Text::sq_until>(until), kPause, L'\xE769'));
    rows.push_back(switched(Text::sq_newest, newest_updates().value_or(false), kNewest, L'\xE945', Text::sq_newest_hint));
    const int hours = active_hours();
    rows.push_back(made(RowKind::choice, Text::sq_hours, hour_text(hours / 100) + L" \x2013 " + hour_text(hours % 100), kHours, L'\xE823', Text::sq_hours_hint));
    rows.back().combo = false;
    rows.push_back(header(Text::sq_history));
    if (!g.history) {
        rows.push_back(fact(std::wstring(t(Text::set_measuring)), L""));
    } else if (g.history->empty()) {
        rows.push_back(fact(std::wstring(t(Text::sq_none)), L""));
    } else {
        for (const PastUpdate& one : *g.history) {
            std::wstring note = one.date;
            if (one.times > 1) {
                note += L" \xB7 " + tf<Text::sq_upd_times>(std::to_wstring(one.times));
            }
            if (!one.ok) {
                note += L" \xB7 " + std::wstring(t(Text::sq_not_installed));
            }
            rows.push_back(fact(one.title, note));
        }
    }
    return rows;
}

void hours_clicked(HWND main) {
    const int now = active_hours();
    std::vector<std::wstring> all;
    for (int hour = 0; hour < 24; ++hour) {
        all.push_back(hour_text(hour));
    }
    Field fields[2];
    for (Field& field : fields) {
        field.kind = Field::Kind::choice;
        field.options = all;
    }
    fields[0].label = t(Text::sq_from);
    fields[0].chosen = static_cast<std::size_t>(now / 100);
    fields[1].label = t(Text::sq_to);
    fields[1].chosen = static_cast<std::size_t>(now % 100);
    if (!form(main, t(Text::sq_hours), fields)) {
        return;
    }
    const int from = static_cast<int>(fields[0].chosen), to = static_cast<int>(fields[1].chosen);
    if (!valid_active_hours(from, to)) {
        info(main, t(Text::sq_hours_bad));
    } else if (from * 100 + to != now) {
        machine_later(main, {Machine::active_hours, from * 100 + to}, Text::sq_hours);
    }
}

// ---- about ----

std::wstring machine_words(const wchar_t* key, const wchar_t* name) {
    wchar_t text[256] = {};
    DWORD bytes = sizeof(text);
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, text, &bytes) == ERROR_SUCCESS ? text : L"";
}

std::vector<Row> about_more() {
    std::vector<Row> rows = {header(Text::set_about)};
    const auto add = [&rows](Text name, std::wstring value) {
        if (!value.empty()) {
            rows.push_back(fact(std::wstring(t(name)), std::move(value)));
        }
    };
    std::vector<std::wstring> cards;
    DISPLAY_DEVICEW device = {sizeof(device)};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i) {
        if ((device.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) == 0 && std::find(cards.begin(), cards.end(), device.DeviceString) == cards.end()) {
            cards.emplace_back(device.DeviceString);
            add(Text::sq_card, device.DeviceString);
        }
    }
    constexpr const wchar_t* kBios = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    const std::wstring maker = machine_words(kBios, L"BaseBoardManufacturer"), board = machine_words(kBios, L"BaseBoardProduct"), bios = machine_words(kBios, L"BIOSVersion"), dated = machine_words(kBios, L"BIOSReleaseDate");
    add(Text::sq_board, maker + (maker.empty() || board.empty() ? L"" : L" ") + board);
    add(Text::sq_bios, bios + (dated.empty() ? L"" : L" (" + dated + L")"));
    DWORD installed = 0, bytes = sizeof(installed);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"InstallDate", RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, &installed, &bytes) == ERROR_SUCCESS && installed != 0) {
        const std::uint64_t ticks = (static_cast<std::uint64_t>(installed) + 11644473600ULL) * 10'000'000ULL; // seconds since 1970 to Windows' own count
        const FILETIME at = {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
        SYSTEMTIME utc = {}, local = {};
        wchar_t date[64] = {};
        if (FileTimeToSystemTime(&at, &utc) && SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) && GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr) != 0) {
            add(Text::sq_installed, date);
        }
    }
    Span up = span_of(GetTickCount64() / 1000);
    if (up.days == 1) {
        up = {0, up.hours + 24, up.minutes}; // "1 days" is not a word
    }
    add(Text::sq_uptime, (up.days != 0 ? tf<Text::sq_days>(up.days) + L" " : L"") + tf<Text::set_hours>(up.hours) + L" " + tf<Text::set_minutes>(up.minutes));
    rows.push_back(doing(Text::sq_rename, Text::sq_do_rename, kRename, L'\xE8AC'));
    rows.push_back(doing(Text::sq_copy, Text::fm_m_copy, kCopy, L'\xE8C8'));
    return rows;
}

void rename_clicked(HWND main) {
    wchar_t now[256] = {};
    DWORD length = 256;
    (void)GetComputerNameExW(ComputerNamePhysicalDnsHostname, now, &length);
    const auto name = prompt(main, t(Text::sq_rename_ask), now);
    if (!name || *name == now) {
        return;
    }
    if (!valid_pc_name(*name)) {
        info(main, t(Text::sq_rename_ask));
        return;
    }
    machine_later(main, {Machine::pc_name, 0, *name}, Text::sq_rename, true);
}

void copy_facts(HWND main) {
    std::wstring all;
    for (const auto& [name, value] : about_facts(L'.')) {
        all += value + L"\r\n";
    }
    for (const Row& row : about_more()) {
        if (row.kind == RowKind::info) {
            all += row.label + L": " + row.value + L"\r\n";
        }
    }
    const std::size_t bytes = (all.size() + 1) * sizeof(wchar_t);
    wil::unique_hglobal memory(GlobalAlloc(GMEM_MOVEABLE, bytes));
    void* to = memory ? GlobalLock(memory.get()) : nullptr;
    if (to == nullptr) {
        return;
    }
    memcpy(to, all.c_str(), bytes);
    GlobalUnlock(memory.get());
    if (OpenClipboard(main)) {
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, memory.get()) != nullptr) {
            (void)memory.release(); // the clipboard's now
        }
        CloseClipboard();
    }
}

/// The rows a page has from its own functions here.
std::vector<Row> own_rows(Page page, wchar_t point) {
    switch (page) {
    case Page::display: return display_more();
    case Page::sound: return sound_more();
    case Page::notify: return notify_more();
    case Page::power: {
        std::vector<Row> rows;
        if (const auto on = fast_startup()) {
            rows = {header(Text::set_power_title), switched(Text::sq_fast_start, *on, kFastStart, L'\xE945', Text::sq_fast_start_hint)};
        }
        return rows;
    }
    case Page::storage: return storage_more(point);
    case Page::recovery: return {header(Text::set_recovery), doing(Text::sq_recovery_menu, Text::tb_start_restart, kRecovery, L'\xE777', Text::sq_recovery_menu_hint)};
    case Page::keyboard: {
        std::vector<Row> rows = {header(Text::set_keyboard), made(RowKind::choice, Text::set_tl_languages, L"", kLanguages, L'\xF2B7')};
        rows.back().combo = false; // it leads to another page
        return rows;
    }
    case Page::printers: return printers_more();
    case Page::personalization: return personalization_more();
    case Page::defaults: return defaults_more();
    case Page::accounts: return accounts_more();
    case Page::gaming: return gaming_more();
    case Page::privacy: return privacy_more();
    case Page::network: return network_more();
    case Page::update: return update_more();
    case Page::about: return about_more();
    default: return {};
    }
}

/// Which pages show their own rows before those of the table: the lists they are about.
bool own_first(Page page) noexcept {
    return page == Page::display || page == Page::printers || page == Page::accounts || page == Page::recovery || page == Page::about || page == Page::personalization || page == Page::sound || page == Page::storage || page == Page::network;
}

void own_clicked(HWND main, unsigned id, POINT at) {
    const auto failed = [main](Text what, unsigned long code) {
        if (code != ERROR_SUCCESS) {
            os_error(main, t(what), code);
        }
    };
    switch (id) {
    case kScreens: {
        std::vector<std::wstring> names;
        for (const auto& [topology, name] : kTopologies) {
            names.emplace_back(t(name));
        }
        const auto now = screens_now();
        if (const auto picked = pick(main, names, now, at.x, at.y); picked && picked != now) {
            failed(Text::sq_screens, static_cast<unsigned long>(SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | kTopologies[*picked].first)));
        }
        break;
    }
    case kSounds: failed(Text::sq_sounds, set_sounds(user_text(kSchemes, nullptr).value_or(kUsualScheme) == kNoScheme)); break;
    case kQuiet: failed(Text::nt_quiet, set_quiet(!is_quiet())); break;
    case kFastStart: machine_later(main, {Machine::fast_startup, fast_startup().value_or(false) ? 0 : 1}, Text::sq_fast_start); break;
    case kPicture:
        if (const auto file = ask_picture(main)) {
            std::wstring path = file->native();
            failed(Text::sq_picture, SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, path.data(), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) ? ERROR_SUCCESS : GetLastError());
        }
        break;
    case kAccent: accent_clicked(main, at); break;
    case kLockPicture: lock_picture_clicked(main); break;
    case kGraphicsQueue: machine_later(main, {Machine::graphics_queue, graphics_queue().value_or(false) ? 0 : 1}, Text::sq_graphics_queue, true); break;
    case kAddGame:
        if (const auto file = open_file(main, std::wstring(t(Text::sq_programs)) + L"|*.exe|")) {
            failed(Text::sq_add_program, set_card(file->native(), user_text(kDirectX, file->c_str()).value_or(L""), 2));
        }
        break;
    case kPlaces:
        if (const auto place = network_place()) {
            const std::vector<std::wstring> names = {std::wstring(t(Text::sq_public)), std::wstring(t(Text::sq_private))};
            const std::size_t now = place->is_private ? 1 : 0;
            if (const auto picked = pick(main, names, now, at.x, at.y); picked && *picked != now) {
                machine_later(main, {Machine::private_network, static_cast<int>(*picked), place->id}, Text::sq_place);
            }
        }
        break;
    case kServers:
        if (const auto adapter = main_adapter()) {
            std::vector<std::wstring> names;
            for (const NameServers& one : name_servers()) {
                names.emplace_back(one.name[0] != L'\0' ? std::wstring(one.name) + L" (" + std::wstring(one.ipv4).substr(0, std::wstring_view(one.ipv4).find(L',')) + L")" : std::wstring(t(Text::sq_automatic)));
            }
            const auto now = name_servers_index(adapter->servers);
            if (const auto picked = pick(main, names, now, at.x, at.y); picked && picked != now) {
                machine_later(main, {Machine::name_servers, static_cast<int>(*picked), adapter->id}, Text::sq_servers);
            }
        }
        break;
    case kForgetNames:
        if (const auto run = run_and_wait(tool_file(L"ipconfig.exe"), L"/flushdns"); !run || run.value() != 0) {
            info(main, t(Text::set_tl_failed));
        } else {
            info(main, t(Text::sq_forgotten));
        }
        break;
    case kNewest: machine_later(main, {Machine::newest_updates, newest_updates().value_or(false) ? 0 : 1}, Text::sq_newest); break;
    case kPause: {
        std::vector<std::wstring> names = {std::wstring(t(Text::set_wifi_off))};
        for (int days = 7; days <= kLongestPause; days += 7) {
            names.push_back(tf<Text::sq_days>(days));
        }
        if (const auto picked = pick(main, names, updates_paused().empty() ? std::optional<std::size_t>(0) : std::nullopt, at.x, at.y)) {
            machine_later(main, {Machine::pause_updates, static_cast<int>(*picked) * 7}, Text::sq_pause);
        }
        break;
    }
    case kHours: hours_clicked(main); break;
    case kRecovery:
        if (confirm(main, t(Text::sq_recovery_ask))) {
            machine_later(main, {Machine::recovery_menu}, Text::sq_recovery_menu);
        }
        break;
    case kRename: rename_clicked(main); break;
    case kCopy: copy_facts(main); break;
    case kHomeFolder: {
        wil::unique_cotaskmem_string folder;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, KF_FLAG_DEFAULT, nullptr, &folder))) {
            ShellExecuteW(main, L"open", folder.get(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        break;
    }
    case kLock: LockWorkStation(); break;
    default: break;
    }
}

} // namespace

std::vector<Row> more_rows(Page page, wchar_t point) {
    if (page == Page::extensions) {
        return extension_rows(kExtensionFirst);
    }
    std::vector<Row> own = own_rows(page, point), quick = quick_rows(page, kQuickFirst);
    std::vector<Row> rows = own_first(page) ? with_groups(std::move(own), std::move(quick)) : with_groups(std::move(quick), std::move(own));
    return with_groups(std::move(rows), tool_rows(page));
}

void more_opened(HWND main, Page page) {
    if (page != Page::storage) {
        g.counter.request_stop(); // nobody waits for the sizes any more
    } else {
        count_folders(main);
    }
    if (page == Page::notify) {
        read_names(main);
    }
    if (page == Page::display && !std::exchange(g.bright_started, true)) {
        panel::bright::start(main, kMoreBright);
    }
    if (page == Page::update && !g.history) {
        later(main, []() -> std::function<void(HWND)> { return [found = fold_updates(past_updates(80), 25)](HWND) { g.history = found; }; });
    }
}

std::optional<Page> more_link(unsigned id) noexcept {
    return id == kLanguages ? std::optional(Page::time) : std::nullopt;
}

void more_install(HWND main, const std::string& id) {
    extension_get(main, to_wide(id), later);
}

void more_clicked(HWND main, Page page, unsigned id, POINT at) {
    const auto failed = [main](std::wstring_view what, unsigned long code) {
        if (code != ERROR_SUCCESS) {
            os_error(main, what, code);
        }
    };
    if (id >= kExtensionFirst && id < kExtensionFirst + kExtensionIds) {
        if (page == Page::extensions) {
            extension_clicked(main, id - kExtensionFirst, later);
        }
    } else if (id < kQuickFirst + quick_count()) {
        failed(quick_name(id - kQuickFirst), quick_clicked(id - kQuickFirst, main, at.x, at.y));
    } else if (id >= kToolFirst && id < kToolFirst + std::size(kTools)) {
        const Tool& tool = kTools[id - kToolFirst];
        if (const std::filesystem::path file = tool_file(tool.file); !file.empty()) {
            start(main, file, tool.arguments);
        }
    } else if (id >= kOwnFirst && id < kClickedLast) {
        own_clicked(main, id, at);
    } else if (id >= kSenderFirst && id < kSenderFirst + g.senders.size() && page == Page::notify) {
        const auto& [sender, name] = g.senders[id - kSenderFirst];
        const std::wstring key = std::wstring(kToasts) + L"\\" + sender;
        failed(name, set_user_number(key.c_str(), L"Enabled", user_number(key.c_str(), L"Enabled").value_or(1) != 0 ? 0 : 1));
    } else if (id >= kPrinterFirst && id < kPermissionFirst && page == Page::printers) {
        printer_clicked(main, id, at);
    } else if (id >= kPermissionFirst && id < kPermissionFirst + std::size(kPermissions)) {
        const Permission& one = kPermissions[id - kPermissionFirst];
        const std::wstring key = permission_key(one);
        const bool on = !iequals(user_text(key, L"Value").value_or(L"Allow"), L"Deny");
        failed(t(one.name), set_user_text(key, L"Value", on ? L"Deny" : L"Allow"));
    } else if (id >= kGameFirst && id < kKindFirst && page == Page::gaming) {
        game_clicked(main, id - kGameFirst, at);
    } else if (id >= kKindFirst && id < kKindFirst + std::size(kKinds)) {
        const Kind& kind = kKinds[id - kKindFirst];
        OPENASINFO ask = {kind.what, nullptr, static_cast<OPEN_AS_INFO_FLAGS>(OAIF_ALLOW_REGISTRATION | OAIF_REGISTER_EXT | OAIF_FORCE_REGISTRATION | (kind.what[0] != L'.' ? OAIF_URL_PROTOCOL : 0))};
        const HRESULT hr = SHOpenWithDialog(main, &ask);
        failed(kind.what, hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) || SUCCEEDED(hr) ? ERROR_SUCCESS : static_cast<unsigned long>(hr));
    } else if (id >= kFolderFirst && id < kFolderFirst + g.folders.size() && page == Page::storage) {
        ShellExecuteW(main, L"open", g.folders[id - kFolderFirst].path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void more_slid(Page page, unsigned id, float level) {
    if (id < kQuickFirst + quick_count()) {
        (void)quick_slid(id - kQuickFirst, level);
    } else if (id == kBright && g.bright) {
        g.bright = static_cast<int>(level * 100.0F + 0.5F);
        panel::bright::set(*g.bright);
    } else if (id >= kMixerFirst && id < kMixerFirst + g.volumes.size() && page == Page::sound) {
        (void)set_app_volume(g.volumes[id - kMixerFirst].id, level);
    }
}

void more_done(HWND main, UINT message, WPARAM wp, LPARAM lp) {
    if (message == kMoreBright) {
        g.bright = lp != 0 ? std::optional<int>(static_cast<int>(wp)) : std::nullopt;
        return;
    }
    std::vector<std::function<void(HWND)>> finished;
    {
        const std::lock_guard guard(g.lock);
        finished.swap(g.finished);
    }
    for (const auto& one : finished) {
        one(main);
    }
}

bool more_busy() noexcept {
    return g.busy != 0;
}

void more_end() {
    g.counter.request_stop();
    if (g.counter.joinable()) {
        g.counter.join();
    }
    if (g.bright_started) {
        panel::bright::stop();
    }
}

std::vector<Setting> more_settings() {
    std::vector<Setting> out;
    for (const QuickPlace& one : quick_places()) {
        out.push_back({std::wstring(t(one.name)), {}, one.page});
    }
    for (const Tool& tool : kTools) {
        if (tool.label != Text::sw_page && !tool_file(tool.file).empty()) {
            out.push_back({std::wstring(t(tool.label)), {}, tool.page});
        }
    }
    using enum Page;
    static constexpr std::pair<Text, Page> kNamed[] = {{Text::sq_bright, display}, {Text::sq_screens, display}, {Text::sq_mixer, sound}, {Text::sq_sounds, sound}, {Text::nt_quiet, notify}, {Text::sq_senders, notify}, {Text::sq_fast_start, power},
        {Text::sq_folders, storage}, {Text::sq_printers, Page::printers}, {Text::sq_add_printer, Page::printers}, {Text::sq_connected, Page::printers}, {Text::sq_picture, personalization}, {Text::sq_accent, personalization}, {Text::sq_lock_picture, personalization},
        {Text::sq_web, defaults}, {Text::sq_mail, defaults}, {Text::sq_microsoft, accounts}, {Text::sq_others, accounts}, {Text::sq_lock_now, accounts}, {Text::sq_graphics_queue, gaming}, {Text::sq_card_group, gaming}, {Text::sq_add_program, gaming}, {Text::sq_place, network},
        {Text::sq_servers, network}, {Text::sq_forget_names, network}, {Text::sq_pause, Page::update}, {Text::sq_newest, Page::update}, {Text::sq_hours, Page::update}, {Text::sq_history, Page::update}, {Text::sq_recovery_menu, recovery}, {Text::sq_card, about}, {Text::sq_board, about},
        {Text::set_ext_get, extensions}, {Text::set_ext_newer, extensions}, {Text::sq_bios, about}, {Text::sq_installed, about}, {Text::sq_uptime, about}, {Text::sq_rename, about}, {Text::sq_copy, about}};
    for (const auto& [name, page] : kNamed) {
        out.push_back({std::wstring(t(name)), {}, page});
    }
    for (const Permission& one : kPermissions) {
        out.push_back({std::wstring(t(one.name)), {}, privacy});
    }
    return out;
}

} // namespace wincpp::settings
