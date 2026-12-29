#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

#include <objbase.h>
#include <shellapi.h>

#include <wincpp/utf16.h>

#include "barcore.h"
#include "inputs.h"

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
    // Windows 11's way: the start button and the icons in the middle of the bar
    const Layout mid = centred(lay_out(1000, 3, 40, 100, 4, 40, 40), 1000, 4);
    CHECK(mid.shown == 3);
    CHECK(mid.start_at == (1000 - (40 + 3 * 44)) / 2);
    CHECK(mid.first == mid.start_at + 44);
    CHECK(hit(mid, 1000, 4, 10) == Hit{});
    CHECK(hit(mid, 1000, 4, mid.start_at + 5) == Hit{Part::start, 0});
    CHECK(hit(mid, 1000, 4, mid.first + 44 + 5) == Hit{Part::window, 1});
    // a full bar keeps clear of the clock and of the left edge
    const Layout full = centred(lay_out(400, 20, 40, 200, 4, 40, 40), 400, 4);
    CHECK(full.start_at == 20);
    CHECK(full.first + full.shown * 44 - 4 <= 400 - 200 - 4);
    const Layout right = centred(lay_out(1000, 12, 40, 600, 4, 40, 40), 1000, 4);
    CHECK(right.start_at >= 4);
    CHECK(right.first + right.shown * 44 - 4 <= 1000 - 600 - 4);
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
    const int widgets[] = {48, 60}; // texts of extensions stand before everything else
    CHECK(side_width(2, true, 28, 32, 56, 96, 0, widgets) == 108 + 56 + 64 + 56 + 96);
    CHECK(side_hit(47, 2, true, 28, 32, 56, 96, 0, widgets) == SideHit{Side::widget, 0});
    CHECK(side_hit(48, 2, true, 28, 32, 56, 96, 0, widgets) == SideHit{Side::widget, 1});
    CHECK(side_hit(108, 2, true, 28, 32, 56, 96, 0, widgets) == SideHit{Side::tray, 0});
    CHECK(side_hit(-1, 2, true, 28, 32, 56, 96) == SideHit{});
    // the input language, 34 wide, stands between the tray and the network
    CHECK(side_width(2, true, 28, 32, 56, 96, 34) == 56 + 34 + 64 + 56 + 96);
    CHECK(side_hit(55, 2, true, 28, 32, 56, 96, 34) == SideHit{Side::tray, 1});
    CHECK(side_hit(56, 2, true, 28, 32, 56, 96, 34) == SideHit{Side::input, 0});
    CHECK(side_hit(89, 2, true, 28, 32, 56, 96, 34) == SideHit{Side::input, 0});
    CHECK(side_hit(90, 2, true, 28, 32, 56, 96, 34) == SideHit{Side::network, 0});
    CHECK(side_hit(0, 0, false, 28, 32, 56, 96, 34) == SideHit{Side::input, 0});
}

