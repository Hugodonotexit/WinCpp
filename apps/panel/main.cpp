// wincpp-panel: the small window that opens from the taskbar's right end. Without options: the switches for
// Wi-Fi, Bluetooth and airplane mode, brightness and volume, and the Wi-Fi networks in range. With --clock: the
// time, the month, and the events of the day that is clicked (from the calendars Windows keeps); a double click
// on a day opens the calendar program. It closes when another window is clicked, and a second start closes the one that is open.
// Nothing is changed before a switch, a slider or a network is clicked.

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
#include <netlistmgr.h>
#include <shellapi.h>
#include <windowsx.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/text.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

#include "audio.h"
#include "bright.h"
#include "events.h"
#include "panelcore.h"
#include "radios.h"
#include "wifi.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace st = wincpp::settings;
namespace pn = wincpp::panel;

namespace {

constexpr wchar_t kClass[] = L"WinCppPanel";
constexpr UINT kRadioDone = WM_APP + 1, kWifiEvent = WM_APP + 2, kBright = WM_APP + 3, kEvents = WM_APP + 4;
constexpr UINT_PTR kSecond = 1;
constexpr int kWidth = 380, kPad = 16, kGap = 8, kTile = 72, kSlider = 44, kLine = 30, kRow = 40, kFoot = 44;
constexpr std::size_t kMostNetworks = 5;
constexpr int kTime = 60, kDate = 28, kHead = 44, kDays = 28, kWeek = 38, kEvent = 44;
constexpr std::size_t kMostEvents = 4; // of one day, in sight

enum class Spot { none, wifi, bluetooth, airplane, mute, volume, brightness, status, network, settings, notices, earlier, later, today, day };
struct Zone {
    RECT r{};
    Spot spot = Spot::none;
    std::size_t index = 0;
};

struct {
    HWND main = nullptr;
    bool clock = false;
    bool stay = false;           // --stay: for a look at it; it takes no keyboard and stays when another window is clicked
    POINT corner{};              // the window's lower right corner, on the screen
    std::filesystem::path notices; // the program that lists the notifications, empty without it
    std::vector<Zone> zones;     // of the picture as it was last laid out
    Spot hover = Spot::none;
    std::size_t hover_index = 0;
    Spot drag = Spot::none;      // the slider the mouse holds
    bool busy = false;           // a box of ours is open: losing the focus to it does not close the panel
    bool tracking = false;

    std::mutex lock;             // radios_read is written by the worker
    st::Radios radios_read;
    std::optional<st::Radios> radios;
    bool radio_busy = false;
    bool wifi_there = false;
    std::optional<st::WifiRadio> wifi_radio;
    std::vector<st::Network> networks;
    std::size_t scroll = 0;      // the first network shown
    std::wstring wifi_new;       // the profile just made for a new network: forgotten again if connecting fails
    std::optional<st::Endpoint> sound;
    std::optional<int> brightness;
    wil::com_ptr_nothrow<INetworkListManager> network;
    bool online = false;
    unsigned ticks = 0;

    pn::Month shown;             // the month of the calendar
    int first_weekday = 0;
    pn::Date picked;             // the day whose events are listed
    std::vector<pn::Event> events; // of the month shown
    bool trial = false;          // WINCPP_PANEL_TRIAL: made-up events for a look, the calendar is not read
    int list_top = 0;            // where the list of events begins
    wil::unique_hfont big, strong;
} g;

// ---- what Windows says ----

bool wifi_on() {
    return g.wifi_radio && g.wifi_radio->software_on && g.wifi_radio->hardware_on;
}

void read_wifi() {
    g.wifi_radio = g.wifi_there ? st::wifi_radio() : std::nullopt;
    g.networks = wifi_on() ? st::wifi_networks().networks : std::vector<st::Network>();
    g.scroll = std::min(g.scroll, g.networks.size() > kMostNetworks ? g.networks.size() - kMostNetworks : 0);
}

void read_online() {
    VARIANT_BOOL connected = VARIANT_FALSE;
    g.online = g.network && SUCCEEDED(g.network->get_IsConnectedToInternet(&connected)) && connected != VARIANT_FALSE;
}

/// Runs `work` (may be empty) and then reads the radios again, off the window's thread: Windows' radio calls wait.
/// One at a time. False when the worker is still busy.
bool radio_job(std::function<void()> work) {
    if (g.radio_busy) {
        return false;
    }
    g.radio_busy = true;
    std::thread([main = g.main, work = std::move(work)] {
        st::radio_thread_init();
        if (work) {
            work();
        }
        st::Radios read = st::read_radios();
        {
            const std::lock_guard guard(g.lock);
            g.radios_read = std::move(read);
        }
        PostMessageW(main, kRadioDone, 0, 0);
    }).detach();
    return true;
}

pn::Month this_month() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return {now.wYear, now.wMonth};
}

void fit();

