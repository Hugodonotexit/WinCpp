// wincpp-settings [page]: settings without Explorer or the Store's Settings app. Pages so far: Sound (volume and
// mute of the default speakers and microphone), Power and storage (battery, power plan, screen-off and sleep times,
// drives, Recycle Bin, temporary files), Personalization (the WinCpp style and language, Windows' dark mode and
// transparency), Apps (installed programs and their uninstallers) and About. `page` is a page's name or one of
// Windows' ms-settings: addresses.
// Changed are only: the WinCpp settings file, the three HKCU numbers of the Personalization page, the volume and
// mute of the two default devices, the active power plan and its two times. Deleted are only, after a question:
// the Recycle Bin's contents (Windows asks) and files in the user's temporary folder older than a day. Started is
// only: a program's own uninstaller, after a question.
#include <algorithm>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include <wil/com.h>

#include "audio.h"
#include "power.h"
#include "rowsview.h"
#include "setapps.h"
#include "setmodel.h"
#include "sysinfo.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace st = wincpp::settings;

namespace {

constexpr UINT kNavFirst = 10;
enum RowId : unsigned {
    kStyle = 1, kLanguage, kDarkApps, kDarkSystem, kTransparency,
    kOutVolume, kOutMute, kInVolume, kInMute, kPlan, kScreenOff, kSleepAfter, kRecycle, kTemp,
    kAppFirst = 1000
};
constexpr UINT kTempDone = WM_APP + 30; // from the worker: wParam says whether it deleted
constexpr UINT_PTR kSoundTimer = 1;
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
constexpr Language kLanguages[] = {{"en", L"English"}, {"ru", L"\x0420\x0443\x0441\x0441\x043A\x0438\x0439"}};

struct PageInfo {
    st::Page page;
    Text title;
};
constexpr PageInfo kPageInfo[] = {{st::Page::sound, Text::set_sound}, {st::Page::power, Text::set_power}, {st::Page::personalization, Text::set_personalization}, {st::Page::apps, Text::set_apps}, {st::Page::about, Text::set_about}};

struct State {
    HWND main = nullptr, rows = nullptr;
    HWND nav[std::size(kPageInfo)] = {};
    st::Page page = st::Page::personalization;
    std::vector<st::App> apps; // of the Apps page, in the order of its rows
    HMENU styles = nullptr, languages = nullptr;
    wchar_t point = L'.';
    std::optional<st::TempUse> temp; // what cleaning would free; nothing while it is measured
    bool temp_busy = false;
    std::mutex lock;
    st::TempUse worker_result; // under `lock`
    std::jthread worker;       // measures or cleans the temporary folder
};
State g;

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
    rows.push_back({st::RowKind::info, std::wstring(t(Text::set_audio_device)), device->name, false, true, 0});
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
    rows.push_back({st::RowKind::header, std::wstring(t(Text::set_storage)), L"", false, true, 0});
    for (const st::Drive& drive : st::drives()) {
        rows.push_back({st::RowKind::info, tf<Text::set_drive>(std::wstring(1, drive.letter)),
            tf<Text::set_drive_free>(st::format_size(drive.free_bytes, g.point), st::format_size(drive.total, g.point)), false, true, 0});
    }
    const auto bin = st::recycle_bin_bytes();
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_recycle_bin)), bin ? st::format_size(*bin, g.point) : L"?", false, bin.value_or(1) != 0, kRecycle});
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_temp)),
        g.temp ? tf<Text::set_temp_value>(std::to_wstring(g.temp->files), st::format_size(g.temp->bytes, g.point)) : std::wstring(t(Text::set_measuring)), false,
        g.temp && g.temp->files != 0, kTemp});
    return rows;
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
    return current_lang() == Lang::ru ? "ru" : "en";
}

std::vector<st::Row> personalization_rows() {
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, L"WinCpp", L"", false, true, 0});
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_style)), to_wide(style_name(current_style())), false, true, kStyle});
    const std::string code = language_code();
    std::wstring language;
    for (const Language& l : kLanguages) {
        if (code == l.code) {
            language = l.name;
        }
    }
    rows.push_back({st::RowKind::choice, std::wstring(t(Text::set_language)), language, false, true, kLanguage});
    rows.push_back({st::RowKind::header, L"Windows", L"", false, true, 0});
    for (const Switch& s : kSwitches) {
        rows.push_back({st::RowKind::toggle, std::wstring(t(s.label)), L"", st::toggle_on(st::user_number(s.key, s.name), s.on_when, s.fallback), true, s.id});
    }
    return rows;
}

std::vector<st::Row> apps_rows() {
    g.apps = st::installed_apps(st::read_uninstall_keys());
    std::vector<st::Row> rows;
    rows.push_back({st::RowKind::header, tf<Text::set_apps_count>(std::to_wstring(g.apps.size())), L"", false, true, 0});
    for (std::size_t i = 0; i < g.apps.size(); ++i) {
        rows.push_back({st::RowKind::action, g.apps[i].name, st::app_details(g.apps[i], g.point), false, true, kAppFirst + static_cast<unsigned>(i)});
    }
    return rows;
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
    return rows;
}

void show(bool keep_place) {
    std::vector<st::Row> rows;
    switch (g.page) {
    case st::Page::sound: rows = sound_rows(); break;
    case st::Page::power: rows = power_rows(); break;
    case st::Page::personalization: rows = personalization_rows(); break;
    case st::Page::apps: rows = apps_rows(); break;
    case st::Page::about: rows = about_rows(); break;
    }
    st::set_rows(g.rows, std::move(rows), keep_place);
}