TEST_CASE("what the bar writes for the keyboard's language", "[taskbar]") {
    CHECK(input_label(L"eng", L"US", 0x09, false) == InputLabel{L"ENG", L"US"});
    CHECK(input_label(L"eng", L"AU", 0x09, true) == InputLabel{L"ENG", L"AU"}); // two layouts of one language differ in the second line
    CHECK(input_label(L"deu", L"", 0x07, false) == InputLabel{L"DEU", L""});
    CHECK(input_label(L"zho", L"CN", 0x04, true) == InputLabel{L"ZHO", L"\x4E2D"});
    CHECK(input_label(L"zho", L"CN", 0x04, false) == InputLabel{L"ZHO", L"\x82F1"});
    CHECK(input_label(L"jpn", L"JP", 0x11, true) == InputLabel{L"JPN", L"\x3042"});
    CHECK(input_label(L"jpn", L"JP", 0x11, false) == InputLabel{L"JPN", L"A"});
    CHECK(input_label(L"kor", L"KR", 0x12, true) == InputLabel{L"KOR", L"\xAC00"});
    CHECK(input_label(L"", L"", 0, false) == InputLabel{});
    CHECK(input_label(L"english", L"USA!", 0x09, false) == InputLabel{L"ENG", L"USA"});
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

    // a bar nobody has pinned to: ours first, Explorer gives way to ours, nothing twice
    const std::vector<std::wstring> ours = {L"C:\\Program Files\\WinCpp\\files\\wincpp-files.exe", L"C:\\Program Files\\WinCpp\\settings\\wincpp-settings.exe"};
    const std::vector<std::wstring> theirs = {L"C:\\Windows\\explorer.exe", L"D:\\opera\\opera.exe", L"", L"d:\\OPERA\\opera.exe", L"C:\\Program Files\\WinCpp\\files\\wincpp-files.exe"};
    CHECK(first_pins(ours, theirs) == std::vector<std::wstring>{ours[0], ours[1], L"D:\\opera\\opera.exe"});
    CHECK(first_pins({}, theirs) == std::vector<std::wstring>{theirs[0], theirs[1], theirs[4]});
    CHECK(first_pins({}, {}).empty());

    const std::vector<std::wstring> two = {L"C:\\a.exe1", L"C:\\b.exe2"}; // arrange only compares
    // windows: b, x, a, (unknown), a
    const std::vector<std::wstring> windows = {L"c:\\B.EXE2", L"C:\\x.exe", L"C:\\a.exe1", L"", L"C:\\a.exe1"};
    CHECK(arrange(two, windows) == std::vector<Item>{{0, 2, {4}}, {1, 0}, {-1, 1}, {-1, 3}}); // a's two windows are one button
    CHECK(arrange(two, {}) == std::vector<Item>{{0, -1}, {1, -1}}); // nothing runs: the pins themselves
    CHECK(arrange({}, windows) == std::vector<Item>{{-1, 0}, {-1, 1}, {-1, 2, {4}}, {-1, 3}});
    // windows whose program is unknown are never one button
    CHECK(arrange({}, {L"", L"", L"C:\\x.exe", L"c:\\X.EXE", L"C:\\x.exe"}) == std::vector<Item>{{-1, 0}, {-1, 1}, {-1, 2, {3, 4}}});
    CHECK(arrange({}, {}).empty());
}

TEST_CASE("the bar hides only for a window that covers the whole screen", "[taskbar]") {
    const Box screen{0, 0, 2560, 1440};
    CHECK(fills({0, 0, 2560, 1440}, screen));
    // a click on the desktop of any screen must not hide that screen's bar
    CHECK(desktop_class(L"WinCppDesktop"));
    CHECK(desktop_class(L"WinCppDesktopSide"));
    CHECK(desktop_class(L"Progman"));
    CHECK(desktop_class(L"WorkerW"));
    CHECK(!desktop_class(L"WinCppFiles"));
    CHECK(!desktop_class(L"Chrome_WidgetWin_1"));
    CHECK(!desktop_class(L""));
    CHECK(fills({-8, -8, 2568, 1448}, screen));       // a borderless game that overshoots
    CHECK(!fills({0, 0, 2560, 1396}, screen));        // maximized: it ends where the bar begins
    CHECK(!fills({100, 100, 900, 700}, screen));
    CHECK(!fills({0, 0, 2560, 1440}, Box{0, 0, 0, 0})); // no screen known
    CHECK(kept_free(false, 48) == 48);
    CHECK(kept_free(true, 48) > 0); // under a dock too a maximized window must not have the whole screen
    CHECK(!fills({0, 0, 2560, 1440 - kept_free(true, 48)}, screen));
}

TEST_CASE("the same picture has the same mark, and a changed pixel another", "[taskbar]") {
    std::vector<std::uint8_t> picture(4 * 37 + 3); // a length that is no multiple of eight
    for (std::size_t i = 0; i < picture.size(); ++i) {
        picture[i] = static_cast<std::uint8_t>(i * 7);
    }
    const std::uint64_t mark = mark_of(picture.data(), picture.size());
    CHECK(mark != 0);
    CHECK(mark_of(picture.data(), picture.size()) == mark);
    picture[5] ^= 1;
    CHECK(mark_of(picture.data(), picture.size()) != mark);
    picture[5] ^= 1;
    picture.back() ^= 1; // the bytes after the last whole step count too
    CHECK(mark_of(picture.data(), picture.size()) != mark);
    CHECK(mark_of(picture.data(), 0) == 0);
    CHECK(mark_of(nullptr, 16) == 0);
}