/// Another month: its events are asked for, and the list is of today or of the month's first day.
void show_month(pn::Month month) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    g.shown = month;
    g.picked = month == pn::Month{now.wYear, now.wMonth} ? pn::Date{now.wYear, now.wMonth, now.wDay} : pn::Date{month.year, month.month, 1};
    g.events.clear();
    if (g.trial) {
        g.events = {{{month.year, month.month, g.picked.day}, 9 * 60, 30, false, L"Morning meeting", L"Room 2"},
            {{month.year, month.month, g.picked.day}, 0, 24 * 60, true, L"Release day", L""},
            {{month.year, month.month, g.picked.day}, 14 * 60, 90, false, L"A rather long name of an appointment that does not fit on the line", L"Somewhere far away"},
            {{month.year, month.month, 5}, 18 * 60, 60, false, L"Dinner", L""}};
    } else {
        pn::events::ask(g.main, kEvents, month);
    }
    fit();
}

// ---- the picture ----

/// Where everything stands, top to bottom, for a window `width` wide. The value is the height all of it needs.
int lay_out(int width, std::vector<Zone>& zones) {
    zones.clear();
    const int pad = px(kPad), gap = px(kGap);
    int y = pad;
    if (g.clock) {
        y += px(kTime) + px(kDate) + gap;
        const int arrow = px(36);
        zones.push_back({{pad, y, width - pad - 2 * arrow, y + px(kHead)}, Spot::today, 0});
        zones.push_back({{width - pad - 2 * arrow, y, width - pad - arrow, y + px(kHead)}, Spot::earlier, 0});
        zones.push_back({{width - pad - arrow, y, width - pad, y + px(kHead)}, Spot::later, 0});
        y += px(kHead) + px(kDays);
        const pn::Grid grid = pn::month_grid(g.shown, g.first_weekday);
        const int cell = (width - 2 * pad) / 7;
        for (std::size_t i = 0; i < grid.days.size(); ++i) {
            if (grid.days[i] != 0) {
                const int column = static_cast<int>(i % 7), week = static_cast<int>(i / 7);
                zones.push_back({{pad + column * cell, y + week * px(kWeek), pad + (column + 1) * cell, y + (week + 1) * px(kWeek)}, Spot::day, i});
            }
        }
        y += 6 * px(kWeek) + gap; // six weeks always: the grid keeps its size from month to month
        g.list_top = y;
        const std::size_t count = pn::events_on(g.events, g.picked).size();
        y += px(kLine) + static_cast<int>(std::clamp<std::size_t>(count, 1, kMostEvents)) * px(kEvent) + (count > kMostEvents ? px(kLine) : 0);
        if (g.notices.empty()) {
            return y + pad;
        }
        zones.push_back({{pad, y + gap, width - pad, y + gap + px(kFoot)}, Spot::notices, 0});
        return y + gap + px(kFoot) + pad / 2;
    }
    std::vector<Spot> tiles;
    if (g.wifi_radio || (g.radios && g.radios->wifi)) {
        tiles.push_back(Spot::wifi);
    }
    if (g.radios && g.radios->bluetooth) {
        tiles.push_back(Spot::bluetooth);
    }
    if (g.radios && g.radios->airplane) {
        tiles.push_back(Spot::airplane);
    }
    if (!tiles.empty()) {
        const int count = static_cast<int>(tiles.size()), each = (width - 2 * pad - (count - 1) * gap) / count;
        for (int i = 0; i < count; ++i) {
            const int x = pad + i * (each + gap);
            zones.push_back({{x, y, x + each, y + px(kTile)}, tiles[static_cast<std::size_t>(i)], 0});
        }
        y += px(kTile) + gap;
    }
    const int knob = px(40);
    if (g.brightness) {
        zones.push_back({{pad + knob, y, width - pad - knob, y + px(kSlider)}, Spot::brightness, 0});
        y += px(kSlider);
    }
    if (g.sound) {
        zones.push_back({{pad, y, pad + knob, y + px(kSlider)}, Spot::mute, 0});
        zones.push_back({{pad + knob, y, width - pad - knob, y + px(kSlider)}, Spot::volume, 0});
        y += px(kSlider);
    }
    zones.push_back({{pad, y, width - pad, y + px(kLine)}, Spot::status, 0});
    y += px(kLine);
    const std::size_t shown = std::min(g.networks.size() - std::min(g.scroll, g.networks.size()), kMostNetworks);
    for (std::size_t i = 0; i < shown; ++i) {
        zones.push_back({{pad, y, width - pad, y + px(kRow)}, Spot::network, g.scroll + i});
        y += px(kRow);
    }
    if (!g.notices.empty()) {
        zones.push_back({{pad, y, width - pad - px(140) - gap, y + px(kFoot)}, Spot::notices, 0});
    }
    zones.push_back({{width - pad - px(140), y, width - pad, y + px(kFoot)}, Spot::settings, 0});
    return y + px(kFoot) + pad / 2;
}

