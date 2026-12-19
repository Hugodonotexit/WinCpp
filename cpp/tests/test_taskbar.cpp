#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

#include "barcore.h"

using namespace wincpp::taskbar;

TEST_CASE("the windows that get a taskbar button", "[taskbar]") {
    WindowFacts app;
    app.visible = app.has_title = true;
    app.class_name = L"Notepad";
    CHECK(has_button(app));
    for (const auto change : {+[](WindowFacts& w) { w.visible = false; }, +[](WindowFacts& w) { w.cloaked = true; }, +[](WindowFacts& w) { w.has_title = false; },
             +[](WindowFacts& w) { w.no_activate = true; }, +[](WindowFacts& w) { w.owned = true; }, +[](WindowFacts& w) { w.tool_window = true; },
             +[](WindowFacts& w) { w.class_name = L"Shell_TrayWnd"; }, +[](WindowFacts& w) { w.class_name = L"Progman"; }, +[](WindowFacts& w) { w.class_name = L"WinCppTaskbar"; }}) {
        WindowFacts w = app;
        change(w);
        CHECK(!has_button(w));
    }
    // a dialog or a tool window that asks for a button gets one
    WindowFacts dialog = app;
    dialog.owned = dialog.app_window = true;
    CHECK(has_button(dialog));
    WindowFacts tool = app;
    tool.tool_window = tool.app_window = true;
    CHECK(has_button(tool));
}

TEST_CASE("buttons are wide while they fit, shrink, and then drop off the end", "[taskbar]") {
    // bar 1000, start 40, clock 100, gap 4: the buttons have 1000 - 48 - 104 = 848
    const Layout few = lay_out(1000, 3, 40, 100, 4, 40, 200);
    CHECK(few.button == 200);
    CHECK(few.shown == 3);
    CHECK(few.first == 48);
    const Layout many = lay_out(1000, 10, 40, 100, 4, 40, 200);
    CHECK(many.button == 81); // (848 + 4) / 10 - 4
    CHECK(many.shown == 10);
    const Layout crowd = lay_out(1000, 50, 40, 100, 4, 40, 200);
    CHECK(crowd.button == 40);
    CHECK(crowd.shown == 19); // 19 * 44 = 836 fits, 20 * 44 does not
    CHECK(lay_out(1000, 0, 40, 100, 4, 40, 200).shown == 0);
    CHECK(lay_out(150, 5, 40, 100, 4, 40, 200).shown == 0); // no room at all
    CHECK(lay_out(1000, 5, 40, 100, 4, 0, 200).shown == 0);

    CHECK(hit(few, 1000, 4, 10) == Hit{Part::start, 0});
    CHECK(hit(few, 1000, 4, 2) == Hit{});
    CHECK(hit(few, 1000, 4, 48) == Hit{Part::window, 0});
    CHECK(hit(few, 1000, 4, 247) == Hit{Part::window, 0});
    CHECK(hit(few, 1000, 4, 249) == Hit{}); // the gap between two buttons
    CHECK(hit(few, 1000, 4, 252) == Hit{Part::window, 1});
    CHECK(hit(few, 1000, 4, 48 + 3 * 204) == Hit{}); // past the last button
    CHECK(hit(few, 1000, 4, 950) == Hit{Part::clock, 0});
    CHECK(hit(crowd, 1000, 4, 48 + 19 * 44) == Hit{}); // a window that did not fit has no button
}

TEST_CASE("the note about the Windows taskbar, and the watchdog's command line", "[taskbar]") {
    CHECK(parse_saved(format_saved({false})) == Saved{false});
    CHECK(parse_saved(format_saved({true})) == Saved{true});
    for (const char* bad : {"", "wincpp-taskbar-state 2\nautohide=0\n", "wincpp-taskbar-state 1\n", "wincpp-taskbar-state 1\nautohide=2\n", "autohide=1\n"}) {
        CHECK(!parse_saved(bad));
    }
    CHECK(watched_process(L"--watch 1234") == 1234UL);
    CHECK(watched_process(L"--watch 4294967295") == 4294967295UL);
    for (const wchar_t* bad : {L"", L"--watch", L"--watch ", L"--watch 0", L"--watch 12x", L"--watch -1", L"--watch 4294967296", L"--watch 99999999999", L"--replace"}) {
        CHECK(!watched_process(bad));
    }
}