TEST_CASE("the balloon of a tray icon is read, cut and cleaned", "[taskbar]") {
    const auto put = [](std::string& bytes, std::size_t at, std::wstring_view text) {
        for (std::size_t i = 0; i < text.size(); ++i) {
            bytes[at + 2 * i] = static_cast<char>(text[i] & 0xFF);
            bytes[at + 2 * i + 1] = static_cast<char>(text[i] >> 8);
        }
    };
    constexpr std::size_t kText = 296, kTitle = 812;
    std::string bytes = tray_bytes(1, 0x5000, 7, 0x10);
    put(bytes, kText, L"It is safe\nto go");
    put(bytes, kTitle, L"USB");
    const auto got = parse_tray(bytes);
    REQUIRE(got);
    CHECK(got->has_balloon);
    CHECK(got->balloon_title == L"USB");
    CHECK(got->balloon_text == L"It is safe to go");
    // the flag decides, not what lies in the bytes; and a message that is too short has none
    put32(bytes, 20, 4);
    CHECK(!parse_tray(bytes)->has_balloon);
    put32(bytes, 20, 0x10);
    CHECK(!parse_tray(bytes.substr(0, 700))->has_balloon);
    // no end marks: the texts stop at their fields
    put(bytes, kText, std::wstring(256, L'x'));
    put(bytes, kTitle, std::wstring(64, L'y'));
    CHECK(parse_tray(bytes)->balloon_text == std::wstring(255, L'x'));
    CHECK(parse_tray(bytes)->balloon_title == std::wstring(63, L'y'));
}

TEST_CASE("an argument from another program stays one argument", "[taskbar]") {
    CHECK(quoted(L"") == L"\"\"");
    CHECK(quoted(L"two words") == L"\"two words\"");
    for (const std::wstring text : {LR"(say "hi" --open x)", LR"(C:\dir\)", LR"(a\\"b)", LR"(\")"}) {
        int count = 0;
        const std::wstring line = L"x.exe " + wincpp::taskbar::quoted(text) + L" end";
        wchar_t** parts = CommandLineToArgvW(line.c_str(), &count);
        REQUIRE(parts != nullptr);
        CHECK(count == 3);
        CHECK(std::wstring(parts[1]) == text);
        LocalFree(parts);
    }
}