/// The window takes the size its content needs and keeps its lower right corner.
void fit() {
    const int width = px(kWidth), height = lay_out(width, g.zones);
    SetWindowPos(g.main, nullptr, g.corner.x - width, g.corner.y - height, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    round_window(g.main, !is_square(current_style()));
    InvalidateRect(g.main, nullptr, FALSE);
}

const Zone* zone_of(Spot spot) {
    const auto at = std::find_if(g.zones.begin(), g.zones.end(), [spot](const Zone& z) { return z.spot == spot; });
    return at != g.zones.end() ? &*at : nullptr;
}

bool hot(const Zone& zone) {
    return g.hover == zone.spot && g.hover_index == zone.index;
}

constexpr UINT kLeft = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;

void draw_slider(HDC dc, const Zone& zone, int percent, std::wstring_view picture) {
    const Palette& p = palette();
    const int middle = (zone.r.top + zone.r.bottom) / 2, knob = px(40), half = px(2);
    const bool mute_hot = zone.spot == Spot::volume && g.hover == Spot::mute;
    glyph(dc, picture, {zone.r.left - knob, zone.r.top, zone.r.left, zone.r.bottom}, mute_hot ? p.accent : p.text, 12);
    const int left = zone.r.left + px(8), right = zone.r.right - px(8), at = left + (right - left) * std::clamp(percent, 0, 100) / 100;
    round_rect(dc, {left, middle - half, right, middle + half}, px(4), mix(p.bg, p.text, 0.2F));
    round_rect(dc, {left, middle - half, at, middle + half}, px(4), p.accent);
    const int r = hot(zone) || g.drag == zone.spot ? px(9) : px(7);
    round_rect(dc, {at - r, middle - r, at + r, middle + r}, r * 2, p.accent, p.bg);
    label(dc, std::to_wstring(percent), {zone.r.right, zone.r.top, zone.r.right + knob, zone.r.bottom}, p.dim, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void draw_tile(HDC dc, const Zone& zone, bool on, std::wstring_view picture, std::wstring_view name, std::wstring_view state) {
    const Palette& p = palette();
    const Colour back = on ? (hot(zone) ? mix(p.accent, p.bg, 0.12F) : p.accent) : mix(p.bg, p.text, hot(zone) ? 0.12F : 0.06F), ink = on ? ink_on(p.accent) : p.text;
    round_rect(dc, zone.r, px(control_radius(current_style())) * 2, back);
    glyph(dc, picture, {zone.r.left + px(8), zone.r.top + px(6), zone.r.left + px(40), zone.r.top + px(36)}, ink, 13);
    label(dc, name, {zone.r.left + px(12), zone.r.top + px(34), zone.r.right - px(6), zone.r.top + px(52)}, ink, kLeft);
    label(dc, state, {zone.r.left + px(12), zone.r.top + px(50), zone.r.right - px(6), zone.r.bottom - px(4)}, on ? ink : p.dim, kLeft);
}

/// A time of day as the user writes it, without seconds.
std::wstring clock_text(long long minute) {
    SYSTEMTIME at{};
    GetLocalTime(&at);
    at.wHour = static_cast<WORD>(std::clamp<long long>(minute / 60, 0, 23));
    at.wMinute = static_cast<WORD>(std::clamp<long long>(minute % 60, 0, 59));
    at.wSecond = 0;
    wchar_t out[32] = {};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &at, nullptr, out, static_cast<int>(std::size(out)));
    return out;
}

/// When an event is, as seen from the day whose list it stands in.
std::wstring when_text(const pn::Event& e, pn::Date day) {
    const pn::Date last = pn::last_day(e);
    const long long end = (e.start_minute + e.minutes) % (24 * 60);
    if (e.all_day || (e.day < day && day < last)) {
        return std::wstring(t(Text::qp_all_day));
    }
    if (e.day < day) {
        return L"\x2192 " + clock_text(end); // it began on an earlier day
    }
    if (e.minutes <= 0) {
        return clock_text(e.start_minute);
    }
    return clock_text(e.start_minute) + (last == day ? L" \x2013 " + clock_text(end) : std::wstring(L" \x2192"));
}

/// The events of the day that was clicked, under the month.
void draw_events(HDC dc, const RECT& all) {
    const Palette& p = palette();
    const int pad = px(kPad);
    int y = g.list_top;
    SYSTEMTIME day{};
    day.wYear = static_cast<WORD>(g.picked.year);
    day.wMonth = static_cast<WORD>(g.picked.month);
    day.wDay = static_cast<WORD>(g.picked.day);
    wchar_t date[80] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &day, nullptr, date, static_cast<int>(std::size(date)), nullptr);
    {
        const auto old = wil::SelectObject(dc, g.strong.get());
        label(dc, date, {pad, y, all.right - pad, y + px(kLine)}, p.text, kLeft);
    }
    y += px(kLine);
    const std::vector<pn::Event> events = pn::events_on(g.events, g.picked);
    if (events.empty()) {
        label(dc, t(Text::qp_no_events), {pad, y, all.right - pad, y + px(kEvent)}, p.dim, kLeft);
        return;
    }
    for (std::size_t i = 0; i < events.size() && i < kMostEvents; ++i) {
        const pn::Event& e = events[i];
        round_rect(dc, {pad, y + px(7), pad + px(3), y + px(kEvent) - px(7)}, px(3), p.accent);
        const int left = pad + px(12), middle = y + px(kEvent) / 2;
        label(dc, e.subject, {left, y + px(4), all.right - pad, middle + px(1)}, p.text, kLeft);
        label(dc, e.place.empty() ? when_text(e, g.picked) : when_text(e, g.picked) + L"  \x00B7  " + e.place, {left, middle - px(1), all.right - pad, y + px(kEvent) - px(4)}, p.dim, kLeft);
        y += px(kEvent);
    }
    if (events.size() > kMostEvents) {
        label(dc, tf<Text::qp_more>(events.size() - kMostEvents), {pad + px(12), y, all.right - pad, y + px(kLine)}, p.dim, kLeft);
    }
}

/// The way to the notifications, in the calendar and at the foot of the quick settings.
void draw_notices(HDC dc, const Zone& zone) {
    const Palette& p = palette();
    if (hot(zone)) {
        round_rect(dc, zone.r, px(8), p.hover);
    }
    glyph(dc, L"\xEA8F", {zone.r.left, zone.r.top, zone.r.left + px(36), zone.r.bottom}, p.text, 11);
    label(dc, t(Text::nt_title), {zone.r.left + px(36), zone.r.top, zone.r.right, zone.r.bottom}, p.text, kLeft);
}

void draw_clock(HDC dc, const RECT& all) {
    const Palette& p = palette();
    const int pad = px(kPad);
    wchar_t time[32] = {}, date[80] = {}, month[80] = {};
    SYSTEMTIME now{};
    GetLocalTime(&now);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &now, nullptr, time, static_cast<int>(std::size(time)));
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &now, nullptr, date, static_cast<int>(std::size(date)), nullptr);
    SYSTEMTIME first{};
    first.wYear = static_cast<WORD>(g.shown.year);
    first.wMonth = static_cast<WORD>(g.shown.month);
    first.wDay = 1;
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_YEARMONTH, &first, nullptr, month, static_cast<int>(std::size(month)), nullptr);
    {
        const auto old = wil::SelectObject(dc, g.big.get());
        label(dc, time, {pad, pad, all.right - pad, pad + px(kTime)}, p.text, kLeft);
    }
    label(dc, date, {pad, pad + px(kTime), all.right - pad, pad + px(kTime) + px(kDate)}, p.dim, kLeft);
    int y = 0;
    for (const Zone& zone : g.zones) {
        if (zone.spot == Spot::today) {
            const auto old = wil::SelectObject(dc, g.strong.get());
            label(dc, month, zone.r, hot(zone) ? p.accent : p.text, kLeft);
            y = zone.r.bottom;
        } else if (zone.spot == Spot::notices) {
            draw_notices(dc, zone);
        } else if (zone.spot != Spot::day) {
            if (hot(zone)) {
                round_rect(dc, zone.r, px(8), p.hover);
            }
            glyph(dc, zone.spot == Spot::earlier ? L"\xE70E" : L"\xE70D", zone.r, p.text, 9);
        }
    }
    const int cell = (all.right - 2 * pad) / 7;
    for (int i = 0; i < 7; ++i) {
        wchar_t name[16] = {}; // Windows counts the names from Monday
        GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SSHORTESTDAYNAME1 + static_cast<LCTYPE>((g.first_weekday + i) % 7), name, static_cast<int>(std::size(name)));
        label(dc, name, {pad + i * cell, y, pad + (i + 1) * cell, y + px(kDays)}, p.dim, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    const pn::Grid grid = pn::month_grid(g.shown, g.first_weekday);
    const std::array<bool, 42> marks = pn::event_marks(g.events, g.shown, grid);
    const bool this_one = g.shown == pn::Month{now.wYear, now.wMonth};
    for (const Zone& zone : g.zones) {
        if (zone.spot != Spot::day || zone.index >= grid.days.size()) {
            continue;
        }
        const RECT& r = zone.r;
        const int number = grid.days[zone.index];
        const bool today = this_one && number == now.wDay, picked = g.picked == pn::Date{g.shown.year, g.shown.month, number};
        const int side = std::min(cell, px(kWeek)) - px(6), cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
        const RECT round{cx - side / 2, cy - side / 2, cx + side / 2, cy + side / 2};
        if (today) {
            round_rect(dc, round, side, p.accent, picked ? std::optional<Colour>(p.text) : std::nullopt);
        } else if (picked || hot(zone)) {
            round_rect(dc, round, side, hot(zone) ? p.hover : p.bg, picked ? std::optional<Colour>(p.accent) : std::nullopt);
        }
        label(dc, std::to_wstring(number), r, today ? ink_on(p.accent) : p.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (marks[zone.index]) { // a dot under the number: something is on that day
            const int dot = px(4);
            round_rect(dc, {cx - dot / 2, round.bottom - px(7), cx - dot / 2 + dot, round.bottom - px(7) + dot}, dot, today ? ink_on(p.accent) : p.accent);
        }
    }
    draw_events(dc, all);
}

void draw(HDC dc, const RECT& all) {
    const Palette& p = palette();
    round_rect(dc, all, 0, p.bg, p.line);
    const auto font = wil::SelectObject(dc, ui_font());
    SetBkMode(dc, TRANSPARENT);
    if (g.clock) {
        draw_clock(dc, all);
        return;
    }
    const std::wstring on(t(Text::set_wifi_on)), off(t(Text::set_wifi_off));
    for (const Zone& zone : g.zones) {
        switch (zone.spot) {
        case Spot::wifi: {
            const auto joined = std::find_if(g.networks.begin(), g.networks.end(), [](const st::Network& n) { return n.connected; });
            const std::wstring state = g.wifi_radio && !g.wifi_radio->hardware_on ? std::wstring(t(Text::set_wifi_switch_off)) : !wifi_on() ? off : joined != g.networks.end() ? joined->name : on;
            draw_tile(dc, zone, wifi_on(), L"\xE701", t(Text::set_wifi), state);
            break;
        }
        case Spot::bluetooth:
            draw_tile(dc, zone, *g.radios->bluetooth, L"\xE702", t(Text::set_bluetooth), *g.radios->bluetooth ? on : off);
            break;
        case Spot::airplane:
            draw_tile(dc, zone, *g.radios->airplane, L"\xE709", t(Text::set_airplane), *g.radios->airplane ? on : off);
            break;
        case Spot::brightness:
            draw_slider(dc, zone, *g.brightness, L"\xE706");
            break;
        case Spot::volume:
            draw_slider(dc, zone, static_cast<int>(g.sound->volume * 100.0F + 0.5F), g.sound->muted ? L"\xE74F" : L"\xE767");
            break;
        case Spot::status:
            glyph(dc, g.online ? L"\xE774" : L"\xF384", {zone.r.left, zone.r.top, zone.r.left + px(40), zone.r.bottom}, g.online ? p.text : p.dim, 10); // a globe, or a globe struck out
            label(dc, t(g.online ? Text::tb_tip_online : Text::tb_tip_offline), {zone.r.left + px(40), zone.r.top, zone.r.right, zone.r.bottom}, p.dim, kLeft);
            break;
        case Spot::network: {
            const st::Network& n = g.networks[zone.index];
            if (hot(zone)) {
                round_rect(dc, zone.r, px(8), p.hover);
            }
            static constexpr std::array<const wchar_t*, 4> kBars = {L"\xE872", L"\xE873", L"\xE874", L"\xE701"};
            glyph(dc, kBars[static_cast<std::size_t>(pn::signal_bars(n.quality))], {zone.r.left, zone.r.top, zone.r.left + px(40), zone.r.bottom}, n.connected ? p.accent : p.text, 11);
            const Text state = n.connected ? Text::set_net_connected : n.profile ? Text::set_wifi_saved : !n.security ? Text::set_wifi_company
                : st::needs_key(*n.security) ? Text::set_wifi_secured : Text::set_wifi_open;
            const int state_width = text_width(dc, t(state)) + px(16);
            label(dc, n.name, {zone.r.left + px(40), zone.r.top, zone.r.right - state_width, zone.r.bottom}, p.text, kLeft);
            label(dc, t(state), {zone.r.right - state_width, zone.r.top, zone.r.right - px(8), zone.r.bottom}, n.connected ? p.accent : p.dim, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            break;
        }
        case Spot::notices:
            draw_notices(dc, zone);
            break;
        case Spot::settings:
            if (hot(zone)) {
                round_rect(dc, zone.r, px(8), p.hover);
            }
            glyph(dc, L"\xE713", {zone.r.right - px(36), zone.r.top, zone.r.right, zone.r.bottom}, p.text, 11);
            label(dc, t(Text::set_title), {zone.r.left, zone.r.top, zone.r.right - px(36), zone.r.bottom}, p.text, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            break;
        default:
            break;
        }
    }
}

// ---- what a click does ----

/// One of our programs: in its own folder of the install, or beside this exe in a build folder. Empty when absent.
std::filesystem::path our_program(const wchar_t* component, const wchar_t* exe) {
    wchar_t self[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, self, MAX_PATH) == 0) {
        return {};
    }
    const std::filesystem::path here = std::filesystem::path(self).parent_path();
    std::error_code ec;
    for (const std::filesystem::path& candidate : {here.parent_path() / component / exe, here / exe}) {
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

/// A message of ours over the panel: the panel stays while it is open.
void say(std::wstring_view text) {
    g.busy = true;
    info(g.main, text);
    g.busy = false;
}

void join(const st::Network& network) {
    if (!network.security) {
        say(t(Text::set_wifi_company_hint));
        return;
    }
    std::wstring key;
    if (st::needs_key(*network.security)) {
        Field password[] = {{Field::Kind::secret, std::wstring(t(Text::set_wifi_password_field)), {}, {}, 0}};
        g.busy = true;
        const bool given = form(g.main, tf<Text::set_wifi_password>(network.name), password);
        g.busy = false;
        if (!given) {
            return;
        }
        key = std::move(password[0].value);
    }
    const st::WifiAddResult result = st::wifi_add_and_connect(network, std::move(key));
    switch (result.outcome) {
    case st::WifiAdd::started: g.wifi_new = network.name; break;
    case st::WifiAdd::bad_key: say(t(result.key == st::KeyCheck::bad_wep ? Text::set_wifi_bad_wep : Text::set_wifi_bad_password)); break;
    case st::WifiAdd::no_adapter: say(t(Text::set_wifi_none)); break;
    case st::WifiAdd::policy: say(t(Text::set_wifi_policy)); break;
    case st::WifiAdd::exists: say(tf<Text::set_wifi_exists>(network.name)); break;
    case st::WifiAdd::refused: say(tf<Text::set_wifi_refused>(result.detail)); break;
    case st::WifiAdd::not_started: say(t(Text::set_wifi_not_started)); break;
    }
}

void slide(Spot spot, int x) {
    const Zone* zone = zone_of(spot);
    if (zone == nullptr) {
        return;
    }
    const int percent = pn::slider_percent(x, zone->r.left + px(8), zone->r.right - px(8));
    if (spot == Spot::volume && g.sound) {
        g.sound->volume = static_cast<float>(percent) / 100.0F;
        st::set_volume(false, g.sound->volume);
    } else if (spot == Spot::brightness && g.brightness && *g.brightness != percent) {
        g.brightness = percent;
        pn::bright::set(percent);
    }
    InvalidateRect(g.main, nullptr, FALSE);
}

void click(const Zone& zone) {
    switch (zone.spot) {
    case Spot::wifi:
        if (g.wifi_radio && g.wifi_radio->hardware_on) {
            radio_job([on = !g.wifi_radio->software_on] { st::set_radio(st::RadioKind::wifi, on); });
        }
        break;
    case Spot::bluetooth:
        radio_job([on = !*g.radios->bluetooth] { st::set_radio(st::RadioKind::bluetooth, on); });
        break;
    case Spot::airplane:
        radio_job([on = !*g.radios->airplane] { st::set_airplane(on); });
        break;
    case Spot::mute:
        if (g.sound && st::set_muted(false, !g.sound->muted)) {
            g.sound->muted = !g.sound->muted;
        }
        break;
    case Spot::network:
        if (zone.index < g.networks.size()) {
            const st::Network network = g.networks[zone.index]; // a copy: the list may be read again while a box is open
            if (network.connected) {
                st::wifi_disconnect();
            } else if (!network.profile) {
                join(network);
            } else if (!st::wifi_connect(*network.profile, network.adapter)) {
                say(t(Text::set_wifi_not_started));
            }
        }
        break;
    case Spot::notices:
        ShellExecuteW(nullptr, L"open", g.notices.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        DestroyWindow(g.main);
        return;
    case Spot::settings: {
        const std::filesystem::path settings = our_program(L"settings", L"wincpp-settings.exe");
        ShellExecuteW(nullptr, L"open", settings.empty() ? L"ms-settings:" : settings.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        DestroyWindow(g.main);
        return;
    }
    case Spot::earlier:
        show_month(pn::step(g.shown, -1));
        break;
    case Spot::later:
        show_month(pn::step(g.shown, 1));
        break;
    case Spot::today:
        show_month(this_month());
        break;
    case Spot::day:
        if (const pn::Grid grid = pn::month_grid(g.shown, g.first_weekday); zone.index < grid.days.size() && grid.days[zone.index] != 0) {
            g.picked = {g.shown.year, g.shown.month, grid.days[zone.index]};
            fit(); // the list is as long as the day is full
        }
        break;
    default:
        break;
    }
    InvalidateRect(g.main, nullptr, FALSE);
}

/// A double click on a day: the calendar program. Outlook where it is installed, else the calendar app of
/// Windows, else Outlook on the web, which opens on that day.
void open_calendar(pn::Date day) {
    if (g.stay) {
        return;
    }
    const auto started = [](const wchar_t* what, const wchar_t* with) {
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", what, with, nullptr, SW_SHOWNORMAL)) > 32;
    };
    g.busy = true; // an error box of Windows must not close the panel under itself
    bool opened = started(L"outlook.exe", L"/select outlook:calendar");
    if (!opened) {
        wil::unique_hkey known;
        opened = RegOpenKeyExW(HKEY_CLASSES_ROOT, L"outlookcal", 0, KEY_READ, &known) == ERROR_SUCCESS && started(L"outlookcal:", nullptr);
    }
    if (!opened) {
        const std::wstring address = L"https://outlook.live.com/calendar/0/view/day/" + std::to_wstring(day.year) + L'/' + std::to_wstring(day.month) + L'/' + std::to_wstring(day.day);
        opened = started(address.c_str(), nullptr);
    }
    g.busy = false;
    if (opened) {
        DestroyWindow(g.main);
    }
}

const Zone* zone_at(int x, int y) {
    const POINT at{x, y};
    const auto found = std::find_if(g.zones.begin(), g.zones.end(), [&at](const Zone& z) { return PtInRect(&z.r, at) != FALSE; });
    return found != g.zones.end() ? &*found : nullptr;
}

void wifi_event(unsigned what, unsigned long reason) {
    if (what == st::kWifiConnected && !g.wifi_new.empty()) {
        const std::wstring made = std::move(g.wifi_new);
        g.wifi_new.clear();
        if (reason != 0) {
            st::wifi_forget(made); // a wrong password is not kept
            say(tf<Text::set_wifi_failed>(st::wifi_reason(reason)));
        }
    }
    read_wifi();
    fit();
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == settings_message()) {
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, draw);
        return 0;
    case WM_MOUSEMOVE: {
        if (g.drag != Spot::none) {
            slide(g.drag, GET_X_LPARAM(lp));
            return 0;
        }
        const Zone* zone = zone_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        const Spot spot = zone != nullptr ? zone->spot : Spot::none;
        const std::size_t index = zone != nullptr ? zone->index : 0;
        if (spot != g.hover || index != g.hover_index) {
            g.hover = spot;
            g.hover_index = index;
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
        g.hover = Spot::none;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDBLCLK:
        if (const Zone* zone = zone_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); zone != nullptr && zone->spot == Spot::day) {
            if (const pn::Grid grid = pn::month_grid(g.shown, g.first_weekday); zone->index < grid.days.size() && grid.days[zone->index] != 0) {
                open_calendar({g.shown.year, g.shown.month, grid.days[zone->index]});
            }
            return 0;
        }
        [[fallthrough]]; // anywhere else the second press of two quick ones is a press like the first
    case WM_LBUTTONDOWN:
        if (const Zone* zone = zone_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); zone != nullptr && (zone->spot == Spot::volume || zone->spot == Spot::brightness)) {
            g.drag = zone->spot;
            SetCapture(h);
            slide(g.drag, GET_X_LPARAM(lp));
        }
        return 0;
    case WM_LBUTTONUP:
        if (g.drag != Spot::none) {
            ReleaseCapture(); // WM_CAPTURECHANGED lets the slider go
        } else if (const Zone* zone = zone_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) {
            click(Zone(*zone)); // a copy: the zones are laid out again while the click is answered
        }
        return 0;
    case WM_CAPTURECHANGED:
        g.drag = Spot::none;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL: {
        const int steps = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
        if (g.clock) {
            if (steps != 0) {
                show_month(pn::step(g.shown, -steps));
            }
        } else if (g.hover == Spot::network) {
            const long long most = g.networks.size() > kMostNetworks ? static_cast<long long>(g.networks.size() - kMostNetworks) : 0;
            g.scroll = static_cast<std::size_t>(std::clamp<long long>(static_cast<long long>(g.scroll) - steps, 0, most));
            lay_out(px(kWidth), g.zones);
        } else if (g.hover == Spot::brightness && g.brightness) {
            g.brightness = std::clamp(*g.brightness + steps * 5, 0, 100);
            pn::bright::set(*g.brightness);
        } else if (g.sound) {
            g.sound->volume = std::clamp(g.sound->volume + static_cast<float>(steps) * 0.02F, 0.0F, 1.0F);
            st::set_volume(false, g.sound->volume);
        }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            DestroyWindow(h);
        } else if (g.clock && (wp == VK_LEFT || wp == VK_RIGHT)) {
            show_month(pn::step(g.shown, wp == VK_LEFT ? -1 : 1));
        }
        return 0;
    case WM_TIMER:
        if (wp == kSecond) {
            ++g.ticks;
            if (!g.clock) {
                if (g.drag == Spot::none) {
                    const bool had = g.sound.has_value();
                    g.sound = st::endpoint(false); // the volume keys and other programs change it too
                    if (had != g.sound.has_value()) {
                        fit();
                    }
                }
                if (g.ticks % 3 == 0) {
                    read_online();
                }
            }
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case kRadioDone:
        g.radio_busy = false;
        {
            const std::lock_guard guard(g.lock);
            g.radios = g.radios_read;
        }
        read_wifi();
        fit();
        return 0;
    case kWifiEvent:
        wifi_event(static_cast<unsigned>(wp), static_cast<unsigned long>(lp));
        return 0;
    case kEvents:
        if (g.clock && wp == pn::events::ticket(g.shown)) {
            g.events = pn::events::take(g.shown);
            fit();
        }
        return 0;
    case kBright:
        g.brightness = lp != 0 ? std::optional<int>(static_cast<int>(wp)) : std::nullopt;
        fit();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && !g.busy && !g.stay) {
            DestroyWindow(h);
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        pn::bright::stop();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

/// Our taskbar on one screen, as its window lies.
struct Bar {
    HMONITOR screen = nullptr;
    RECT at{};
    bool found = false, shown = false;
};

BOOL CALLBACK find_bar(HWND window, LPARAM out) {
    wchar_t name[64] = {};
    RECT r{};
    auto& bar = *reinterpret_cast<Bar*>(out);
    // a dock that a window lies under is out of the way and unseen, but still says where its middle is
    if (GetClassNameW(window, name, static_cast<int>(std::size(name))) != 0 && std::wstring_view(name) == L"WinCppTaskbar" && GetWindowRect(window, &r) &&
        MonitorFromWindow(window, MONITOR_DEFAULTTONULL) == bar.screen && (!bar.found || r.top < bar.at.top)) {
        bar.at = r;
        bar.found = true;
        bar.shown = IsWindowVisible(window) != FALSE;
    }
    return TRUE;
}

/// Where the window's lower right corner goes on the screen the pointer is on: above the taskbar, at the screen's
/// right edge. Above a floating dock, which does not reach the screen's edges, the window stands in the middle of
/// the dock, as the Start menu does.
POINT corner_now() {
    POINT at{};
    GetCursorPos(&at);
    Bar bar;
    bar.screen = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(bar.screen, &info);
    EnumWindows(find_bar, reinterpret_cast<LPARAM>(&bar));
    const LONG edge = info.rcWork.right - px(12);
    // a floating dock takes no room of the work area: its window says where it is
    const LONG top = bar.found && bar.shown ? std::min(info.rcWork.bottom, bar.at.top) : info.rcWork.bottom;
    const bool dock = bar.found && bar.at.left > info.rcMonitor.left + px(24) && bar.at.right < info.rcMonitor.right - px(24);
    const LONG right = dock ? std::min(edge, (bar.at.left + bar.at.right + px(kWidth)) / 2) : edge;
    return {right, top - px(12)};
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    apply_configured_language();
    std::wstring_view rest = arguments != nullptr ? arguments : L"";
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find(L' '), rest.size());
        const std::wstring_view word = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        if (word == L"--clock") {
            g.clock = true;
        } else if (word == L"--stay") {
            g.stay = true;
        } else if (!word.empty()) {
            info(nullptr, t(Text::qp_usage));
            return 2;
        }
    }
    if (const HWND open = FindWindowW(kClass, nullptr)) {
        PostMessageW(open, WM_CLOSE, 0, 0); // the click that opened it closes it
        return 0;
    }
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED);
    WNDCLASSW wc = {};
    wc.style = CS_DBLCLKS; // a double click on a day of the calendar
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon();
    wc.lpszClassName = kClass;
    if (RegisterClassW(&wc) == 0) {
        return 1;
    }
    g.corner = corner_now();
    g.notices = our_program(L"notify", L"wincpp-notify.exe");
    g.main = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kClass, std::wstring(t(Text::qp_title)).c_str(), WS_POPUP, g.corner.x - px(kWidth), g.corner.y - px(200), px(kWidth), px(200), nullptr,
        nullptr, instance, nullptr);
    if (g.main == nullptr) {
        return 1;
    }
    g.big = make_font(font_face(current_style()), 26, FW_SEMIBOLD);
    g.strong = make_font(font_face(current_style()), 10, FW_SEMIBOLD);
    if (g.clock) {
        wchar_t first[4] = {};
        g.first_weekday = GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK, first, static_cast<int>(std::size(first))) > 0 ? std::clamp(first[0] - L'0', 0, 6) : 0;
        g.trial = g.stay && GetEnvironmentVariableW(L"WINCPP_PANEL_TRIAL", nullptr, 0) != 0;
        show_month(this_month());
    } else {
        g.sound = st::endpoint(false);
        g.network = wil::CoCreateInstanceNoThrow<INetworkListManager>(CLSID_NetworkListManager);
        read_online();
        g.wifi_there = st::wifi_present();
        if (g.wifi_there) {
            st::wifi_watch(g.main, kWifiEvent);
            st::wifi_scan();
        }
        read_wifi();
        radio_job({});
        pn::bright::start(g.main, kBright);
    }
    fit();
    SetTimer(g.main, kSecond, 1000, nullptr);
    ShowWindow(g.main, g.stay ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (!g.stay) {
        SetForegroundWindow(g.main);
    }
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