namespace {

void put32(std::string& bytes, std::size_t at, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) {
        bytes[at + i] = static_cast<char>((value >> (8 * i)) & 0xFF);
    }
}

/// A tray message as Shell_NotifyIcon sends it.
std::string tray_bytes(std::uint32_t message, std::uint32_t window, std::uint32_t id, std::uint32_t flags, const wchar_t* tip = L"") {
    std::string bytes(8 + 956, '\0');
    put32(bytes, 0, 0x34753423U);
    put32(bytes, 4, message);
    put32(bytes, 12, window);
    put32(bytes, 16, id);
    put32(bytes, 20, flags);
    put32(bytes, 24, 0x8001); // callback
    put32(bytes, 28, 0x10203); // icon
    for (std::size_t i = 0; tip[i] != 0 && i < 128; ++i) {
        bytes[32 + 2 * i] = static_cast<char>(tip[i] & 0xFF);
        bytes[32 + 2 * i + 1] = static_cast<char>(tip[i] >> 8);
    }
    return bytes;
}

} // namespace

TEST_CASE("tray messages of other programs are read with care", "[taskbar]") {
    const auto add = parse_tray(tray_bytes(0, 0x5000, 7, 1 | 2 | 4, L"Volume: 40%\nline"));
    REQUIRE(add);
    CHECK(add->op == TrayOp::add);
    CHECK(add->icon.window == 0x5000);
    CHECK(add->icon.id == 7);
    CHECK(add->icon.callback == 0x8001);
    CHECK(add->icon.icon == 0x10203);
    CHECK(add->icon.tip == L"Volume: 40% line"); // a line break would break the row
    // not a tray message, cut short, an unknown command, no owner
    CHECK(!parse_tray(""));
    CHECK(!parse_tray(std::string(400, '\0')));
    CHECK(!parse_tray(tray_bytes(0, 0x5000, 7, 7).substr(0, 31)));
    CHECK(!parse_tray(tray_bytes(3, 0x5000, 7, 7)));
    CHECK(!parse_tray(tray_bytes(99, 0x5000, 7, 7)));
    CHECK(!parse_tray(tray_bytes(0, 0, 7, 7)));
    // cut after the fixed part: the tip is simply not there
    const auto no_tip = parse_tray(tray_bytes(0, 0x5000, 7, 7).substr(0, 40));
    REQUIRE(no_tip);
    CHECK(!no_tip->has_tip);
    // a tip without an end mark stops at 127 letters
    std::string endless = tray_bytes(0, 0x5000, 7, 4);
    for (std::size_t i = 32; i < endless.size(); ++i) {
        endless[i] = 'A';
    }
    CHECK(parse_tray(endless)->icon.tip.size() == 127);

    std::vector<TrayIcon> icons;
    CHECK(apply_tray(icons, *add));
    REQUIRE(icons.size() == 1);
    CHECK(icons[0].tip == L"Volume: 40% line");
    CHECK(!apply_tray(icons, *parse_tray(tray_bytes(0, 0x5000, 7, 4, L"again")))); // a second add of the same icon adds nothing
    CHECK(icons.size() == 1);
    // modify changes only what its flags name
    CHECK(apply_tray(icons, *parse_tray(tray_bytes(1, 0x5000, 7, 4, L"Muted"))));
    CHECK(icons[0].tip == L"Muted");
    CHECK(icons[0].icon == 0x10203);
    CHECK(!apply_tray(icons, *parse_tray(tray_bytes(1, 0x6000, 1, 4, L"stranger")))); // unknown icon
    // hidden through the state
    std::string hide = tray_bytes(1, 0x5000, 7, 8);
    put32(hide, 32 + 256, 1);
    put32(hide, 32 + 260, 1);
    CHECK(apply_tray(icons, *parse_tray(hide)));
    CHECK(icons[0].hidden);
    // the version decides the shape of mouse messages
    CHECK(tray_click(icons[0], 0x0202, 300, 900) == TrayClick{0x8001, 7, 0x0202});
    std::string version = tray_bytes(4, 0x5000, 7, 0);
    put32(version, 32 + 256 + 8 + 512, 4);
    CHECK(!apply_tray(icons, *parse_tray(version)));
    CHECK(icons[0].version == 4);
    CHECK(tray_click(icons[0], 0x0202, 300, 900) == TrayClick{0x8001, (900ULL << 16) | 300, (7ULL << 16) | 0x0202});
    CHECK(apply_tray(icons, *parse_tray(tray_bytes(2, 0x5000, 7, 0))));
    CHECK(icons.empty());
    CHECK(!apply_tray(icons, *parse_tray(tray_bytes(2, 0x5000, 7, 0))));
    // the area is capped: a program cannot fill the bar
    for (std::uint32_t i = 0; i < 100; ++i) {
        apply_tray(icons, *parse_tray(tray_bytes(0, 0x7000, i, 2)));
    }
    CHECK(icons.size() == kMaxTrayIcons);
}