TEST_CASE("without Explorer the keys for windows are ours", "[taskbar]") {
    constexpr unsigned kWin = 0x5B;
    constexpr ShellKeys kAll{true, true, true};
    const auto press = [](unsigned vk, bool others, bool shift, ShellKeys shell) {
        KeyState s;
        on_key(s, kWin, true, false, true, true);
        return on_key(s, vk, true, others, true, true, shift, true, true, shell);
    };
    CHECK(press('1', false, false, kAll) == KeyResult{KeyAction::number, true, false, 0});
    CHECK(press('9', false, false, kAll) == KeyResult{KeyAction::number, true, false, 8});
    CHECK(press('3', true, true, kAll) == KeyResult{KeyAction::number_new, true, false, 2});
    CHECK(press('0', false, false, kAll) == KeyResult{});
    CHECK(press('D', false, false, kAll) == KeyResult{KeyAction::desktop, true, false});
    CHECK(press('M', false, false, kAll) == KeyResult{KeyAction::minimize_all, true, false});
    CHECK(press('M', true, true, kAll) == KeyResult{KeyAction::restore_all, true, false});
    CHECK(press(0x24, false, false, kAll) == KeyResult{KeyAction::others_down, true, false});
    CHECK(press('N', false, false, kAll) == KeyResult{KeyAction::notices, true, false});
    CHECK(press('S', false, false, kAll) == KeyResult{KeyAction::start, true, false});
    CHECK(press('D', true, false, kAll) == KeyResult{}); // Win+Ctrl+D makes a virtual desktop
    CHECK(press('N', true, false, kAll) == KeyResult{});
    // with Explorer there they stay Explorer's
    for (const unsigned vk : {unsigned{'1'}, unsigned{'D'}, unsigned{'M'}, unsigned{'N'}, unsigned{'S'}, 0x24U}) {
        CHECK(press(vk, false, false, {}) == KeyResult{});
    }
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

    // other Win combinations stay Windows'
    CHECK(on_key(s, kWin, true, false, true, true) == KeyResult{});
    CHECK(on_key(s, 'E', true, false, true, true) == KeyResult{});
    CHECK(on_key(s, 'E', false, false, true, true) == KeyResult{});
    CHECK(on_key(s, 'R', true, true, true, true) == KeyResult{}); // Win+Shift+R
    CHECK(on_key(s, kWin, false, false, true, true) == KeyResult{});

    // Win+Shift+S is the screen snip; with Ctrl or Alt as well, or without Shift, it is not
    CHECK(on_key(s, kWin, true, false, true, true) == KeyResult{});
    CHECK(on_key(s, 'S', true, true, true, true, true) == KeyResult{KeyAction::snip, true, false});
    {
        // a pin dragged along the bar takes the place it is dropped on
        std::vector<std::wstring> pins = {L"a", L"b", L"c", L"d"};
        CHECK(move_pin(pins, 0, 2));
        CHECK(pins == std::vector<std::wstring>{L"b", L"c", L"a", L"d"});
        CHECK(move_pin(pins, 3, 0));
        CHECK(pins == std::vector<std::wstring>{L"d", L"b", L"c", L"a"});
        CHECK_FALSE(move_pin(pins, 1, 1));
        CHECK_FALSE(move_pin(pins, 1, 4));
        CHECK(pins == std::vector<std::wstring>{L"d", L"b", L"c", L"a"});
    }
    {
        // Win+E is ours only while our file manager is installed; otherwise Windows keeps it
        KeyState e;
        on_key(e, 0x5B, true, false, true, true);
        CHECK(on_key(e, 'E', true, false, true, true, false, false) == KeyResult{});
        CHECK(on_key(e, 'E', true, false, true, true, false, true) == KeyResult{KeyAction::files, true, false});
        // and Win+V while our clipboard list is
        CHECK(on_key(e, 'V', true, false, true, true, false, true, false) == KeyResult{});
        CHECK(on_key(e, 'V', true, false, true, true, false, true, true) == KeyResult{KeyAction::clip, true, false});
        CHECK(on_key(e, 'V', false, false, true, true, false, true, true) == KeyResult{KeyAction::none, true, false});
    }
    CHECK(on_key(s, 'S', false, true, true, true, true) == KeyResult{KeyAction::none, true, false});
    CHECK(on_key(s, 'S', true, true, true, true, false) == KeyResult{});
    CHECK(on_key(s, 'S', false, true, true, true, false) == KeyResult{});
    CHECK(on_key(s, 'S', true, false, true, true, false) == KeyResult{});
    CHECK(on_key(s, 'S', false, false, true, true, false) == KeyResult{});
    CHECK(on_key(s, kWin, false, false, true, true) == KeyResult{KeyAction::none, false, true});

    // without our program the key is left to Windows
    CHECK(on_key(s, 0x5C, true, false, false, false) == KeyResult{});
    CHECK(on_key(s, 'R', true, false, false, true) == KeyResult{});
    CHECK(on_key(s, 'I', true, false, true, false) == KeyResult{});
    CHECK(on_key(s, 'R', false, false, false, true) == KeyResult{});
    CHECK(on_key(s, 0x5C, false, false, false, false) == KeyResult{});
}

