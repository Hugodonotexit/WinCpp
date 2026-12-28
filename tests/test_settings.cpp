#include <catch2/catch_test_macros.hpp>

#include <climits>
#include <cstring>
#include <iterator>
#include <optional>

#include "setapps.h"
#include "setmenu.h"
#include "setdisplay.h"
#include "setmodel.h"
#include "setnet.h"
#include "setradio.h"
#include "setregion.h"
#include "setsecurity.h"
#include "settweaks.h"
#include "setwifi.h"

#include <wincpp/ui/ui.h>

using namespace wincpp::settings;

TEST_CASE("a page is found by its name or by Windows' address", "[settings]") {
    CHECK(page_for(L"") == Page::personalization);
    CHECK(page_for(L"apps") == Page::apps);
    CHECK(page_for(L"  About ") == Page::about);
    CHECK(page_for(L"ms-settings:appsfeatures") == Page::apps);
    CHECK(page_for(L"ms-settings:appsfeatures-app") == Page::apps);
    CHECK(page_for(L"\"ms-settings:personalization-colors\"") == Page::personalization);
    CHECK(page_for(L"MS-SETTINGS:ABOUT") == Page::about);
    CHECK(page_for(L"--about") == Page::about);
    CHECK(page_for(L"ms-settings:taskbar") == Page::taskbar);
    CHECK(page_for(L"ms-settings:personalization-taskbar") == Page::taskbar);
    CHECK(page_for(L"ms-settings:") == Page::personalization); // Win+I
    CHECK(page_for(L"ms-settings:no-such-page") == Page::personalization);
    CHECK(page_for(L"C:\\Windows\\ImmersiveControlPanel\\SystemSettings.exe") == Page::personalization);
}

TEST_CASE("a setting is found by the words of its name and its page", "[settings]") {
    const std::vector<Setting> all = {{L"Real-time protection", L"Security", Page::security}, {L"Scale", L"Display", Page::display}, {L"Night light", L"Display", Page::display},
        {L"Protection", L"Security", Page::security}, {L"\u00C9cran", L"Affichage", Page::display}};
    CHECK(find_settings(all, L"").empty());
    CHECK(find_settings(all, L"   ").empty());
    CHECK(find_settings(all, L"nothing like it").empty());
    CHECK(find_settings(all, L"LIGHT night") == std::vector<std::size_t>{2}); // any order, any case
    CHECK(find_settings(all, L"protection") == std::vector<std::size_t>{3, 0}); // the name that begins with it first
    CHECK(find_settings(all, L"display scale") == std::vector<std::size_t>{1}); // one word of the page
    CHECK(find_settings(all, L"display") == std::vector<std::size_t>{1, 2});
    CHECK(find_settings(all, L"ecran") == std::vector<std::size_t>{4}); // without its accent
    CHECK(page_for(L"ms-settings:startupapps") == Page::startup);
}

TEST_CASE("where a program's icon lies", "[settings]") {
    CHECK(split_icon(L"C:\\a b\\x.exe,3") == IconPlace{L"C:\\a b\\x.exe", 3});
    CHECK(split_icon(L"\"C:\\a\\x.exe\",-101") == IconPlace{L"C:\\a\\x.exe", -101});
    CHECK(split_icon(L" C:\\a\\x.ico ") == IconPlace{L"C:\\a\\x.ico", 0});
    CHECK(split_icon(L"C:\\a, b\\x.ico") == IconPlace{L"C:\\a, b\\x.ico", 0}); // a comma of the name
    CHECK_FALSE(split_icon(L""));
    CHECK_FALSE(split_icon(L",0"));
    CHECK_FALSE(split_icon(L"\\\\server\\share\\x.exe,0"));
}

TEST_CASE("back and forward go through the places a window was at", "[settings]") {
    History h{Place{}}; // opened on the home grid
    CHECK((!h.can_back() && !h.can_forward()));
    CHECK((!h.back() && !h.forward()));
    h.go(Page::sound);
    h.go(Page::sound); // where it is already: nothing to go back to twice
    h.go(Page::about);
    CHECK(h.current() == Place(Page::about));
    REQUIRE(h.back());
    CHECK(h.current() == Place(Page::sound));
    REQUIRE(h.back());
    CHECK(h.current() == Place{});
    CHECK(!h.can_back());
    REQUIRE(h.forward());
    CHECK(h.current() == Place(Page::sound));
    h.go(Place{}); // somewhere new: the way forward to About is forgotten
    CHECK(!h.can_forward());
    REQUIRE(h.back());
    CHECK(h.current() == Place(Page::sound));
}

TEST_CASE("a switch is a number with a meaning", "[settings]") {
    // AppsUseLightTheme: dark mode is on when the number is 0; without the value Windows is light
    CHECK(toggle_on(0U, 0, 1));
    CHECK_FALSE(toggle_on(1U, 0, 1));
    CHECK_FALSE(toggle_on(std::nullopt, 0, 1));
    CHECK(toggle_on(std::nullopt, 1, 1)); // transparency: on by default
    CHECK_FALSE(toggle_on(7U, 1, 1));
    CHECK(toggle_value(true, 0) == 0);
    CHECK(toggle_value(false, 0) == 1);
    CHECK(toggle_value(true, 1) == 1);
    CHECK(toggle_value(false, 1) == 0);
}

TEST_CASE("rows become the cards of Windows 11", "[settings]") {
    Row drive{RowKind::info, L"Drive", L"1 GB", false, true, 0};
    drive.fill = 0.5F;
    Row combo{RowKind::choice, L"Scale", L"100%", false, true, 3};
    combo.picture = L'x';
    combo.combo = true;
    Row network{RowKind::choice, L"Home", L"Saved", false, true, 4};
    network.picture = L'x';
    const std::vector<Row> rows = as_cards({{RowKind::header, L"H", L"", false, true, 0}, {RowKind::info, L"A", L"1", false, true, 0}, {RowKind::info, L"B", L"2", false, true, 0},
        {RowKind::info, L"C", L"3", false, true, 0}, drive, {RowKind::action, L"Do", L"detail", false, true, 2}, combo, network});
    // facts that follow each other are one card without gaps
    CHECK_FALSE(rows[1].joins_above);
    CHECK(rows[1].joins_below);
    CHECK((rows[2].joins_above && rows[2].joins_below));
    CHECK(rows[3].joins_above);
    CHECK_FALSE(rows[3].joins_below);
    CHECK(row_top(rows, 2) == row_top(rows, 1) + 48);
    CHECK(row_at(rows, row_top(rows, 2) - 1) == 1U);
    CHECK(row_at(rows, row_top(rows, 2)) == 2U);
    CHECK_FALSE(rows[4].joins_above); // a bar needs a card of its own
    CHECK(row_height(rows[4]) == 68);
    CHECK(row_height(rows[0]) == 40);
    // the detail goes under the name, but what a list holds stays in its box
    CHECK((rows[5].hint == L"detail" && rows[5].value.empty()));
    CHECK((rows[6].hint.empty() && rows[6].value == L"100%"));
    CHECK((rows[7].hint == L"Saved" && rows[7].value.empty()));

    CHECK(cards_span(648) == std::pair{24, 624});
    CHECK(cards_span(1600) == std::pair{300, 1300}); // wide: in the middle
    CHECK(cards_span(10) == std::pair{24, 24});
}

