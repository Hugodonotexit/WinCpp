#include <catch2/catch_test_macros.hpp>

#include <climits>
#include <cstring>
#include <iterator>
#include <optional>

#include "setapps.h"
#include "setdisplay.h"
#include "setmodel.h"
#include "setradio.h"
#include "setwifi.h"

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
    CHECK(page_for(L"ms-settings:") == Page::personalization); // Win+I
    CHECK(page_for(L"ms-settings:no-such-page") == Page::personalization);
    CHECK(page_for(L"C:\\Windows\\ImmersiveControlPanel\\SystemSettings.exe") == Page::personalization);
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

TEST_CASE("rows are found where they are drawn", "[settings]") {
    const std::vector<Row> rows = {{RowKind::header, L"A", L"", false, true, 0}, {RowKind::toggle, L"B", L"", false, true, 5}, {RowKind::info, L"C", L"x", false, true, 0},
        {RowKind::action, L"D", L"", false, false, 6}, {RowKind::choice, L"E", L"", false, true, 7}};
    CHECK(content_height(rows) == 40 + 4 * 48 + 5 * 4);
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
    CHECK(page_for(L"ms-settings:storagesense") == Page::power);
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
