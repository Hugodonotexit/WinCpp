// wincpp-settings [page]: settings without Explorer or the Store's Settings app. Pages so far: Display (resolution,
// refresh rate, orientation, scale, HDR; a new mode is kept only after a question, else undone after 15 seconds),
// Network (the cards and their addresses, read-only), Wi-Fi (networks in range: connect, disconnect, forget; the radio switch), Bluetooth (the radio switch, airplane mode,
// paired devices, pairing a nearby one, removing one), Sound (volume and
// mute of the default speakers and microphone), Power and storage (battery, power plan, screen-off and sleep times,
// drives, Recycle Bin, temporary files), Personalization (the WinCpp style and language, Windows' dark mode and
// transparency), Apps (installed programs and their uninstallers) and About. `page` is a page's name or one of
// Windows' ms-settings: addresses.
// Changed are only: the WinCpp settings file, the three HKCU numbers of the Personalization page, the volume and
// mute of the two default devices, the active power plan and its two times, Windows' saved Wi-Fi profiles (one is
// added for a new network, one is deleted by "Forget" after a question). Deleted are only, after a question:
// the Recycle Bin's contents (Windows asks) and files in the user's temporary folder older than a day. Started is
// only: a program's own uninstaller, after a question.
#include <algorithm>
#include <functional>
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
#include "display.h"
#include "net.h"
#include "power.h"
#include "radios.h"
#include "rowsview.h"
#include "setapps.h"
#include "setmodel.h"
#include "sysinfo.h"
#include "wifi.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace st = wincpp::settings;

namespace {

constexpr UINT kNavFirst = 10;
enum RowId : unsigned {
    kStyle = 1, kLanguage, kDarkApps, kDarkSystem, kTransparency,
    kOutVolume, kOutMute, kInVolume, kInMute, kPlan, kScreenOff, kSleepAfter, kRecycle, kTemp,
    kMonitor, kResolution, kRate, kOrientation, kScale, kHdr, kWifiScan,
    kWifiSwitch, kBtSwitch, kAirplane, kBtScan,
    kWifiFirst = 500, kWifiLast = 899, kBtPairedFirst = 900, kBtPairedLast = 949, kBtNearFirst = 950, kBtNearLast = 999,
    kAppFirst = 1000
};
constexpr UINT kRadioDone = WM_APP + 32; // from the radio worker: the state was read again
constexpr UINT kWifiEvent = WM_APP + 31; // see wifi_watch
constexpr UINT kTempDone = WM_APP + 30; // from the worker: wParam says whether it deleted
constexpr UINT_PTR kSoundTimer = 1, kRevertTimer = 2;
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
constexpr Language kLanguages[] = {{"en", L"English"}, {"ru", L"\x0420\x0443\x0441\x0441\x043A\x0438\x0439"}};

struct PageInfo {
    st::Page page;
    Text title;
};
constexpr PageInfo kPageInfo[] = {{st::Page::display, Text::set_display}, {st::Page::sound, Text::set_sound}, {st::Page::network, Text::set_network}, {st::Page::wifi, Text::set_wifi}, {st::Page::bluetooth, Text::set_bluetooth}, {st::Page::power, Text::set_power}, {st::Page::personalization, Text::set_personalization}, {st::Page::apps, Text::set_apps}, {st::Page::about, Text::set_about}};

struct State {
    HWND main = nullptr, rows = nullptr;
    HWND nav[std::size(kPageInfo)] = {};
    st::Page page = st::Page::personalization;
    std::vector<st::App> apps; // of the Apps page, in the order of its rows
    HMENU styles = nullptr, languages = nullptr;
    wchar_t point = L'.';
    std::vector<st::Network> wifi; // of the Wi-Fi page, in the order of its rows
    std::wstring wifi_new;         // the profile just made for a new network: forgotten again if connecting fails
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
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_bt_search)), g.bt_searching ? std::wstring(t(Text::set_bt_searching)) : L"", false, !g.radio_busy, kBtScan});
    const std::size_t close_by = std::min<std::size_t>(g.nearby.size(), kBtNearLast - kBtNearFirst + 1);
    for (std::size_t i = 0; i < close_by; ++i) {
        rows.push_back({st::RowKind::action, g.nearby[i].name, std::wstring(t(Text::set_bt_pair)), false, !g.radio_busy, kBtNearFirst + static_cast<unsigned>(i)});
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
        const std::wstring names[] = {std::wstring(t(Text::set_bt_remove))};
        if (pick(g.main, names, std::nullopt, at.x, at.y) && confirm(g.main, tf<Text::set_bt_remove_ask>(device.name))) {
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
    if (list.denied) {
        rows.push_back({st::RowKind::info, std::wstring(t(Text::set_wifi_denied)), L"", false, true, 0});
    }
    rows.push_back({st::RowKind::action, std::wstring(t(Text::set_wifi_scan)), L"", false, true, kWifiScan});
    rows.push_back({st::RowKind::header, tf<Text::set_wifi_count>(std::to_wstring(list.networks.size())), L"", false, true, 0});
    g.wifi = std::move(list.networks);
    if (g.wifi.size() > kWifiLast - kWifiFirst + 1) {
        g.wifi.resize(kWifiLast - kWifiFirst + 1);
    }
    for (std::size_t i = 0; i < g.wifi.size(); ++i) {
        const st::Network& n = g.wifi[i];
        const Text state = n.connected ? Text::set_net_connected : n.profile ? Text::set_wifi_saved : !n.security ? Text::set_wifi_company
            : st::needs_key(*n.security) ? Text::set_wifi_secured : Text::set_wifi_open;
        rows.push_back({st::RowKind::choice, n.name, std::wstring(t(state)) + L" \xB7 " + std::to_wstring(n.quality) + L"%", false, true, kWifiFirst + static_cast<unsigned>(i)});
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
        auto typed = prompt(g.main, tf<Text::set_wifi_password>(network.name), L"");
        if (!typed) {
            return;
        }
        key = std::move(*typed);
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
    } else {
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
    case st::Page::display: rows = display_rows(); break;
    case st::Page::network: rows = network_rows(); break;
    case st::Page::wifi: rows = wifi_rows(); break;
    case st::Page::bluetooth: rows = bluetooth_rows(); break;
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
    if (page == st::Page::wifi) {
        st::wifi_watch(g.main, kWifiEvent);
    }
    if (page == st::Page::bluetooth) {
        radio_job({}); // a fresh reading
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
        if (LOWORD(wp) != WA_INACTIVE && g.rows != nullptr && g.page != st::Page::apps && g.page != st::Page::wifi && !st::sliding()) {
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
        } else if (wp == kRevertTimer) {
            revert_now(h);
        }
        return 0;
    case WM_DISPLAYCHANGE:
        if (g.rows != nullptr && g.page == st::Page::display) {
            show(true);
        }
        return DefWindowProcW(h, msg, wp, lp);
    case kRadioDone:
        radio_done();
        return 0;
    case kWifiEvent:
        wifi_event(static_cast<unsigned>(wp), static_cast<unsigned long>(lp));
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
    const int code = run(main);
    g.worker.request_stop();
    if (g.worker.joinable()) {
        g.worker.join();
    }
    if (g.radio_busy) {
        // the radio worker still waits for Windows (a Bluetooth search takes ten seconds) and reads `g` when it
        // is done: the process ends here, before the globals are taken apart under it
        ExitProcess(static_cast<UINT>(code));
    }
    return code;
}