void open_page(st::Page page) {
    g.page = page;
    for (std::size_t i = 0; i < std::size(kPageInfo); ++i) {
        set_active(g.nav[i], kPageInfo[i].page == page);
    }
    if (page == st::Page::sound) {
        SetTimer(g.main, kSoundTimer, 1000, nullptr); // the volume keys and other programs change it too
    } else {
        KillTimer(g.main, kSoundTimer);
    }
    if (page == st::Page::power) {
        start_temp(false);
    }
    show(false);
}

/// After the language changed: every text of the window again.
void retitle() {
    set_text(g.main, t(Text::set_title));
    for (std::size_t i = 0; i < std::size(kPageInfo); ++i) {
        set_text(g.nav[i], t(kPageInfo[i].title));
    }
    show(true);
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
    set_style(current_style()); // writes nothing new, but announces the change: every WinCpp window reads the file again
    retitle();
}

void uninstall(std::size_t index) {
    if (index >= g.apps.size()) {
        return;
    }
    const st::App app = g.apps[index];
    if (!confirm(g.main, tf<Text::set_uninstall_ask>(app.name))) {
        return;
    }
    if (const unsigned long code = st::start_uninstaller(app.uninstall); code != ERROR_SUCCESS && code != ERROR_CANCELLED) {
        os_error(g.main, app.name, code);
    }
}

void row_clicked(unsigned id) {
    POINT at = {};
    GetCursorPos(&at);
    if (id == kStyle) {
        popup(g.styles, g.main, at.x, at.y);
    } else if (id == kLanguage) {
        popup(g.languages, g.main, at.x, at.y);
    } else if (id == kOutMute || id == kInMute) {
        if (const auto device = st::endpoint(id == kInMute)) {
            st::set_muted(id == kInMute, !device->muted);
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
        show(true);
    } else if (id == kTemp) {
        clean_temp_asked();
        show(true);
    } else if (id >= kAppFirst) {
        if (g.page == st::Page::apps) {
            uninstall(id - kAppFirst);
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

void create(HWND h) {
    g.main = h;
    wchar_t point[8] = {};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, point, 8) > 1) {
        g.point = point[0];
    }
    hook_theme(h); // the popup menus are measured in the style
    for (std::size_t i = 0; i < std::size(kPageInfo); ++i) {
        g.nav[i] = ctl(h, L"BUTTON", t(kPageInfo[i].title), WS_TABSTOP, 0, kNavFirst + static_cast<UINT>(i));
        set_kind(g.nav[i], Kind::page);
    }
    g.rows = st::create_rows_view(h);
    std::vector<MenuItem> styles, languages;
    for (std::size_t i = 0; i < all_styles().size(); ++i) {
        styles.push_back({kStyleFirst + static_cast<UINT>(i), to_wide(style_name(all_styles()[i]))});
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
        if (id >= kNavFirst && id < kNavFirst + std::size(kPageInfo) && code == BN_CLICKED) {
            open_page(kPageInfo[id - kNavFirst].page);
            SetFocus(g.rows);
        }
    } else if (id >= kStyleFirst && id < kStyleFirst + all_styles().size()) {
        set_style(all_styles()[id - kStyleFirst]);
        show(true);
    } else if (id >= kLanguageFirst && id < kLanguageFirst + std::size(kLanguages)) {
        set_language(kLanguages[id - kLanguageFirst].code);
    }
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        const int nav = px(220), line = px(40);
        for (std::size_t i = 0; i < std::size(kPageInfo); ++i) {
            place(g.nav[i], px(8), px(8) + static_cast<int>(i) * line, nav - px(16), line - px(4));
        }
        place(g.rows, nav, 0, std::max(static_cast<int>(c.cx) - nav, 0), static_cast<int>(c.cy));
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.rows);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && g.rows != nullptr && g.page != st::Page::apps && !st::sliding()) {
            show(true); // a value may have been changed elsewhere meanwhile
        }
        return DefWindowProcW(h, msg, wp, lp);
    case st::kRowClicked:
        row_clicked(static_cast<unsigned>(wp));
        return 0;
    case st::kRowSlid:
        if (g.page == st::Page::sound && (wp == kOutVolume || wp == kInVolume)) {
            st::set_volume(wp == kInVolume, static_cast<float>(lp) / 1000.0F);
        }
        return 0;
    case WM_TIMER:
        if (wp == kSoundTimer && g.page == st::Page::sound && !st::sliding()) {
            show(true);
        }
        return 0;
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
        if (g.page == st::Page::power) {
            show(true);
        }
        return 0;
    }
    case WM_COMMAND:
        command(LOWORD(wp), HIWORD(wp), lp != 0);
        return 0;
    case WM_DESTROY:
        KillTimer(h, kSoundTimer);
        g.worker.request_stop(); // a walk through the temporary folder must not hold up the exit
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    apply_configured_language();
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED); // the Sound page talks to Core Audio
    const HWND main = window(L"WinCppSettings", t(Text::set_title), 900, 640, window_proc);
    if (main == nullptr) {
        return 1;
    }
    open_page(st::page_for(arguments != nullptr ? arguments : L""));
    return run(main);
}