TEST_CASE("rows are found where they are drawn", "[settings]") {
    const std::vector<Row> rows = {{RowKind::header, L"A", L"", false, true, 0}, {RowKind::toggle, L"B", L"", false, true, 5}, {RowKind::info, L"C", L"x", false, true, 0},
        {RowKind::action, L"D", L"", false, false, 6}, {RowKind::choice, L"E", L"", false, true, 7}};
    CHECK(content_height(rows) == 40 + 4 * 48 + 5 * 4);
    // the page's name goes before rows that do not start with it, once
    const std::size_t before = rows.size();
    const std::vector<Row> named = with_title(std::vector<Row>(rows.begin(), rows.end()), L"A page of its own");
    REQUIRE(named.size() == before + 1);
    CHECK(named.front().kind == RowKind::header);
    CHECK(named.front().label == L"A page of its own");
    CHECK(with_title(named, L"A page of its own").size() == before + 1);
    CHECK(with_title({}, L"Empty").size() == 1);
    CHECK(named.front().below == 0); // a header follows
    const std::vector<Row> close = with_title({{RowKind::info, L"C", L"x", false, true, 0}}, L"P");
    CHECK(row_top(close, 1) == 44 + close.front().below);
    CHECK(row_at(close, row_top(close, 1)) == 1U);
    CHECK_FALSE(row_at(close, row_top(close, 1) - 1));
    CHECK(row_top(rows, 0) == 0);
    CHECK(row_top(rows, 1) == 44);
    CHECK(row_top(rows, 2) == 96);
    CHECK(row_at(rows, 0) == 0U);
    CHECK(row_at(rows, 39) == 0U);
    CHECK_FALSE(row_at(rows, 41)); // the gap between two rows
    CHECK(row_at(rows, 44) == 1U);
    CHECK(row_at(rows, 91) == 1U);
    CHECK_FALSE(row_at(rows, -1));
    CHECK_FALSE(row_at(rows, 5000));
    CHECK_FALSE(row_at({}, 10));

    CHECK(clickable(rows[1]));
    CHECK_FALSE(clickable(rows[0]));
    CHECK_FALSE(clickable(rows[2]));
    CHECK_FALSE(clickable(rows[3])); // switched off

    // the arrow keys step over what cannot be clicked
    CHECK(next_clickable(rows, std::nullopt, 1) == 1U);
    CHECK(next_clickable(rows, 1U, 1) == 4U);
    CHECK(next_clickable(rows, 4U, 1) == 4U);
    CHECK(next_clickable(rows, 4U, -1) == 1U);
    CHECK(next_clickable(rows, 1U, -1) == 1U);
    CHECK(next_clickable(rows, std::nullopt, -1) == 4U);
    CHECK_FALSE(next_clickable({}, std::nullopt, 1));

    CHECK(clamp_scroll(-5, 1000, 300) == 0);
    CHECK(clamp_scroll(900, 1000, 300) == 700);
    CHECK(clamp_scroll(50, 200, 300) == 0); // everything fits
}

TEST_CASE("only programs a user can remove are listed, each once, by name", "[settings]") {
    std::vector<RawApp> raw(8);
    raw[0] = {L"k0", L"Zebra", L"Zoo Ltd", L"2.0", L"\"C:\\z\\un.exe\"", L"", 2048, false, false};
    raw[1] = {L"k1", L"apple", L"", L"1.0", L"MsiExec.exe /X{1}", L"", 0, false, true};
    raw[2] = {L"k2", L"", L"x", L"1", L"un.exe", L"", 0, false, false};                 // no name
    raw[3] = {L"k3", L"No uninstaller", L"x", L"1", L"  ", L"", 0, false, false};
    raw[4] = {L"k4", L"Driver part", L"x", L"1", L"un.exe", L"", 0, true, false};        // a system component
    raw[5] = {L"k5", L"Update KB1", L"x", L"1", L"un.exe", L"Zebra", 0, false, false};   // belongs to another entry
    raw[6] = {L"k6", L"ZEBRA", L"Zoo Ltd", L"2.0", L"\"C:\\z32\\un.exe\"", L"", 0, false, false}; // the 32-bit view of the same
    raw[7] = {L"k7", L"Zebra", L"Zoo Ltd", L"3.0", L"un3.exe", L"", 0, false, false};    // another version is another program
    const auto apps = installed_apps(raw);
    REQUIRE(apps.size() == 3);
    CHECK(apps[0].name == L"apple");
    CHECK(apps[0].per_user);
    CHECK(apps[1] == App{L"Zebra", L"Zoo Ltd", L"2.0", L"\"C:\\z\\un.exe\"", 2048, false});
    CHECK(apps[2].version == L"3.0");
    CHECK(installed_apps({}).empty());

    CHECK(app_details(apps[1], L',') == L"2.0 \x00B7 Zoo Ltd \x00B7 2 MB");
    CHECK(app_details(apps[0], L'.') == L"1.0");
    CHECK(app_details({L"x", L"", L"", L"u", 3 * 1024 * 1024 / 2, false}, L',') == L"1,5 GB");
    CHECK(app_details({L"x", L"", L"", L"u", 500, false}, L'.') == L"500 KB");
    CHECK(app_details({L"x", L"", L"", L"u", 0, false}, L'.').empty());
}

TEST_CASE("an uninstall command is split into its program and the rest", "[settings]") {
    CHECK(split_command(L"\"C:\\Program Files\\App\\un.exe\" /S /x") == Command{L"C:\\Program Files\\App\\un.exe", L"/S /x"});
    CHECK(split_command(L"\"C:\\a\\un.exe\"") == Command{L"C:\\a\\un.exe", L""});
    CHECK(split_command(L"MsiExec.exe /X{AAAA-BBBB}") == Command{L"MsiExec.exe", L"/X{AAAA-BBBB}"});
    CHECK(split_command(L"C:\\Program Files\\App\\Uninstall.EXE --force") == Command{L"C:\\Program Files\\App\\Uninstall.EXE", L"--force"});
    CHECK(split_command(L"  C:\\a\\un.exe  ") == Command{L"C:\\a\\un.exe", L""});
    CHECK(split_command(L"C:\\a\\my.exe.config\\un.exe /S") == Command{L"C:\\a\\my.exe.config\\un.exe", L"/S"}); // ".exe" inside a name
    CHECK(split_command(L"rundll32 shell32.dll,Control_RunDLL") == Command{L"rundll32", L"shell32.dll,Control_RunDLL"});
    CHECK_FALSE(split_command(L""));
    CHECK_FALSE(split_command(L"   "));
    CHECK_FALSE(split_command(L"\"C:\\never closed"));
    CHECK_FALSE(split_command(L"\"\" /S"));
    CHECK_FALSE(split_command(std::wstring(9000, L'a')));
}

TEST_CASE("settings: sound and power addresses open their pages") {
    CHECK(page_for(L"sound") == Page::sound);
    CHECK(page_for(L"ms-settings:sound-devices") == Page::sound);
    CHECK(page_for(L"ms-settings:apps-volume") == Page::sound); // not the Apps page
    CHECK(page_for(L"ms-settings:powersleep") == Page::power);
    CHECK(page_for(L"ms-settings:batterysaver") == Page::power);
    CHECK(page_for(L"ms-settings:storagesense") == Page::storage);
    CHECK(page_for(L"power") == Page::power);
}

TEST_CASE("settings: a slider's level follows the pointer and stays in range") {
    CHECK(slider_level(100, 100, 300) == 0.0F);
    CHECK(slider_level(200, 100, 300) == 0.5F);
    CHECK(slider_level(300, 100, 300) == 1.0F);
    CHECK(slider_level(-5000, 100, 300) == 0.0F);
    CHECK(slider_level(5000, 100, 300) == 1.0F);
    CHECK(slider_level(50, 300, 300) == 0.0F); // no track at all
    CHECK(slider_level(50, 300, 100) == 0.0F);
    Row row{RowKind::slider, L"Volume", L"", false, true, 7, 0.4F};
    CHECK(clickable(row));
    row.enabled = false;
    CHECK_FALSE(clickable(row));
}

TEST_CASE("settings: battery state from Windows' three bytes") {
    CHECK(battery_info(1, 128, 255) == BatteryInfo{});                         // a desktop
    CHECK(battery_info(1, 255, 50) == BatteryInfo{});                          // unknown
    CHECK(battery_info(0, 0, 73) == BatteryInfo{Battery::on_battery, 73});
    CHECK(battery_info(1, 8, 100) == BatteryInfo{Battery::plugged_in, 100});   // charging
    CHECK(battery_info(255, 1, 40) == BatteryInfo{Battery::on_battery, 40});   // source unknown: not claimed as mains
    CHECK(battery_info(0, 2, 255) == BatteryInfo{});                           // percentage unknown
}

TEST_CASE("settings: screen-off and sleep times") {
    CHECK(duration_of(0) == Duration{});
    CHECK(duration_of(300) == Duration{5, false});
    CHECK(duration_of(3600) == Duration{1, true});
    CHECK(duration_of(7200) == Duration{2, true});
    CHECK(duration_of(20) == Duration{1, false}); // never shown as "0 min", which would read as never
    CHECK(timeout_index(600) == std::optional<std::size_t>(4));
    CHECK(timeout_index(0) == std::optional<std::size_t>(std::size(kTimeouts) - 1));
    CHECK_FALSE(timeout_index(601).has_value());
    for (const std::uint32_t seconds : kTimeouts) {
        CHECK((seconds == 0 || seconds >= 60)); // nothing offered that blanks the screen at once
    }
}

TEST_CASE("settings: sizes") {
    CHECK(format_size(500ULL << 30, L'.') == L"500.0 GB");
    CHECK(format_size(2ULL << 40, L',') == L"2,00 TB");
    CHECK(format_size(300ULL << 20, L'.') == L"300 MB");
    CHECK(format_size(0, L'.') == L"0 MB");
    CHECK(format_size(~0ULL, L'.').ends_with(L" TB"));
}