TEST_CASE("the parts of the bar's right side", "[taskbar]") {
    // 2 tray icons of 28, network and volume of 32 each, battery 56, clock 96
    CHECK(side_width(2, true, 28, 32, 56, 96) == 56 + 64 + 56 + 96);
    CHECK(side_width(0, false, 28, 32, 56, 96) == 64 + 96);
    CHECK(side_hit(0, 2, true, 28, 32, 56, 96) == SideHit{Side::tray, 0});
    CHECK(side_hit(55, 2, true, 28, 32, 56, 96) == SideHit{Side::tray, 1});
    CHECK(side_hit(56, 2, true, 28, 32, 56, 96) == SideHit{Side::network, 0});
    CHECK(side_hit(88, 2, true, 28, 32, 56, 96) == SideHit{Side::volume, 0});
    CHECK(side_hit(120, 2, true, 28, 32, 56, 96) == SideHit{Side::battery, 0});
    CHECK(side_hit(176, 2, true, 28, 32, 56, 96) == SideHit{Side::clock, 0});
    CHECK(side_hit(120, 2, false, 28, 32, 56, 96) == SideHit{Side::clock, 0}); // no battery: the clock moves up
    CHECK(side_hit(272, 2, true, 28, 32, 56, 96) == SideHit{});
    CHECK(side_hit(-1, 2, true, 28, 32, 56, 96) == SideHit{});
}

TEST_CASE("pins: what can be pinned, the file, and where pins and windows stand on the bar", "[taskbar]") {
    CHECK(can_pin(L"C:\\Windows\\notepad.exe"));
    CHECK(can_pin(L"d:\\My Tools\\Tool.EXE"));
    for (const wchar_t* no : {L"", L"notepad.exe", L"C:\\a.dll", L"\\\\server\\share\\a.exe", L"C:\\Windows\\System32\\ApplicationFrameHost.exe", L"C:\\a\"b.exe", L"C:\\a*.exe", L"C:/a/b.exe"}) {
        CHECK(!can_pin(no));
    }
    std::vector<std::wstring> pins;
    CHECK(pin(pins, L"C:\\Windows\\notepad.exe"));
    CHECK(!pin(pins, L"c:\\windows\\NOTEPAD.EXE")); // the same program under another case
    CHECK(!pin(pins, L"notepad"));
    CHECK(pin(pins, L"C:\\Apps\\Калькулятор.exe"));
    CHECK(parse_pins(format_pins(pins)) == pins);
    CHECK(parse_pins("wincpp-pins 1\r\nC:\\a\\b.exe\r\n\r\nnot a program\nC:\\a\\B.EXE\n") == std::vector<std::wstring>{L"C:\\a\\b.exe"});
    CHECK(parse_pins("wincpp-pins 1\n") == std::vector<std::wstring>{});
    CHECK(!parse_pins(""));
    CHECK(!parse_pins("wincpp-pins 2\nC:\\a\\b.exe\n"));
    CHECK(!parse_pins("C:\\a\\b.exe\n"));
    CHECK(!unpin(pins, L"C:\\other.exe"));
    CHECK(unpin(pins, L"c:\\WINDOWS\\notepad.exe"));
    CHECK(pins.size() == 1);
    std::vector<std::wstring> full;
    for (int i = 0; i < 100; ++i) {
        pin(full, L"C:\\apps\\p" + std::to_wstring(i) + L".exe");
    }
    CHECK(full.size() == kMaxPins);

    const std::vector<std::wstring> two = {L"C:\\a.exe1", L"C:\\b.exe2"}; // arrange only compares
    // windows: b, x, a, (unknown), a
    const std::vector<std::wstring> windows = {L"c:\\B.EXE2", L"C:\\x.exe", L"C:\\a.exe1", L"", L"C:\\a.exe1"};
    CHECK(arrange(two, windows) == std::vector<Item>{{0, 2}, {0, 4}, {1, 0}, {-1, 1}, {-1, 3}});
    CHECK(arrange(two, {}) == std::vector<Item>{{0, -1}, {1, -1}}); // nothing runs: the pins themselves
    CHECK(arrange({}, windows).size() == 5);
    CHECK(arrange({}, {}).empty());
}