TEST_CASE("the Windows key by itself opens our Start menu, not Windows'", "[taskbar]") {
    constexpr unsigned kWin = 0x5B, kRightWin = 0x5C;
    KeyState s;
    CHECK(on_key(s, kWin, true, false, true, true) == KeyResult{});
    CHECK(on_key(s, kWin, true, false, true, true) == KeyResult{}); // held: the key repeats
    CHECK(on_key(s, kWin, false, false, true, true) == KeyResult{KeyAction::start, false, true});
    CHECK(on_key(s, kRightWin, true, false, false, false) == KeyResult{});
    CHECK(on_key(s, kRightWin, false, false, false, false) == KeyResult{KeyAction::start, false, true}); // needs no other program
    // with another key in between it was a combination: Windows' (Win+E, Win+L, Win+D ...)
    CHECK(on_key(s, kWin, true, false, true, true) == KeyResult{});
    CHECK(on_key(s, 'D', true, false, true, true) == KeyResult{});
    CHECK(on_key(s, 'D', false, false, true, true) == KeyResult{});
    CHECK(on_key(s, kWin, false, false, true, true) == KeyResult{});
    // Ctrl+Win, or Win let go while Shift is down: not a tap
    CHECK(on_key(s, kWin, true, true, true, true) == KeyResult{});
    CHECK(on_key(s, kWin, false, false, true, true) == KeyResult{});
    CHECK(on_key(s, kWin, true, false, true, true) == KeyResult{});
    CHECK(on_key(s, kWin, false, true, true, true) == KeyResult{});
    // a release without a press seen (the hook started while the key was down) is nothing
    CHECK(on_key(s, kWin, false, false, true, true) == KeyResult{});
}

TEST_CASE("the Start menu lists programs, not what installers leave beside them", "[taskbar]") {
    CHECK(program_name(L"Notepad.lnk") == L"Notepad");
    CHECK(program_name(L"Tool.APPREF-MS") == L"Tool");
    CHECK(program_name(L"Site.url") == L"Site");
    CHECK(program_name(L"plain") == L"plain");
    CHECK(program_name(L".lnk") == L".lnk");
    CHECK(start_worthy(L"Notepad.lnk"));
    CHECK(start_worthy(L"Tool.appref-ms"));
    for (const wchar_t* junk : {L"Uninstall Tool.lnk", L"README.lnk", L"Tool Help.lnk", L"Visit the Website.lnk", L"Tool on the web.url", L"License.lnk", L"notes.txt", L"desktop.ini"}) {
        CHECK(!start_worthy(junk));
    }
    const auto all = arrange_programs({{L"notepad", L"C:\\me\\notepad.lnk"}, {L"Zed", L"C:\\me\\Zed.lnk"}}, {{L"Calc", L"C:\\all\\Calc.lnk"}, {L"Notepad", L"C:\\all\\Notepad.lnk"}});
    REQUIRE(all.size() == 3);
    CHECK(all[0].name == L"Calc");
    CHECK(all[1].path == L"C:\\me\\notepad.lnk"); // of two with one name the user's own stays
    CHECK(all[2].name == L"Zed");
    CHECK(arrange_programs({}, {}).empty());
}

TEST_CASE("all apps stand under their first letters", "[taskbar]") {
    CHECK(heading_of(L"axe") == L'A');
    CHECK(heading_of(L"Axe") == L'A'); // small and capital letters together
    CHECK(heading_of(L" zed") == L'Z');
    CHECK(heading_of(L"\x00E9lan") == L'E'); // é
    CHECK(heading_of(L"7-Zip") == L'#');
    CHECK(heading_of(L"(x)") == L'#');
    CHECK(heading_of(L"") == L'#');
    CHECK(heading_of(L"\x044F\x0431") == L'\x042F');  // Cyrillic: its own capital
    CHECK(heading_of(L"\x0439\x043E") == L'\x0419');  // й is a letter, not и with an accent
    CHECK(heading_of(L"\xD55C\xAE00") == L'\x314E');  // Korean: the first consonant
    CHECK(heading_of(L"\x8BA1\x7B97") == heading_of(L"\x7167\x7247")); // Chinese characters share one

    const std::vector<Program> programs = {{L"7-Zip", L"z"}, {L"apple", L"a"}, {L"Axe", L"b"}, {L"Zed", L"c"}, {L"\x00C4pfel", L"d"}}; // Ä sorts after Z
    std::vector<std::size_t> shown = {0, 1, 2, 3, 4};
    const std::vector<ListRow> rows = under_headings(programs, shown);
    CHECK(shown == std::vector<std::size_t>{0, 1, 2, 4, 3});
    CHECK(rows == std::vector<ListRow>{{L'#', 0}, {0, 0}, {L'A', 1}, {0, 1}, {0, 2}, {0, 3}, {L'Z', 4}, {0, 4}});
    std::vector<std::size_t> none;
    CHECK(under_headings(programs, none).empty());
    CHECK(plain_rows(2) == std::vector<ListRow>{{0, 0}, {0, 1}});
    CHECK(plain_rows(0).empty());
}