TEST_CASE("settings: only temporary files older than a day are cleaned") {
    constexpr std::uint64_t kHour = 3600ULL * 10'000'000, kNow = 1000 * kHour;
    CHECK(temp_file_is_old(kNow - 25 * kHour, kNow));
    CHECK_FALSE(temp_file_is_old(kNow - 23 * kHour, kNow));
    CHECK_FALSE(temp_file_is_old(kNow, kNow));
    CHECK_FALSE(temp_file_is_old(kNow + 100 * kHour, kNow)); // a file from the future is left alone
    CHECK_FALSE(temp_file_is_old(0, 0));
}

TEST_CASE("settings: display and network addresses open their pages") {
    CHECK(page_for(L"ms-settings:display") == Page::display);
    CHECK(page_for(L"ms-settings:display-advanced") == Page::display);
    CHECK(page_for(L"ms-settings:screenrotation") == Page::display);
    CHECK(page_for(L"ms-settings:network-status") == Page::network);
    CHECK(page_for(L"network") == Page::network);
}

TEST_CASE("settings: resolutions largest first, keeping the refresh rate where it exists") {
    const Mode all[] = {{1920, 1080, 60}, {1920, 1080, 144}, {1280, 720, 60}, {2560, 1440, 60}, {2560, 1440, 120}, {1920, 1080, 60}};
    const auto found = resolutions(all);
    REQUIRE(found.size() == 3);
    CHECK(found[0] == std::pair<std::uint32_t, std::uint32_t>(2560, 1440));
    CHECK(found[2] == std::pair<std::uint32_t, std::uint32_t>(1280, 720));
    CHECK(with_resolution(all, {2560, 1440, 120}, 1920, 1080) == Mode{1920, 1080, 144}); // no 120 Hz there: its highest
    CHECK(with_resolution(all, {1920, 1080, 60}, 2560, 1440) == Mode{2560, 1440, 60});
    CHECK(rates_at(all, 1920, 1080) == std::vector<std::uint32_t>{60, 144});
    CHECK(rates_at(all, 800, 600).empty());
    CHECK(resolutions({}).empty());
    CHECK(with_resolution({}, {1920, 1080, 60}, 800, 600) == Mode{800, 600, 60});
}

TEST_CASE("settings: a quarter turn swaps width and height") {
    CHECK(turned({1920, 1080, 60}, 0, 1) == Mode{1080, 1920, 60});
    CHECK(turned({1920, 1080, 60}, 0, 2) == Mode{1920, 1080, 60});
    CHECK(turned({1080, 1920, 60}, 3, 0) == Mode{1920, 1080, 60});
    CHECK(turned({1080, 1920, 60}, 1, 3) == Mode{1080, 1920, 60});
}

TEST_CASE("settings: scale steps count from the recommended one") {
    CHECK(scale_percent(-1, -1) == std::optional<std::uint32_t>(100)); // a 1080p laptop: 125% recommended
    CHECK(scale_percent(-1, 0) == std::optional<std::uint32_t>(125));
    CHECK(scale_percent(-1, 3) == std::optional<std::uint32_t>(200));
    CHECK_FALSE(scale_percent(-1, 99).has_value());
    CHECK_FALSE(scale_percent(0, -1).has_value());
    CHECK_FALSE(scale_percent(INT_MIN, INT_MAX).has_value());
}

TEST_CASE("settings: HDR needs support and no forced-off bit") {
    CHECK_FALSE(hdr_state(0).has_value());
    CHECK(hdr_state(1) == std::optional<bool>(false));
    CHECK(hdr_state(3) == std::optional<bool>(true));
    CHECK_FALSE(hdr_state(1 | 8).has_value());
}

TEST_CASE("settings: a network card's status") {
    Adapter a;
    a.ipv4 = {{{192, 168, 1, 5}, 24}};
    CHECK(status(a) == NetStatus::not_connected);
    a.up = true;
    CHECK(status(a) == NetStatus::connected);
    a.internet = true;
    CHECK(status(a) == NetStatus::internet);
    a.internet = false;
    CHECK(status(a) == NetStatus::no_internet);
    a.ipv4 = {{{169, 254, 3, 4}, 16}};
    CHECK(status(a) == NetStatus::no_address);
    a.ipv6 = {L"2001:db8::1"};
    CHECK(status(a) == NetStatus::no_internet); // it has an address after all
    a.ipv4.clear();
    a.ipv6.clear();
    CHECK(status(a) == NetStatus::no_internet);
}