TEST_CASE("the bar hides only for a window that covers the whole screen", "[taskbar]") {
    const Box screen{0, 0, 2560, 1440};
    CHECK(fills({0, 0, 2560, 1440}, screen));
    CHECK(fills({-8, -8, 2568, 1448}, screen));       // a borderless game that overshoots
    CHECK(!fills({0, 0, 2560, 1396}, screen));        // maximized: it ends where the bar begins
    CHECK(!fills({100, 100, 900, 700}, screen));
    CHECK(!fills({0, 0, 2560, 1440}, Box{0, 0, 0, 0})); // no screen known
}

TEST_CASE("Win+R and Win+I are ours only when they can be, and Start stays shut after them", "[taskbar]") {
    constexpr unsigned kWin = 0x5B;
    KeyState s;
    CHECK(on_key(s, 'R', true, false, true, true) == KeyResult{}); // R alone is typing
    CHECK(on_key(s, kWin, true, false, true, true) == KeyResult{});
    CHECK(on_key(s, 'R', true, false, true, true) == KeyResult{KeyAction::run, true, false});
    CHECK(on_key(s, 'R', true, false, true, true) == KeyResult{KeyAction::none, true, false}); // held down: once
    CHECK(on_key(s, 'R', false, false, true, true) == KeyResult{KeyAction::none, true, false});
    CHECK(on_key(s, 'I', true, false, true, true) == KeyResult{KeyAction::settings, true, false});
    CHECK(on_key(s, 'I', false, false, true, true) == KeyResult{KeyAction::none, true, false});
    CHECK(on_key(s, kWin, false, false, true, true) == KeyResult{KeyAction::none, false, true}); // masked: no Start
    CHECK(on_key(s, 'R', true, false, true, true) == KeyResult{}); // Win is up again

    // Win alone still opens Start, and other Win combinations stay Windows'
    CHECK(on_key(s, kWin, true, false, true, true) == KeyResult{});
    CHECK(on_key(s, 'E', true, false, true, true) == KeyResult{});
    CHECK(on_key(s, 'E', false, false, true, true) == KeyResult{});
    CHECK(on_key(s, 'R', true, true, true, true) == KeyResult{}); // Win+Shift+R
    CHECK(on_key(s, kWin, false, false, true, true) == KeyResult{});

    // without our program the key is left to Windows
    CHECK(on_key(s, 0x5C, true, false, false, false) == KeyResult{});
    CHECK(on_key(s, 'R', true, false, false, true) == KeyResult{});
    CHECK(on_key(s, 'I', true, false, true, false) == KeyResult{});
    CHECK(on_key(s, 'R', false, false, false, true) == KeyResult{});
    CHECK(on_key(s, 0x5C, false, false, false, false) == KeyResult{});
}