TEST_CASE("the Start menu remembers what was started from it, newest first", "[taskbar]") {
    std::vector<std::wstring> list;
    remember(list, L"C:\\a.lnk");
    remember(list, L"C:\\b.lnk");
    remember(list, L"c:\\A.LNK"); // the same one again, any case: moved up
    CHECK(list == std::vector<std::wstring>{L"c:\\A.LNK", L"C:\\b.lnk"});
    remember(list, L"");
    remember(list, L"two\nlines");
    CHECK(list.size() == 2);

    const std::string bytes = format_recent(list);
    CHECK(bytes == "wincpp-history 1\nc:\\A.LNK\nC:\\b.lnk\n");
    CHECK(parse_recent(bytes) == list);
    CHECK(parse_recent("wincpp-history 1\r\none\r\n\r\nbad\x01line\r\n") == std::vector<std::wstring>{L"one"});
    CHECK(parse_recent("wincpp-history 1") == std::vector<std::wstring>{});
    CHECK(!parse_recent("wincpp-history 2\nC:\\a.lnk\n")); // a newer version: not read, and so never written over
    CHECK(!parse_recent(""));

    const std::vector<Program> programs = {{L"B", L"C:\\b.lnk"}, {L"A", L"C:\\a.lnk"}, {L"C", L"C:\\c.lnk"}};
    CHECK(recent_programs(programs, list, 12) == std::vector<std::size_t>{1, 0});
    CHECK(recent_programs(programs, list, 1) == std::vector<std::size_t>{1});
    CHECK(recent_programs(programs, {L"C:\\gone.lnk", L"C:\\c.lnk"}, 12) == std::vector<std::size_t>{2});
    for (int i = 0; i < 100; ++i) {
        remember(list, L"C:\\" + std::to_wstring(i) + L".lnk");
    }
    CHECK(list.size() == kMaxRecent);
    CHECK(list.front() == L"C:\\99.lnk");
}

TEST_CASE("the Start menu's box is edited anywhere in its line", "[taskbar]") {
    Line line;
    CHECK(line_insert(line, L"note pad", 100));
    CHECK(line == Line{L"note pad", 8});
    CHECK(line_key(line, LineKey::home));
    CHECK(!line_key(line, LineKey::left));
    CHECK(!line_key(line, LineKey::back));
    CHECK(line_key(line, LineKey::word_right));
    CHECK(line.caret == 5);
    CHECK(line_insert(line, L"s", 100));
    CHECK(line == Line{L"note spad", 6});
    CHECK(line_key(line, LineKey::del));
    CHECK(line == Line{L"note sad", 6});
    CHECK(line_key(line, LineKey::back));
    CHECK(line == Line{L"note ad", 5});
    CHECK(line_key(line, LineKey::word_back));
    CHECK(line == Line{L"ad", 0});
    CHECK(line_key(line, LineKey::end));
    CHECK(!line_key(line, LineKey::right));
    CHECK(!line_key(line, LineKey::del));
    CHECK(line_key(line, LineKey::word_left));
    CHECK(line.caret == 0);
    // a character of two halves is one step and one deletion
    Line face{L"a\xD83D\xDE00" L"b", 3};
    CHECK(line_key(face, LineKey::left));
    CHECK(face.caret == 1);
    CHECK(line_key(face, LineKey::right));
    CHECK(face.caret == 3);
    CHECK(line_key(face, LineKey::back));
    CHECK(face == Line{L"ab", 1});
    // what is put in: one line, no control characters, never past the limit and never half a character
    Line pasted{L"ab", 1};
    CHECK(line_insert(pasted, L"x\ty\r\nz", 100));
    CHECK(pasted == Line{L"axyb", 3});
    CHECK(!line_insert(pasted, L"\r\nq", 100));
    CHECK(line_insert(pasted, L"12345", 6));
    CHECK(pasted == Line{L"axy12b", 5});
    CHECK(!line_insert(pasted, L"9", 6));
    Line tight{L"abc", 3};
    CHECK(!line_insert(tight, L"\xD83D\xDE00", 4));
    CHECK(tight == Line{L"abc", 3});
    Line beyond{L"ab", 9};
    CHECK(line_insert(beyond, L"c", 10));
    CHECK(beyond == Line{L"abc", 3});
}