TEST_CASE("settings: addresses, speeds and lists as text") {
    CHECK(ipv4_text({{192, 168, 1, 5}, 24}) == L"192.168.1.5/24");
    const std::uint8_t mac[] = {0xA4, 0x5E, 0x60, 0x01, 0x02, 0x0F, 1, 2, 3, 4};
    CHECK(mac_text({mac, 6}) == L"A4:5E:60:01:02:0F");
    CHECK(mac_text(mac).size() == 23); // eight bytes at most
    CHECK(mac_text({}).empty());
    CHECK_FALSE(link_speed(0, L'.').has_value());
    CHECK_FALSE(link_speed(999'999, L'.').has_value());
    CHECK(link_speed(866'000'000, L'.') == std::optional(std::pair<std::wstring, bool>(L"866", false)));
    CHECK(link_speed(2'500'000'000, L',') == std::optional(std::pair<std::wstring, bool>(L"2,5", true)));
    CHECK(link_speed(1'000'000'000, L'.') == std::optional(std::pair<std::wstring, bool>(L"1", true)));
    const std::wstring two[] = {L"1.1.1.1", L"8.8.8.8"};
    CHECK(joined(two) == L"1.1.1.1, 8.8.8.8");
    CHECK(joined({}) == L"\x2014");
}

TEST_CASE("settings: Wi-Fi addresses open the Wi-Fi page, not Network") {
    CHECK(page_for(L"ms-settings:network-wifi") == Page::wifi);
    CHECK(page_for(L"ms-settings:network-wifisettings") == Page::wifi);
    CHECK(page_for(L"wifi") == Page::wifi);
    CHECK(page_for(L"ms-settings:network-ethernet") == Page::network);
}

TEST_CASE("settings: Wi-Fi security is read from authentication and cipher") {
    using namespace dot11;
    CHECK(security_of(false, kAuthOpen, kCipherNone) == std::optional(Security{SecurityKind::open}));
    CHECK(security_of(true, kAuthOpen, kCipherWep) == std::optional(Security{SecurityKind::wep}));
    CHECK(security_of(true, kAuthSharedKey, kCipherWep40) == std::optional(Security{SecurityKind::wep, true}));
    CHECK(security_of(true, kAuthRsnaPsk, kCipherCcmp) == std::optional(Security{SecurityKind::wpa2}));
    CHECK(security_of(true, kAuthWpaPsk, kCipherTkip) == std::optional(Security{SecurityKind::wpa, false, true}));
    CHECK(security_of(true, kAuthWpa3Sae, kCipherCcmp) == std::optional(Security{SecurityKind::wpa3}));
    CHECK(security_of(true, kAuthOwe, kCipherCcmp) == std::optional(Security{SecurityKind::owe}));
    CHECK_FALSE(security_of(true, kAuthRsna, kCipherCcmp).has_value()); // a company network
    CHECK_FALSE(security_of(true, kAuthOpen, kCipherCcmp).has_value()); // secured, but not in a way known here: not joined as open
    CHECK_FALSE(security_of(true, 12345, 0).has_value());
    CHECK_FALSE(needs_key(Security{SecurityKind::open}));
    CHECK_FALSE(needs_key(Security{SecurityKind::owe}));
    CHECK(needs_key(Security{SecurityKind::wpa3}));
}

TEST_CASE("settings: a Wi-Fi key is checked before Windows sees it") {
    const Security wpa2{SecurityKind::wpa2}, wep{SecurityKind::wep};
    CHECK(check_key(wpa2, L"1234567") == KeyCheck::bad_password);
    CHECK(check_key(wpa2, L"12345678") == KeyCheck::pass_phrase);
    CHECK(check_key(wpa2, std::wstring(63, L'a')) == KeyCheck::pass_phrase);
    CHECK(check_key(wpa2, std::wstring(64, L'a')) == KeyCheck::network_key);
    CHECK(check_key(wpa2, std::wstring(64, L'z')) == KeyCheck::bad_password);
    CHECK(check_key(wpa2, L"\x043F\x0430\x0440\x043E\x043B\x044C" L"12") == KeyCheck::bad_password); // not Latin
    CHECK(check_key(Security{SecurityKind::wpa3}, std::wstring(64, L'a')) == KeyCheck::bad_password);
    CHECK(check_key(wep, L"abcde") == KeyCheck::network_key);
    CHECK(check_key(wep, L"0123456789") == KeyCheck::network_key);
    CHECK(check_key(wep, L"abcdef") == KeyCheck::bad_wep);
    CHECK(check_key(Security{SecurityKind::open}, L"anything") == KeyCheck::none);
}

TEST_CASE("settings: a Wi-Fi profile escapes every text and carries the name as hex") {
    const std::vector<std::uint8_t> ssid = {'a', '<', 'b'};
    const std::wstring x = profile_xml(L"a<b", ssid, Security{SecurityKind::wpa2}, L"p&ss</keyMaterial><x>", KeyCheck::pass_phrase);
    CHECK(x.find(L"<hex>613C62</hex><name>a&lt;b</name>") != std::wstring::npos);
    CHECK(x.find(L"<keyMaterial>p&amp;ss&lt;/keyMaterial&gt;&lt;x&gt;</keyMaterial>") != std::wstring::npos);
    CHECK(x.find(L"<authentication>WPA2PSK</authentication><encryption>AES</encryption>") != std::wstring::npos);
    CHECK(x.find(L"<keyType>passPhrase</keyType>") != std::wstring::npos);
    CHECK(x.find(L"<x>") == std::wstring::npos);
    const std::wstring open = profile_xml(L"open", {'o'}, Security{SecurityKind::open}, L"", KeyCheck::none);
    CHECK(open.find(L"sharedKey") == std::wstring::npos);
    CHECK(open.find(L"<encryption>none</encryption>") != std::wstring::npos);
    const std::wstring wep = profile_xml(L"old", {'o'}, Security{SecurityKind::wep, true}, L"abcde", KeyCheck::network_key);
    CHECK(wep.find(L"<authentication>shared</authentication><encryption>WEP</encryption>") != std::wstring::npos);
    CHECK(wep.find(L"<keyType>networkKey</keyType>") != std::wstring::npos);
    CHECK(wep.find(L"<keyIndex>0</keyIndex>") != std::wstring::npos);
    CHECK(xml_escape(L"a\"b'c\x01\td") == L"a&quot;b&apos;c\td");
}

TEST_CASE("settings: the Wi-Fi list has one entry per network, the connected one first") {
    const auto net = [](const char* name, unsigned quality, bool connected, bool saved, std::uint8_t adapter) {
        Network n;
        n.ssid.assign(name, name + strlen(name));
        n.name.assign(name, name + strlen(name));
        n.quality = quality;
        n.connected = connected;
        if (saved) {
            n.profile = n.name;
        }
        n.adapter[0] = adapter;
        return n;
    };
    const auto out = tidy({net("a", 40, false, true, 1), net("a", 90, false, false, 2), net("", 99, false, false, 1), net("b", 20, true, true, 1), net("b", 20, false, false, 2), net("c", 60, false, false, 1)});
    REQUIRE(out.size() == 3);
    CHECK(out[0].name == L"b");
    CHECK(out[0].connected);
    CHECK(out[0].adapter[0] == 1); // the adapter that is connected
    CHECK(out[1].name == L"a");
    CHECK(out[1].quality == 90);
    CHECK(out[1].profile.has_value()); // keeps its saved profile although the stronger entry had none
    CHECK(out[1].adapter[0] == 2);     // the adapter with the better signal
    CHECK(out[2].name == L"c");
    CHECK(tidy({}).empty());
}

TEST_CASE("settings: Bluetooth addresses open the Bluetooth page") {
    CHECK(page_for(L"ms-settings:bluetooth") == Page::bluetooth);
    CHECK(page_for(L"ms-settings:connecteddevices") == Page::bluetooth);
    CHECK(page_for(L"ms-settings:network-airplanemode") == Page::bluetooth);
}

TEST_CASE("settings: Bluetooth devices, connected first, then by name") {
    const auto out = sorted_devices({{L"1", L"zeta"}, {L"2", L"Alpha"}, {L"3", L"  "}, {L"4", L"mouse", true}, {L"5", L"beta"}, {L"6", L""}});
    REQUIRE(out.size() == 4);
    CHECK(out[0].name == L"mouse");
    CHECK(out[1].name == L"Alpha");
    CHECK(out[2].name == L"beta");
    CHECK(out[3].name == L"zeta");
    CHECK(sorted_devices({}).empty());
}

TEST_CASE("settings: airplane mode is every radio off") {
    CHECK_FALSE(airplane_of({}).has_value());
    CHECK(airplane_of({false, false}) == std::optional<bool>(true));
    CHECK(airplane_of({false, true}) == std::optional<bool>(false));
}

TEST_CASE("settings: a Bluetooth device's address is found in its id and in a sound driver's path") {
    using namespace wincpp::settings;
    CHECK(bt_address(L"Bluetooth#Bluetooth00:1a:7d:da:71:13-a1:b2:c3:d4:e5:f6") == L"A1B2C3D4E5F6");
    CHECK(bt_address(L"Bluetooth#Bluetooth00:1a:7d:da:71:13-A1B2C3D4E5F6") == L"A1B2C3D4E5F6");
    CHECK(bt_address(L"no address here").empty());
    CHECK(bt_address(L"x-a1:b2:c3:d4:e5").empty());       // too short
    CHECK(bt_address(L"x-a1:b2:c3:d4:e5:zz").empty());    // not hex
    CHECK(bt_address(L"").empty());

    const wchar_t* path = LR"({2}.\\?\bthenum#{0000110b-0000-1000-8000-00805f9b34fb}_vid&0001004c_pid&200a#7&2a3b&0&a1b2c3d4e5f6_c00000000#{6994ad04-93ef-11d0-a3cc-00a0c9223196}\snk)";
    CHECK(path_has_address(path, L"A1B2C3D4E5F6"));
    CHECK(!path_has_address(path, L"A1B2C3D4E5F7"));
    CHECK(!path_has_address(L"...&0&FFA1B2C3D4E5F6_c0", L"A1B2C3D4E5F6")); // part of a longer number
    CHECK(!path_has_address(L"...&0&A1B2C3D4E5F600_c0", L"A1B2C3D4E5F6"));
    CHECK(path_has_address(L"A1B2C3D4E5F6", L"A1B2C3D4E5F6"));
    CHECK(!path_has_address(path, L""));
    CHECK(!path_has_address(L"short", L"A1B2C3D4E5F6"));
}

TEST_CASE("settings: the record of updates names apps plainly and folds repeats") {
    using namespace wincpp::settings;
    CHECK(update_title(L"9WZDNCRFJ3TJ-4DF9E0F8.Netflix") == L"Netflix");
    CHECK(update_title(L"9NVMNJCR03XV-9426MICRO-STARINTERNATION.MSICenter") == L"MSICenter");
    CHECK(update_title(L"9NVMNJCR03XV-Plain") == L"Plain");
    CHECK(update_title(L"9NVMNJCR03XV-") == L"9NVMNJCR03XV-");
    CHECK(update_title(L"INTERNATIONA-L.Device") == L"INTERNATIONA-L.Device"); // no digit: not a Store id
    CHECK(update_title(L"2026-12 Cumulative Update (KB5072033)") == L"2026-12 Cumulative Update (KB5072033)");

    const std::vector<PastUpdate> record{
        {L"Defender - KB2267602 (Version 1.421.3.0) - Current", L"28.12.", true},
        {L"9WZDNCRFJ3TJ-4DF9E0F8.Netflix", L"27.12.", true},
        {L"Defender - KB2267602 (Version 1.421.2.0) - Current", L"26.12.", true},
        {L"Defender - KB2267602 (Version 1.421.1.0) - Current", L"25.12.", false},
        {L"Tool (x64)", L"24.12.", true},
    };
    const auto folded = fold_updates(record, 25);
    REQUIRE(folded.size() == 4);
    CHECK(folded[0].title == L"Defender - KB2267602 - Current");
    CHECK(folded[0].date == L"28.12.");
    CHECK(folded[0].times == 2);
    CHECK(folded[1].title == L"Netflix");
    CHECK(folded[2].title == L"Defender - KB2267602 (Version 1.421.1.0) - Current"); // the only failed one keeps its version
    CHECK(!folded[2].ok);
    CHECK(folded[3].title == L"Tool (x64)");
    CHECK(fold_updates(record, 1).size() == 1);
    CHECK(fold_updates(record, 1)[0].times == 2); // cut after counting
    CHECK(fold_updates({}, 5).empty());
}

TEST_CASE("settings: the home grid lays out its tiles and follows the arrow keys") {
    using namespace wincpp::settings;
    CHECK(wants_home(L""));
    CHECK(wants_home(L"  \"\" "));
    CHECK(!wants_home(L"sound"));
    CHECK(!wants_home(L"ms-settings:display"));

    CHECK(home_columns(900) == 4);
    CHECK(home_columns(660) == 3);
    CHECK(home_columns(640) == 2);
    CHECK(home_columns(300) == 1);
    CHECK(home_columns(0) == 1);
    CHECK(home_columns(5000) == 4);

    const auto boxes = home_layout(12, 900);
    REQUIRE(boxes.size() == 12);
    CHECK(boxes[0] == TileBox{24, 72, 204, 124});
    CHECK(boxes[3].x + boxes[3].w == 900 - 24); // the row fills the width between the margins
    CHECK(boxes[4].x == 24);
    CHECK(boxes[4].y == 72 + 124 + 12);
    CHECK(home_layout(0, 900).empty());
    CHECK(home_layout(3, -50).size() == 3); // an absurd width still gives tiles, not a crash

    CHECK(home_at(boxes, 30, 80) == 0);
    CHECK(home_at(boxes, boxes[5].x + 1, boxes[5].y + 1) == 5);
    CHECK(!home_at(boxes, 24 + 204 + 6, 80)); // in the gap
    CHECK(!home_at(boxes, 30, 20));           // in the heading
    CHECK(!home_at({}, 30, 80));

    const auto wide = home_plan(4, 11, 900, 700);
    REQUIRE(wide.facts.size() == 4);
    CHECK(wide.facts[0] == TileBox{24, 72, 204, 64});
    CHECK(wide.facts[3].y == 72);
    CHECK(wide.tiles[0] == TileBox{24, 72 + 64 + 12, 204, 124});
    const auto middle = home_plan(4, 11, 660, 900); // three columns of tiles, two of facts
    REQUIRE(middle.facts.size() == 4);
    CHECK(middle.facts[1].x + middle.facts[1].w == 660 - 24);
    CHECK(middle.facts[2].y == 72 + 64 + 12);
    CHECK(middle.tiles[0].y == 72 + 2 * (64 + 12));
    const auto low = home_plan(4, 11, 900, 500); // the tiles need the room
    CHECK(low.facts.empty());
    CHECK(low.tiles == home_layout(11, 900));
    CHECK(home_plan(4, 11, 300, 5000).facts.empty());
    CHECK(home_plan(0, 11, 900, 700).tiles == home_layout(11, 900));

    using K = HomeKey;
    CHECK(home_move(std::nullopt, K::down, 4, 12) == 0);
    CHECK(home_move(0, K::right, 4, 12) == 1);
    CHECK(home_move(3, K::right, 4, 12) == 3); // the end of a row
    CHECK(home_move(4, K::left, 4, 12) == 4);
    CHECK(home_move(1, K::down, 4, 12) == 5);
    CHECK(home_move(9, K::down, 4, 12) == 9);
    CHECK(home_move(1, K::up, 4, 12) == 1);
    CHECK(home_move(6, K::down, 4, 10) == 6);  // no tile below in a short last row
    CHECK(home_move(8, K::right, 4, 10) == 9);
    CHECK(home_move(9, K::right, 4, 10) == 9); // the last tile
    CHECK(home_move(40, K::left, 4, 12) == 0);
    CHECK(!home_move(0, K::left, 4, 0));
    CHECK(!home_move(0, K::left, 0, 5));
}

TEST_CASE("settings: what a pairing result means") {
    CHECK(pair_outcome(0) == PairOutcome::paired);
    CHECK(pair_outcome(3) == PairOutcome::already_paired);
    CHECK(pair_outcome(9) == PairOutcome::refused);
    CHECK(pair_outcome(17) == PairOutcome::needs_typed_pin);
    CHECK(pair_outcome(14) == PairOutcome::cancelled);
    CHECK(pair_outcome(19) == PairOutcome::failed);
    CHECK(pair_outcome(-1) == PairOutcome::failed); // an unknown number is never "paired"
    CHECK(pair_outcome(INT_MAX) == PairOutcome::failed);
}

TEST_CASE("settings: update and security addresses open their pages") {
    CHECK(page_for(L"ms-settings:windowsupdate") == Page::update);
    CHECK(page_for(L"ms-settings:windowsupdate-history") == Page::update);
    CHECK(page_for(L"ms-settings:windowsdefender") == Page::security);
    CHECK(page_for(L"security") == Page::security);
}

TEST_CASE("settings: one row per detection, with its latest action") {
    const auto event = [](const wchar_t* id, const wchar_t* action, const wchar_t* action_id) {
        return std::wstring(L"<Event xmlns='x'><EventData><Data Name='Detection ID'>") + id + L"</Data><Data Name='Detection Time'>2026-12-10T13:31:22Z</Data>"
            L"<Data Name='Threat Name'>Trojan:A&amp;B</Data><Data Name='Action ID'>" + action_id + L"</Data><Data Name='Action Name'>" + action
            + L"</Data><Data Name='Path'>file:_C:\\x.dll; process:_pid:4</Data></EventData></Event>";
    };
    const std::wstring events[] = {event(L"1", L"Quarantine", L"2"), event(L"1", L"Not Applicable", L"9"), event(L"2", L"Remove", L"3"), L"", L"<Event>broken", L"<Data Name='Detection ID'>"};
    const auto got = threats_from(events);
    REQUIRE(got.size() == 2);
    CHECK(got[0] == Threat{L"Trojan:A&B", L"2026-12-10", L"Quarantine", L"C:\\x.dll", true});
    CHECK_FALSE(got[1].quarantined);
    CHECK(threats_from({}).empty());
    std::vector<std::wstring> many;
    for (int i = 0; i < 30; ++i) {
        many.push_back(event(std::to_wstring(i).c_str(), L"Remove", L"3"));
    }
    CHECK(threats_from(many).size() == 8);
}

TEST_CASE("settings: what the Security Center's answers mean") {
    CHECK(health_of(0, 0) == Health::ok);
    CHECK(health_of(0, 1) == Health::attention);
    CHECK(health_of(-1, 0) == Health::unknown); // a failed call never reads as "OK"
    CHECK(smartscreen_on(std::nullopt, std::nullopt));
    CHECK(smartscreen_on(std::wstring(L"Warn"), std::nullopt));
    CHECK_FALSE(smartscreen_on(std::wstring(L"Off"), std::nullopt));
    CHECK_FALSE(smartscreen_on(std::nullopt, 0U));
    CHECK(smartscreen_on(std::nullopt, 1U));
}

TEST_CASE("settings: optional updates are installed only when picked") {
    const Update found[] = {{L"a", L"Security update"}, {L"b", L"Driver", true, true}, {L"c", L"Preview", true}};
    CHECK(available(found) == 1);
    std::vector<std::wstring> picks;
    toggle_pick(picks, L"b");
    toggle_pick(picks, L"gone");
    CHECK(wanted(found[0], false, picks));
    CHECK_FALSE(wanted(found[1], false, picks)); // never with the automatic ones
    CHECK(wanted(found[1], true, picks));
    CHECK_FALSE(wanted(found[2], true, picks));
    CHECK_FALSE(wanted(found[0], true, picks));
    keep_picks(picks, found);
    CHECK(picks == std::vector<std::wstring>{L"b"});
    toggle_pick(picks, L"b");
    CHECK(picks.empty());
    picks = {L"a"}; // not optional: such a pick does not survive
    keep_picks(picks, found);
    CHECK(picks.empty());
}

TEST_CASE("settings: a menu handler's class id is the value or the key's name") {
    const std::wstring id = L"{23170F69-40C1-278A-1000-000100020000}";
    CHECK(clsid_of(L"7-Zip", id) == std::optional(id));
    CHECK(clsid_of(L"{23170f69-40c1-278a-1000-000100020000}", std::nullopt) == std::optional(id));
    CHECK(clsid_of(L"Name", L"  " + id + L" ") == std::optional(id));
    CHECK_FALSE(clsid_of(L"Broken", L"not a clsid").has_value());
    CHECK_FALSE(clsid_of(L"{23170F69-40C1-278A-1000-00010002000Z}", std::nullopt).has_value());
    CHECK_FALSE(clsid_of(L"{23170F69x40C1-278A-1000-000100020000}", std::nullopt).has_value());
    CHECK_FALSE(clsid_of(L"{2317\\F69-40C1-278A-1000-000100020000}", std::nullopt).has_value()); // nothing that could name another key
    CHECK_FALSE(clsid_of(L"", std::nullopt).has_value());
    CHECK(page_for(L"menu") == Page::menu);
    std::vector<MenuEntry> entries = {{L"zip", L"a"}, {L"Antivirus", L"b"}, {L"cloud", L"c"}};
    sort_entries(entries);
    CHECK(entries[0].name == L"Antivirus");
    CHECK(entries[2].name == L"zip");
}

TEST_CASE("settings: proxy and hotspot texts are checked before Windows gets them") {
    using namespace wincpp::settings;
    CHECK(valid_proxy(L"proxy.example:8080"));
    CHECK(valid_proxy(L"http=a:80;https=b:443"));
    CHECK(valid_proxy(L"")); // clears it
    CHECK(!valid_proxy(L"proxy example:8080"));
    CHECK(!valid_proxy(L"a\"b:1"));
    CHECK(!valid_proxy(L"a\tb"));
    CHECK(!valid_proxy(std::wstring(201, L'a')));
    CHECK(valid_proxy_script(L""));
    CHECK(valid_proxy_script(L"HTTPS://example.org/proxy.pac"));
    CHECK(valid_proxy_script(L"file://C:/proxy.pac"));
    CHECK(!valid_proxy_script(L"example.org/proxy.pac"));
    CHECK(!valid_proxy_script(L"http://a b"));
    CHECK(!valid_proxy_script(L"ftp://example.org/proxy.pac"));

    CHECK(valid_hotspot_name(L"\x41C\x43E\x439 \x41F\x41A"));
    CHECK(!valid_hotspot_name(L"  "));
    CHECK(!valid_hotspot_name(L""));
    CHECK(valid_hotspot_name(std::wstring(32, L'x')));
    CHECK(!valid_hotspot_name(std::wstring(33, L'x')));
    CHECK(!valid_hotspot_name(std::wstring(17, L'\x444'))); // 34 bytes
    CHECK(valid_hotspot_password(L"12345678"));
    CHECK(!valid_hotspot_password(L"1234567"));
    CHECK(!valid_hotspot_password(std::wstring(64, L'x')));
    CHECK(!valid_hotspot_password(L"\x43F\x430\x440\x43E\x43B\x44C" L"12"));
}

TEST_CASE("settings: the night light takes blue away, never adds") {
    using namespace wincpp::settings;
    CHECK(night_step("4800") == 4800);
    CHECK(night_step("0") == 0);
    CHECK(night_step("4801") == 0); // not one of the steps on offer
    CHECK(night_step("") == 0);
    CHECK(night_step("4800K") == 0);
    const Ramp plain = night_ramp(0);
    CHECK(plain[0][0] == 0);
    CHECK(plain[0][255] == 65535);
    CHECK(plain[2][128] == 128 * 257);
    std::uint16_t blue_before = 65535;
    for (const std::uint32_t kelvin : {5500U, 4800U, 4200U, 3600U}) {
        const auto gains = night_gains(kelvin);
        CHECK(gains[0] == 1.0F); // red stays
        CHECK(gains[1] < 1.0F);
        CHECK(gains[2] < gains[1]);
        const Ramp ramp = night_ramp(kelvin);
        CHECK(ramp[0][255] == 65535);
        CHECK(ramp[2][255] < blue_before); // a warmer step has less blue
        blue_before = ramp[2][255];
        for (std::size_t i = 1; i < 256; ++i) {
            CHECK(ramp[2][i] >= ramp[2][i - 1]); // a ramp never falls
        }
    }
    CHECK(night_gains(100) == night_gains(1000)); // out of range: the nearest end
    CHECK(night_gains(9000) == night_gains(6500));
}

TEST_CASE("the time and language page is found by its names") {
    CHECK(page_for(L"ms-settings:dateandtime") == Page::time);
    CHECK(page_for(L"ms-settings:regionlanguage") == Page::time);
    CHECK(page_for(L"ms-settings:regionlanguage-adddisplaylanguage") == Page::time);
    CHECK(page_for(L"ms-settings:regionformatting") == Page::time);
    CHECK(page_for(L"language") == Page::time);
}

TEST_CASE("only the known jobs run with administrator rights") {
    for (const ClockJob job : {ClockJob::auto_on, ClockJob::auto_off, ClockJob::zone_on, ClockJob::zone_off, ClockJob::sync}) {
        CHECK(clock_job_from(L"--clock " + std::wstring(clock_job_name(job))) == job);
    }
    CHECK_FALSE(clock_job_from(L"--clock"));
    CHECK_FALSE(clock_job_from(L"--clock "));
    CHECK_FALSE(clock_job_from(L"--clock sync now"));
    CHECK_FALSE(clock_job_from(L"sync"));
}

TEST_CASE("the clock is set from the internet unless the time service says no") {
    CHECK(clock_is_automatic(L"NTP"));
    CHECK(clock_is_automatic(L"NT5DS"));
    CHECK_FALSE(clock_is_automatic(L"NoSync"));
    CHECK_FALSE(clock_is_automatic(L"nosync"));
    CHECK_FALSE(clock_is_automatic(L""));
}

TEST_CASE("nothing but names gets into a PowerShell line") {
    CHECK(valid_tag(L"en-AU"));
    CHECK(valid_tag(L"ca-ES-valencia"));
    CHECK_FALSE(valid_tag(L""));
    CHECK_FALSE(valid_tag(L"de-DE_phoneb"));
    CHECK_FALSE(valid_tag(L"en'; exit; '"));
    CHECK_FALSE(valid_tag(L"en\"AU"));
    CHECK(valid_keyboard(L"0409:00000409"));
    CHECK(valid_keyboard(L"0411:{03B5835F-F03C-411B-9CE2-AA23E1171E36}{A76C93D9-5523-4E90-AAFA-4DB112F9AC76}"));
    CHECK_FALSE(valid_keyboard(L"0409:0000040"));
    CHECK_FALSE(valid_keyboard(L"0409-00000409"));
    CHECK_FALSE(valid_keyboard(L"0409:'000040'"));
    CHECK_FALSE(valid_keyboard(L"0411:{03B5835F-F03C-411B-9CE2-AA23E1171E36}"));
    CHECK(language_script(LanguageDeed::add, L"en'AU").empty());
    CHECK(language_script(LanguageDeed::add_keyboard, L"en-AU").empty());
    CHECK(format_script(L"'").empty());
    CHECK(display_script(L"").empty());
    const std::wstring script = language_script(LanguageDeed::add_keyboard, L"en-AU", L"0C09:00000409");
    CHECK(script.find(L"'0C09:00000409'") != std::wstring::npos);
    CHECK(script.find(L'"') == std::wstring::npos); // it goes to PowerShell between quotation marks
}

TEST_CASE("a long list is narrowed by the words typed") {
    const std::vector<std::wstring> items = {L"French (France)", L"French (Canada)", L"T\u00FCrkiye"};
    CHECK(wincpp::ui::matching(items, L"").size() == 3);
    CHECK(wincpp::ui::matching(items, L"can fren") == std::vector<std::size_t>{1});
    CHECK(wincpp::ui::matching(items, L"turk") == std::vector<std::size_t>{2});
    CHECK(wincpp::ui::matching(items, L"xyz").empty());
}

TEST_CASE("settings: every page is in one area, and an area is in itself") {
    std::size_t inside = 0;
    for (std::size_t i = 0; i < kPageCount; ++i) {
        const auto page = static_cast<Page>(i);
        const Page area = area_of(page);
        CHECK(static_cast<std::size_t>(area) < kAreaCount);
        CHECK(area_of(area) == area);
        CHECK((area == page) == (i < kAreaCount));
        for (const Page one : pages_in(page)) {
            CHECK(area_of(one) == page);
            ++inside;
        }
    }
    CHECK(inside == kPageCount - kAreaCount); // each is listed once
    CHECK(pages_in(Page::gaming).empty());
    CHECK(pages_in(Page::display).empty());
}

TEST_CASE("settings: Windows' addresses lead to the pages inside the areas") {
    CHECK(page_for(L"ms-settings:notifications") == Page::notify);
    CHECK(page_for(L"ms-settings:multitasking") == Page::multitask);
    CHECK(page_for(L"multitask") == Page::multitask);
    CHECK(page_for(L"ms-settings:clipboard") == Page::multitask);
    CHECK(page_for(L"ms-settings:recovery") == Page::recovery);
    CHECK(page_for(L"ms-settings:mousetouchpad") == Page::mouse);
    CHECK(page_for(L"ms-settings:devices-touchpad") == Page::mouse);
    CHECK(page_for(L"ms-settings:typing") == Page::keyboard);
    CHECK(page_for(L"ms-settings:printers") == Page::printers);
    CHECK(page_for(L"ms-settings:defaultapps") == Page::defaults);
    CHECK(page_for(L"ms-settings:signinoptions") == Page::accounts);
    CHECK(page_for(L"ms-settings:gaming-gamemode") == Page::gaming);
    CHECK(page_for(L"ms-settings:easeofaccess-keyboard") == Page::access);
    CHECK(page_for(L"ms-settings:privacy-webcam") == Page::privacy);
    CHECK(page_for(L"ms-settings:lockscreen") == Page::personalization);
    CHECK(page_for(L"system") == Page::system);
}

TEST_CASE("settings: rows of the same group are put together") {
    const auto head = [](const wchar_t* name) { return Row{RowKind::header, name}; };
    const auto line = [](const wchar_t* name) { return Row{RowKind::info, name}; };
    const auto names = [](const std::vector<Row>& rows) {
        std::wstring out;
        for (const Row& row : rows) {
            out += row.kind == RowKind::header ? L"[" + row.label + L"]" : row.label;
        }
        return out;
    };
    CHECK(names(with_groups({head(L"A"), line(L"1"), head(L"B"), line(L"2")}, {head(L"A"), line(L"3"), line(L"4"), head(L"C"), line(L"5"), head(L"B"), line(L"6")})) == L"[A]134[B]26[C]5");
    CHECK(names(with_groups({}, {head(L"A"), line(L"1")})) == L"[A]1");
    CHECK(names(with_groups({head(L"A"), line(L"1")}, {})) == L"[A]1");
    CHECK(names(with_groups({head(L"A"), line(L"1"), head(L"B")}, {line(L"2")})) == L"[A]12[B]"); // without a header: the first group
    CHECK(names(with_groups({line(L"1")}, {head(L"A"), line(L"2")})) == L"1[A]2");
}

TEST_CASE("settings: one value in a list of them changes alone") {
    constexpr std::wstring_view kList = L"SwapEffectUpgradeEnable=1;VRROptimizeEnable=0;";
    CHECK(part_of(kList, L"VRROptimizeEnable") == L"0");
    CHECK_FALSE(part_of(kList, L"VRR")); // a name counts as a whole
    CHECK_FALSE(part_of(L"", L"GpuPreference"));
    CHECK(with_part(kList, L"VRROptimizeEnable", L"1") == L"SwapEffectUpgradeEnable=1;VRROptimizeEnable=1;");
    CHECK(with_part(kList, L"GpuPreference", L"2") == L"SwapEffectUpgradeEnable=1;VRROptimizeEnable=0;GpuPreference=2;");
    CHECK(with_part(kList, L"SwapEffectUpgradeEnable", L"") == L"VRROptimizeEnable=0;");
    CHECK(with_part(L"A=1;A=2;B", L"A", L"3") == L"A=3;B;"); // twice in it, and a part without a value
    CHECK(with_part(L"", L"A", L"1") == L"A=1;");
}

TEST_CASE("settings: an accent colour gets lighter and darker tones") {
    const auto tones = accent_tones(0, 120, 215); // Windows' own blue
    CHECK(tones[12] == 0);
    CHECK(tones[13] == 120);
    CHECK(tones[14] == 215);
    for (std::size_t tone = 1; tone < 7; ++tone) {
        for (std::size_t i = 0; i < 3; ++i) {
            CHECK(tones[tone * 4 + i] <= tones[(tone - 1) * 4 + i]); // from light to dark
        }
        CHECK(tones[tone * 4 + 3] == 0);
    }
    const auto black = accent_tones(0, 0, 0), white = accent_tones(255, 255, 255);
    CHECK(black[24] == 0);
    CHECK(white[0] == 255);
}

TEST_CASE("settings: a program is named from the record of its use") {
    CHECK(name_of_use(L"C:#Tools#cam.exe") == L"cam.exe");
    CHECK(name_of_use(L"Microsoft.WindowsCamera_8wekyb3d8bbwe") == L"WindowsCamera");
    CHECK(name_of_use(L"MSTeams_8wekyb3d8bbwe") == L"MSTeams");
    CHECK(name_of_use(L"") == L"");
    CHECK(span_of(90061) == Span{1, 1, 1});
    CHECK(span_of(59) == Span{});
}

TEST_CASE("settings: name servers are known by their addresses") {
    CHECK(name_servers_index(L"") == 0); // those of the network
    CHECK(name_servers_index(L"1.1.1.1,1.0.0.1") == 1);
    CHECK(name_servers_index(L"1.1.1.1 1.0.0.1") == 1);
    CHECK_FALSE(name_servers_index(L"192.168.0.5,192.168.0.6"));
    CHECK_FALSE(name_servers_index(L"1.1.1.1"));
}

TEST_CASE("settings: only checked jobs reach the process with administrator rights") {
    const std::wstring id = L"{01234567-89AB-CDEF-0123-456789ABCDEF}";
    const MachineJob good[] = {{Machine::fast_startup, 1}, {Machine::graphics_queue, 0}, {Machine::newest_updates, 1}, {Machine::pause_updates, 35}, {Machine::active_hours, 822}, {Machine::name_servers, 2, id},
        {Machine::private_network, 1, id}, {Machine::pc_name, 0, L"DESK-1"}, {Machine::recovery_menu}, {Machine::update_wincpp, 0, L"C:\\Users\\A b\\AppData\\Local\\WinCpp\\update\\v1.2.3"}};
    for (const MachineJob& job : good) {
        const auto line = machine_arguments(job);
        REQUIRE(line);
        CHECK(machine_job_from(*line) == job); // the other side reads what was written
    }
    const MachineJob bad[] = {{Machine::fast_startup, 2}, {Machine::pause_updates, 36}, {Machine::active_hours, 808}, {Machine::active_hours, 2408}, {Machine::name_servers, 99, id}, {Machine::name_servers, 1},
        {Machine::name_servers, 1, L"{x}"}, {Machine::private_network, 1, id + L" & calc"}, {Machine::pc_name, 0, L"a b"}, {Machine::recovery_menu, 0, L"x"}, {Machine::update_wincpp}, {Machine::update_wincpp, 1, L"C:\\a"}, {Machine::update_wincpp, 0, L"C:\\a\\..\\b"},
        {Machine::update_wincpp, 0, L"C:\\a\" 1"}, {Machine::update_wincpp, 0, L"\\\\server\\share"}, {Machine::update_wincpp, 0, L"update"}};
    for (const MachineJob& job : bad) {
        CHECK_FALSE(machine_arguments(job));
    }
    for (const wchar_t* line : {L"", L"--machine", L"--machine ", L"--machine fast-startup", L"--machine fast-startup -1", L"--machine fast-startup 1 x", L"--machine format 1", L"--machine pause-updates 99999", L"--clock sync"}) {
        CHECK_FALSE(machine_job_from(line));
    }
}

TEST_CASE("settings: a PC's name and the active hours have Windows' limits") {
    CHECK(valid_pc_name(L"HOME-PC2"));
    CHECK(valid_pc_name(L"ABCDEFGHIJKLMNO"));
    CHECK_FALSE(valid_pc_name(L"ABCDEFGHIJKLMNOP"));
    CHECK_FALSE(valid_pc_name(L""));
    CHECK_FALSE(valid_pc_name(L"12345"));
    CHECK_FALSE(valid_pc_name(L"-PC"));
    CHECK_FALSE(valid_pc_name(L"PC-"));
    CHECK_FALSE(valid_pc_name(L"PC\"x"));
    CHECK(valid_active_hours(8, 17));
    CHECK(valid_active_hours(22, 6)); // over midnight
    CHECK(valid_active_hours(6, 0));
    CHECK_FALSE(valid_active_hours(6, 1));
    CHECK_FALSE(valid_active_hours(8, 8));
    CHECK_FALSE(valid_active_hours(-1, 5));
}

TEST_CASE("settings: a program is offered for change and repair only when it can do that") {
    const std::wstring id = L"{01234567-89AB-CDEF-0123-456789ABCDEF}";
    const auto one = [](RawApp raw) {
        raw.name = L"App";
        raw.uninstall = L"\"C:\\a\\setup.exe\" /u";
        const auto apps = installed_apps({std::move(raw)});
        REQUIRE(apps.size() == 1);
        return apps[0];
    };
    const App product = one({.key = id, .windows_installer = true});
    CHECK(product.change == L"MsiExec.exe /I" + id);
    CHECK(product.repair == L"MsiExec.exe /f" + id);
    CHECK(product.uninstall == L"\"C:\\a\\setup.exe\" /u"); // its own uninstaller goes before Windows Installer
    CHECK(one({.key = id, .windows_installer = true, .no_modify = true}).change.empty());
    CHECK(one({.key = id, .windows_installer = true, .no_repair = true}).repair.empty());
    CHECK(one({.key = L"App", .windows_installer = true}).repair.empty()); // no product id

    CHECK(one({.key = L"App", .modify = L" \"C:\\a\\setup.exe\" /modify "}).change == L"\"C:\\a\\setup.exe\" /modify");
    CHECK(one({.key = L"App", .modify = L"\"C:\\a\\setup.exe\" /modify"}).repair.empty());
    CHECK(one({.key = L"App", .modify = L"\"C:\\a\\setup.exe\" /modify", .no_modify = true}).change.empty());
    // what would remove the program is no change
    CHECK(one({.key = L"App", .modify = L"\"C:\\a\\setup.exe\" /u"}).change.empty());
    CHECK(one({.key = L"App", .modify = L"\"C:\\a\\Uninstall.exe\""}).change.empty());
    CHECK(one({.key = L"App", .modify = L"MsiExec.exe /X" + id}).change.empty());
    CHECK(one({.key = L"App", .modify = L"C:\\a\\setup.exe --Remove"}).change.empty());
    // Windows Installer writes the same command, which changes, into both values
    const auto both = installed_apps({{.key = id, .name = L"App", .uninstall = L"MsiExec.exe /I" + id, .modify = L"MsiExec.exe /I" + id, .windows_installer = true}});
    REQUIRE(both.size() == 1);
    CHECK(both[0].uninstall == L"MsiExec.exe /X" + id);
    CHECK(both[0].change == L"MsiExec.exe /I" + id);
    CHECK(one({.key = L"App", .no_remove = true}).uninstall.empty()); // listed, but not to be removed
}

TEST_CASE("settings: the Store itself stays") {
    CHECK(store_app_stays(L"Microsoft.WindowsStore"));
    CHECK(store_app_stays(L"Microsoft.DesktopAppInstaller"));
    CHECK_FALSE(store_app_stays(L"Microsoft.WindowsStoreGames"));
    CHECK_FALSE(store_app_stays(L"SpotifyAB.SpotifyMusic"));
}

TEST_CASE("settings: what is typed cannot leave winget's command line") {
    CHECK(search_arguments(L" vlc ") == L"search --query \"vlc\" --source winget --count 400 --disable-interactivity");
    CHECK(search_arguments(L"a\" --source \"b")->find(L"--query \"a --source b\" --source winget") != std::wstring::npos);
    CHECK(search_arguments(L"vlc\\ \\\\")->find(L"\"vlc\" ") != std::wstring::npos); // else the quote would be part of the text
    CHECK_FALSE(search_arguments(L""));
    CHECK_FALSE(search_arguments(L" v "));
    CHECK_FALSE(search_arguments(L"\"\\\""));
    CHECK(search_arguments(L"\x7B14"));

    CHECK(install_arguments(L"Notepad++.Notepad++")->starts_with(L"install --id \"Notepad++.Notepad++\" --exact --source winget "));
    CHECK_FALSE(install_arguments(L""));
    CHECK(install_arguments(L"Allen&Heath.SQMixPad"));
    CHECK_FALSE(install_arguments(L"a.b\\"));
    CHECK_FALSE(install_arguments(L"NoDot"));
    CHECK_FALSE(install_arguments(L"-a.b"));
    CHECK_FALSE(install_arguments(L"a.b --override x"));
    CHECK_FALSE(install_arguments(L"a.b\""));
    CHECK_FALSE(install_arguments(L".b"));
}

TEST_CASE("settings: the packages are read from winget's table") {
    const auto found = found_packages("\r   - \r                    \rName       Id            Version  Match   Source\r\n"
                                      "------------------------------------------------\r\n"
                                      "Two Words  Some.App      1.2 beta Tag: x  winget\r\n"
                                      "\xE7\xAC\x94\xE8\xAE\xB0 Pro   Other.App     Unknown          winget\r\n" // two characters, four columns
                                      "Two Words  Some.App      1.2 beta Tag: x  winget\r\n"
                                      "Cut        Cut.Off");
    REQUIRE(found.size() == 2);
    CHECK(found[0] == Package{L"Two Words", L"Some.App", L"1.2"});
    CHECK(found[1] == Package{L"\x7B14\x8BB0 Pro", L"Other.App", L"Unknown"});

    // a heading of two words: the ids stand under the first of them
    const auto korean = found_packages("\xEC\x9D\xB4\xEB\xA6\x84  \xEC\x9E\xA5\xEC\xB9\x98 ID  \xEB\xB2\x84\xEC\xA0\x84\n"
                                       "--------------------\n"
                                       "App   Some.App 1.0\n");
    REQUIRE(korean.size() == 1);
    CHECK(korean[0] == Package{L"App", L"Some.App", L"1.0"});

    const auto languages = found_packages("Name Id        Version\n----------------------\n"
                                          "Fox  A.Fox     1\nFox  A.Fox.de  1\nFox  A.Fox.fr  1\nFox  A.Fox.ach 1\nFox  A.Fox.ptt 1\nFox  A.Fox.ESR 1\nBox  A.Box     1\nBox  A.Box.dev 1\n");
    std::vector<std::wstring> ids;
    for (const Package& one : languages) {
        ids.push_back(one.id);
    }
    CHECK(ids == std::vector<std::wstring>{L"A.Fox", L"A.Fox.ESR", L"A.Box", L"A.Box.dev"});

    CHECK(found_packages("").empty());
    CHECK(found_packages("No package found.\n").empty());
    CHECK(found_packages("----\n----\n").empty());
    CHECK(found_packages("Name Id\n-------\n\xF0\x9F").empty());
}

TEST_CASE("settings: what winget's exit code means") {
    CHECK(install_result(0) == Install::done);
    CHECK(install_result(3010) == Install::restart);
    CHECK(install_result(0x8A150109) == Install::restart);
    CHECK(install_result(0x8A15002B) == Install::already);
    CHECK(install_result(0x8A15010C) == Install::cancelled);
    CHECK(install_result(0x800704C7) == Install::cancelled); // No to the question for administrator rights
    CHECK(install_result(0x8A15010A) == Install::failed); // a restart is needed before it can be installed
    CHECK(install_result(1) == Install::failed);
    CHECK(page_for(L"addapps") == Page::add);
}

TEST_CASE("settings: a list that grows keeps its rows under the pointer and the keyboard") {
    const auto row = [](std::wstring label, std::wstring value) { return Row{RowKind::action, std::move(label), std::move(value), false, true, 1}; };
    const std::vector<Row> before = {row(L"b", L"1"), row(L"d", L"1"), row(L"d", L"2"), row(L"f", L"1")};
    const std::vector<Row> after = {row(L"a", L"1"), row(L"b", L"1"), row(L"c", L"1"), row(L"d", L"1"), row(L"d", L"2")};
    CHECK(row_again(before, 0, after) == 1U);
    CHECK(row_again(before, 1, after) == 3U);
    CHECK(row_again(before, 2, after) == 4U); // the other version
    CHECK_FALSE(row_again(before, 3, after));
    CHECK_FALSE(row_again(before, 9, after));
    CHECK(row_again(before, 1, before) == 1U);

    CHECK(scroll_again(before, 0, after) == 0); // at the top it stays at the top
    CHECK(scroll_again(before, row_top(before, 1) + 5, after) == row_top(after, 3) + 5);
    CHECK(scroll_again(before, row_top(before, 1) + 5, before) == row_top(before, 1) + 5);
    CHECK(scroll_again(before, row_top(before, 3) + 5, after) == row_top(before, 3) + 5); // its row is gone, and all after it
    CHECK(scroll_again({}, 50, after) == 50);

    // two versions of a program, as the Windows 11 styles hold them: the details are the hint, the header counts
    const auto head = [](std::wstring label) { return Row{RowKind::header, std::move(label)}; };
    const auto app = [&](std::wstring label, std::wstring hint) {
        Row one = row(std::move(label), L"");
        one.hint = std::move(hint);
        return one;
    };
    const std::vector<Row> few = {head(L"Programs: 2"), app(L"A", L"1"), app(L"A", L"2")};
    const std::vector<Row> more = {head(L"Programs: 3"), app(L"0", L"1"), app(L"A", L"1"), app(L"A", L"2")};
    CHECK(row_again(few, 1, more) == 2U);
    CHECK(row_again(few, 2, more) == 3U);
    CHECK(row_again(more, 3, few) == 2U);
    CHECK_FALSE(row_again(few, 2, std::vector<Row>{head(L"Programs: 3"), app(L"A", L"3"), app(L"A", L"4"), app(L"B", L"2")})); // cannot be told

    // the Sound page: output and input have rows of the same names
    const auto slider = [](std::wstring label) { return Row{RowKind::slider, std::move(label), L"", false, true, 1}; };
    const std::vector<Row> in = {head(L"Output"), {RowKind::info, L"No device"}, head(L"Input"), slider(L"Volume")};
    const std::vector<Row> both = {head(L"Output"), slider(L"Volume"), head(L"Input"), slider(L"Volume")};
    const std::vector<Row> out = {head(L"Output"), slider(L"Volume"), head(L"Input"), {RowKind::info, L"No device"}};
    CHECK(row_again(in, 3, both) == 3U);
    CHECK(row_again(both, 1, both) == 1U);
    CHECK_FALSE(row_again(both, 1, in));
    CHECK_FALSE(row_again(in, 3, out));
}