TEST_CASE("typing in the Start menu finds programs, those that begin with the text first", "[taskbar]") {
    const std::vector<Program> programs{{L"Calculator", L"1"}, {L"Google Chrome", L"2"}, {L"Character Map", L"3"}, {L"Visual Studio Code", L"4"}, {L"Chrome Remote Desktop", L"5"}};
    CHECK(find_programs(programs, L"") == std::vector<std::size_t>{0, 1, 2, 3, 4});
    CHECK(find_programs(programs, L"   ") == std::vector<std::size_t>{0, 1, 2, 3, 4});
    CHECK(find_programs(programs, L"chr") == std::vector<std::size_t>{4, 1});
    CHECK(find_programs(programs, L"CODE visual") == std::vector<std::size_t>{3});
    CHECK(find_programs(programs, L"c") == std::vector<std::size_t>{0, 2, 4, 1, 3});
    CHECK(find_programs(programs, L"xyz").empty());
    CHECK(find_programs({}, L"a").empty());
}

TEST_CASE("the Start menu opens beside the bar and stays on the screen", "[taskbar]") {
    const Box screen{0, 0, 1920, 1080};
    // a bar at the bottom: the menu stands on it
    const Box up = menu_place({0, 1036, 1920, 1080}, screen, 380, 540);
    CHECK(up.left == 0);
    CHECK(up.bottom == 1036);
    CHECK(up.top == 496);
    // a bar at the top: the menu hangs under it
    const Box down = menu_place({0, 0, 1920, 44}, screen, 380, 540);
    CHECK(down.top == 44);
    CHECK(down.bottom == 584);
    // a second screen to the left, with negative coordinates
    const Box other = menu_place({-1280, 980, 0, 1024}, {-1280, 0, 0, 1024}, 380, 540);
    CHECK(other.left == -1280);
    CHECK(other.bottom == 980);
    // a menu bigger than the screen is cut to it, a preview strip in mid-screen keeps the menu on the screen
    const Box big = menu_place({0, 560, 800, 600}, {0, 0, 800, 600}, 2000, 2000);
    CHECK(big.left == 0);
    CHECK(big.right == 800);
    CHECK(big.top == 0);
    CHECK(big.bottom == 600);
    const Box mid = menu_place({700, 500, 1500, 544}, screen, 380, 540);
    CHECK(mid.top >= 0);
    CHECK(mid.bottom <= 1080);
    CHECK(mid.left == 700);
    // the grid of pinned programs: 6 in a row, 80 by 84
    CHECK(grid_at(0, 0, 80, 84, 6, 8) == std::size_t{0});
    CHECK(grid_at(479, 83, 80, 84, 6, 8) == std::size_t{5});
    CHECK(grid_at(85, 90, 80, 84, 6, 8) == std::size_t{7});
    CHECK_FALSE(grid_at(170, 90, 80, 84, 6, 8).has_value()); // the empty rest of the last row
    CHECK_FALSE(grid_at(480, 10, 80, 84, 6, 8).has_value());
    CHECK_FALSE(grid_at(-1, 10, 80, 84, 6, 8).has_value());
    CHECK_FALSE(grid_at(10, 400, 80, 84, 6, 8).has_value());
    CHECK_FALSE(grid_at(10, 10, 0, 84, 6, 8).has_value());
    // eight cells, six in a row: 0..5 over 6 and 7
    CHECK(grid_step(0, Step::left, 6, 8) == 0u);
    CHECK(grid_step(3, Step::left, 6, 8) == 2u);
    CHECK(grid_step(7, Step::right, 6, 8) == 7u);
    CHECK(grid_step(5, Step::right, 6, 8) == 6u);
    CHECK(grid_step(1, Step::down, 6, 8) == 7u);
    CHECK(grid_step(4, Step::down, 6, 8) == 7u); // nothing under it: the last one
    CHECK_FALSE(grid_step(7, Step::down, 6, 8).has_value());
    CHECK(grid_step(6, Step::up, 6, 8) == 0u);
    CHECK_FALSE(grid_step(2, Step::up, 6, 8).has_value());
    CHECK_FALSE(grid_step(9, Step::left, 6, 8).has_value());
    CHECK_FALSE(grid_step(0, Step::down, 0, 8).has_value());
    CHECK(grid_rows(0, 6, 2) == 0);
    CHECK(grid_rows(6, 6, 2) == 1);
    CHECK(grid_rows(7, 6, 2) == 2);
    CHECK(grid_rows(40, 6, 2) == 2);
    // over the middle of the bar when asked, still on the screen
    CHECK(menu_place({0, 1036, 1920, 1080}, screen, 380, 540, 960).left == 770);
    CHECK(menu_place({0, 1036, 1920, 1080}, screen, 380, 540, 100).left == 0);
    CHECK(menu_place({0, 1036, 1920, 1080}, screen, 380, 540, 1900).right == 1920);
}

TEST_CASE("the dock floats centred in its strip", "[taskbar]") {
    const Box strip{0, 1028, 1920, 1080};
    const Box dock = dock_place(strip, 900, 8);
    CHECK(dock.left == 510);
    CHECK(dock.right == 1410);
    CHECK(dock.top == 1028);
    CHECK(dock.bottom == 1072);
    // many windows: never wider than the strip less its gaps; few: never a stub
    CHECK(dock_place(strip, 5000, 8).left == 8);
    CHECK(dock_place(strip, 5000, 8).right == 1912);
    CHECK(dock_place(strip, 10, 8).right - dock_place(strip, 10, 8).left == 480);
    // a second screen at negative coordinates
    const Box other = dock_place({-1280, 980, 0, 1024}, 600, 8);
    CHECK(other.left == -940);
    CHECK(other.right == -340);
    // no room to float: the strip itself
    CHECK(dock_place({0, 0, 10, 44}, 600, 8).right == 10);
    CHECK(dock_place({0, 0, 800, 6}, 600, 8).bottom == 6);
}

TEST_CASE("a program that is to stay off is looked for often after a start and an end, and let be when it keeps coming", "[taskbar]") {
    KeepOff quiet;
    CHECK(quiet.due(0));
    CHECK(quiet.due(KeepOff::kClose));
    CHECK(!quiet.due(41));
    CHECK(quiet.due(50)); // every ten seconds from there on
    quiet.ended(50);
    CHECK(quiet.due(51));
    CHECK(quiet.due(80));
    CHECK(!quiet.due(81));
    // something asks for it again and again: after twenty ends there is a rest until ten minutes after the first
    for (int i = 1; i < KeepOff::kMost; ++i) {
        CHECK(quiet.due(50 + i));
        quiet.ended(50 + i);
    }
    CHECK(!quiet.due(70));
    CHECK(!quiet.due(640));
    CHECK(quiet.due(650));
    quiet.ended(650); // a new span
    CHECK(quiet.due(651));
}

// Not part of a normal run: prints what this PC types with. `wincpp-tests "[.inputs]"`.
TEST_CASE("the keyboard layouts and input methods of this PC", "[.inputs]") {
    const wincpp::taskbar::inputs::Now at = wincpp::taskbar::inputs::now();
    WARN("without the text services:");
    for (const wincpp::taskbar::inputs::Method& method : wincpp::taskbar::inputs::list(at)) {
        WARN((method.current ? "* " : "  ") << wincpp::to_utf8(method.name));
    }
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    WARN("with them:");
    WARN("now: " << wincpp::to_utf8(at.language) << " " << wincpp::to_utf8(at.country) << " | " << wincpp::to_utf8(at.name) << " | native " << at.native);
    for (const wincpp::taskbar::inputs::Method& method : wincpp::taskbar::inputs::list(at)) {
        WARN((method.current ? "* " : "  ") << wincpp::to_utf8(method.name) << (method.layout != nullptr ? " (layout)" : " (input method)"));
    }
    if (com) {
        CoUninitialize();
    }
}
