#include <catch2/catch_test_macros.hpp>

#include <map>
#include <string>
#include <vector>

#include "deskcore.h"

using namespace wincpp::desktop;

TEST_CASE("a shortcut shows without its extension, a file with it", "[desktop]") {
    CHECK(label_of(L"Notepad.lnk") == L"Notepad");
    CHECK(label_of(L"Site.URL") == L"Site");
    CHECK(label_of(L"old.pif") == L"old");
    CHECK(label_of(L"notes.txt") == L"notes.txt");
    CHECK(label_of(L"a.b.lnk") == L"a.b");
    CHECK(label_of(L"folder") == L"folder");
    CHECK(label_of(L".lnk") == L".lnk"); // a name that is only an extension stays
    CHECK(label_of(L"") == L"");
    CHECK(is_shortcut(L"a.LNK"));
    CHECK(is_shortcut(L"a.url"));
    CHECK(!is_shortcut(L"a.txt"));
    CHECK(!is_shortcut(L".lnk"));
    CHECK(!is_shortcut(L"lnk"));
}

TEST_CASE("both desktop folders show as one, in name order", "[desktop]") {
    const auto all = merge({{L"C:\\me\\b.txt", L"b.txt"}, {L"C:\\me\\File 10", L"File 10"}, {L"C:\\me\\Same", L"Same"}},
        {{L"C:\\all\\A.lnk", L"A"}, {L"C:\\all\\file 2", L"file 2"}, {L"C:\\all\\Same.lnk", L"Same"}});
    std::vector<std::wstring> labels;
    for (const Icon& icon : all) {
        labels.push_back(icon.label);
    }
    CHECK(labels == std::vector<std::wstring>{L"A", L"b.txt", L"file 2", L"File 10", L"Same", L"Same"});
    CHECK(all[4].path == L"C:\\me\\Same"); // of two with one name the user's own comes first
    CHECK(merge({}, {}).empty());
}

TEST_CASE("icons stand in the cells of a grid", "[desktop]") {
    // 500 x 350 with margin 10: 4 columns of 100, 3 rows of 110
    const Grid g = grid(500, 350, 100, 110, 10);
    CHECK(g.columns == 4);
    CHECK(g.rows == 3);
    CHECK(spot_of(g, {0, 0}) == Spot{10, 10});
    CHECK(spot_of(g, {0, 2}) == Spot{10, 230});
    CHECK(spot_of(g, {3, 1}) == Spot{310, 120});
    CHECK(cell_at(g, 10, 10) == Cell{0, 0});
    CHECK(cell_at(g, 109, 119) == Cell{0, 0});
    CHECK(cell_at(g, 110, 120) == Cell{1, 1});
    CHECK(!cell_at(g, 5, 50));   // the margin
    CHECK(!cell_at(g, 50, 5));
    CHECK(!cell_at(g, 50, 345)); // under the last row
    CHECK(!cell_at(g, 450, 50)); // past the last column
    // a window smaller than one cell still has one row and one column, and sizes of nothing do not divide by zero
    const Grid tiny = grid(20, 20, 100, 110, 10);
    CHECK(tiny.rows == 1);
    CHECK(tiny.columns == 1);
    const Grid broken = grid(500, 350, 0, -3, -1);
    CHECK(broken.cell_w == 1);
    CHECK(broken.cell_h == 1);
    CHECK(broken.margin == 0);
}

TEST_CASE("icons keep the places the user gave them, the rest fill the main screen", "[desktop]") {
    const Grid main_screen = grid(500, 350, 100, 110, 10); // 4 columns, 3 rows
    const Grid second = grid(300, 240, 100, 110, 10);      // 2 columns, 2 rows
    const std::vector<Grid> one{main_screen}, two{main_screen, second};
    const std::vector<Icon> icons{{L"C:\\d\\A", L"A"}, {L"C:\\d\\B", L"B"}, {L"C:\\d\\C", L"C"}, {L"C:\\d\\D", L"D"}, {L"C:\\d\\E", L"E"}};
    // nothing remembered: down the first column of the main screen, then the next
    CHECK(arrange(icons, {}, two) == std::vector<Place>{{0, {0, 0}}, {0, {0, 1}}, {0, {0, 2}}, {0, {1, 0}}, {0, {1, 1}}});
    // B and C both want one cell: the first in the list has it. D was put where B would have stood, E on the second
    // screen, A outside every grid
    const Places places{{L"c:\\d\\a", {0, {9, 9}}}, {L"c:\\d\\b", {0, {3, 2}}}, {L"c:\\d\\c", {0, {3, 2}}}, {L"c:\\d\\d", {0, {0, 1}}}, {L"c:\\d\\e", {1, {1, 1}}}};
    const auto where = arrange(icons, places, two);
    CHECK(where == std::vector<Place>{{0, {0, 0}}, {0, {3, 2}}, {0, {0, 2}}, {0, {0, 1}}, {1, {1, 1}}});
    CHECK(icon_on(where, {0, {0, 1}}) == 3);
    CHECK(icon_on(where, {1, {1, 1}}) == 4);
    CHECK(icon_on(where, {1, {0, 1}}) == -1);
    // the second screen was unplugged: its icon comes to the main one
    CHECK(arrange(icons, places, one)[4] == Place{0, {1, 0}});
    // a cell that the second screen's grid does not have
    CHECK(arrange(icons, {{L"c:\\d\\a", {1, {2, 0}}}}, two)[0] == Place{0, {0, 0}});
    CHECK(arrange(icons, {{L"c:\\d\\a", {-1, {0, 0}}}, {L"c:\\d\\b", {0, {-1, 0}}}}, two)[1] == Place{0, {0, 1}});
    // more icons than cells: on to the right, never two on one cell
    std::vector<Icon> many;
    for (int i = 0; i < 20; ++i) {
        many.push_back({L"C:\\d\\" + std::to_wstring(i), std::to_wstring(i)});
    }
    const auto all = arrange(many, {}, one);
    CHECK(all[12] == Place{0, {4, 0}});
    for (std::size_t i = 0; i < all.size(); ++i) {
        CHECK(icon_on(all, all[i]) == static_cast<int>(i));
    }
    CHECK(arrange({}, places, two).empty());
    CHECK(arrange(icons, places, {}).empty());
}

TEST_CASE("a dropped icon takes its new place, and one that stood there takes the old", "[desktop]") {
    const std::vector<Grid> grids{grid(500, 350, 100, 110, 10), grid(300, 240, 100, 110, 10)};
    const std::vector<Icon> icons{{L"C:\\d\\A", L"A"}, {L"C:\\d\\B", L"B"}, {L"C:\\d\\C", L"C"}};
    const auto where = arrange(icons, {}, grids); // {0,0} {0,1} {0,2} on the main screen
    const Places to_second = after_drop(icons, where, 0, {1, {1, 0}});
    CHECK(arrange(icons, to_second, grids) == std::vector<Place>{{1, {1, 0}}, {0, {0, 1}}, {0, {0, 2}}}); // the others stay where they stood
    const Places swapped = after_drop(icons, where, 0, {0, {0, 2}});
    CHECK(arrange(icons, swapped, grids) == std::vector<Place>{{0, {0, 2}}, {0, {0, 1}}, {0, {0, 0}}});
    CHECK(after_drop(icons, where, 0, {0, {0, 0}}) == after_drop(icons, where, 1, {0, {0, 1}})); // onto itself: nothing moves
    CHECK(after_drop(icons, where, 7, {0, {1, 1}}).empty());
    CHECK(after_drop(icons, {}, 0, {0, {1, 1}}).empty());
}

TEST_CASE("files stand where they were let go, and the other icons stay", "[desktop]") {
    const std::vector<Grid> grids{grid(500, 350, 100, 110, 10), grid(300, 240, 100, 110, 10)}; // 4 x 3 and 2 x 2
    const std::vector<Icon> before{{L"C:\\d\\B", L"B"}, {L"C:\\d\\D", L"D"}, {L"C:\\d\\E", L"E"}};
    Places stood;
    const auto old = arrange(before, {}, grids);
    for (std::size_t i = 0; i < before.size(); ++i) {
        stood[place_key(before[i].path)] = old[i];
    }
    // A and C arrive, in between by name; B and D keep their cells all the same
    const std::vector<Icon> now{{L"C:\\d\\A", L"A"}, {L"C:\\d\\B", L"B"}, {L"C:\\d\\C", L"C"}, {L"C:\\d\\D", L"D"}, {L"C:\\d\\E", L"E"}};
    const std::vector<std::size_t> both{0, 2};
    CHECK(arrange(now, after_arrival(now, stood, both, {0, {2, 2}}, grids), grids) == std::vector<Place>{{0, {2, 2}}, {0, {0, 0}}, {0, {3, 0}}, {0, {0, 1}}, {0, {0, 2}}});
    // on a cell that is taken: the next free one
    CHECK(arrange(now, after_arrival(now, stood, both, {0, {0, 1}}, grids), grids) == std::vector<Place>{{0, {1, 0}}, {0, {0, 0}}, {0, {1, 1}}, {0, {0, 1}}, {0, {0, 2}}});
    // on the last cell of the second screen: the second file goes on in the first column
    CHECK(arrange(now, after_arrival(now, stood, both, {1, {1, 1}}, grids), grids) == std::vector<Place>{{1, {1, 1}}, {0, {0, 0}}, {1, {0, 0}}, {0, {0, 1}}, {0, {0, 2}}});
    // icons that were there already and are put elsewhere leave their old cells
    const std::vector<std::size_t> own{0, 1};
    CHECK(arrange(before, after_arrival(before, stood, own, {0, {0, 1}}, grids), grids) == std::vector<Place>{{0, {0, 1}}, {0, {1, 0}}, {0, {0, 2}}});
    // more files than cells, a screen that is not there, an index past the end
    const std::vector<std::size_t> five{0, 1, 2, 3, 4};
    CHECK(after_arrival(now, {}, five, {1, {0, 0}}, grids).size() == 4);
    CHECK(after_arrival(now, stood, both, {2, {0, 0}}, grids) == stood);
    CHECK(after_arrival(now, stood, both, {-1, {0, 0}}, grids) == stood);
    CHECK(after_arrival(now, stood, std::vector<std::size_t>{9}, {0, {3, 0}}, grids) == stood);
}

TEST_CASE("a renamed file keeps its place", "[desktop]") {
    Layouts layouts{{"one", {{L"c:\\d\\a", {0, {1, 1}}}, {L"c:\\d\\b", {0, {2, 2}}}}}, {"two", {{L"c:\\d\\b", {1, {0, 0}}}}}};
    rename_place(layouts, L"C:\\d\\A", L"C:\\d\\New");
    CHECK(layouts == Layouts{{"one", {{L"c:\\d\\new", {0, {1, 1}}}, {L"c:\\d\\b", {0, {2, 2}}}}}, {"two", {{L"c:\\d\\b", {1, {0, 0}}}}}});
}

TEST_CASE("places are kept for each arrangement of screens by itself", "[desktop]") {
    const std::vector<Grid> big{grid(2560, 1440, 96, 108, 10), grid(1920, 1080, 96, 108, 10)};
    const std::vector<Grid> window{grid(1100, 700, 96, 108, 10)};
    CHECK(layout_key(big) == "26x13 19x9");
    CHECK(layout_key(window) == "11x6");
    CHECK(layout_key({}).empty());
    Layouts layouts;
    layouts[layout_key(big)] = {{L"c:\\d\\a.lnk", {1, {3, 4}}}, {L"c:\\d\\b", {0, {25, 12}}}};
    layouts[layout_key(window)] = {{L"c:\\d\\a.lnk", {0, {2, 2}}}};
    layouts["9x9"] = {}; // nothing placed: not written
    const std::string file = format_places(layouts);
    CHECK(file == "wincpp-desktop-places 1\nscreens 11x6\n0 2 2\tc:\\d\\a.lnk\nscreens 26x13 19x9\n1 3 4\tc:\\d\\a.lnk\n0 25 12\tc:\\d\\b\n");
    layouts.erase("9x9");
    const auto back = parse_places(file);
    REQUIRE(back);
    CHECK(*back == layouts);

    CHECK(!parse_places(""));
    // a path with bytes that are no UTF-8, or a control character, is no place
    CHECK(parse_places("wincpp-desktop-places 1\nscreens 1x1\n0 1 1\t\xB7:2\n0 0 0\tc:\\a\x01\n").value().empty());
    CHECK(!parse_places("wincpp-desktop-places 2\nscreens 1x1\n0 1 1\tc:\\x\n"));
    // lines that are no place, a place before any "screens" line, a key that is none
    const auto partly = parse_places("wincpp-desktop-places 1\n0 1 1\tc:\\early\nscreens 4x3\r\n0 1 2\tC:\\Users\\me\\Desktop\\\xC3\x84.lnk\r\nx 1 1\tc:\\a\n0 -1 0\tc:\\b\n3 1\tc:\\c\n0 4 5\t\n"
                                    "0 2 2 c:\\d\n0 99999 1\tc:\\e\n0  1 1\tc:\\f\n1 0 0\tc:\\g\nscreens ../x\n0 0 0\tc:\\h\nscreens 4x3\n0 0 0\tc:\\i");
    REQUIRE(partly);
    // (the key lowers A to Z only; the same is done when an icon is looked up, so other letters match as written)
    CHECK(*partly == Layouts{{"4x3", {{L"c:\\users\\me\\desktop\\\xC4.lnk", {0, {1, 2}}}, {L"c:\\g", {1, {0, 0}}}, {L"c:\\i", {0, {0, 0}}}}}});

    // no more than kMaxLayouts are kept, and the one in use is never the one to go
    Layouts many;
    for (int i = 1; i <= 20; ++i) {
        many[std::to_string(i + 10) + "x5"] = {{L"c:\\a", {0, {0, 0}}}};
    }
    trim_layouts(many, "11x5");
    CHECK(many.size() == kMaxLayouts);
    CHECK(many.contains("11x5"));
    CHECK(parse_places(format_places(many)).value_or(Layouts{}) == many);
}

TEST_CASE("arrow keys go to the nearest icon in their direction, on their screen", "[desktop]") {
    //   col 0   1   2   3
    // row 0:  A   .   .   E        second screen: F at {0,0}, G at {0,1}
    // row 1:  B   .   D   .
    // row 2:  C   .   .   .
    const std::vector<Place> where{{0, {0, 0}}, {0, {0, 1}}, {0, {0, 2}}, {0, {2, 1}}, {0, {3, 0}}, {1, {0, 0}}, {1, {0, 1}}};
    CHECK(moved(where, -1, Move::down, 0) == 0);
    CHECK(moved(where, 99, Move::left, 0) == 0);
    CHECK(moved(where, -1, Move::down, 1) == 5); // typed on the second screen
    CHECK(moved(where, -1, Move::down, 2) == -1);
    CHECK(moved({}, -1, Move::down, 0) == -1);
    CHECK(moved(where, 0, Move::down, 0) == 1);
    CHECK(moved(where, 2, Move::down, 0) == 2); // the bottom of a column
    CHECK(moved(where, 0, Move::up, 0) == 0);
    CHECK(moved(where, 2, Move::up, 0) == 1);
    CHECK(moved(where, 3, Move::up, 0) == 3);    // nothing above D in its column
    CHECK(moved(where, 1, Move::right, 0) == 3); // over the empty column to D
    CHECK(moved(where, 0, Move::right, 0) == 3); // the nearest column first, though E is in A's row
    CHECK(moved(where, 3, Move::right, 0) == 4);
    CHECK(moved(where, 4, Move::right, 0) == 4); // not over to the other screen
    CHECK(moved(where, 4, Move::left, 0) == 3);
    CHECK(moved(where, 3, Move::left, 0) == 1);  // in the column to the left, the icon of D's row
    CHECK(moved(where, 0, Move::left, 0) == 0);
    CHECK(moved(where, 3, Move::first, 0) == 0);
    CHECK(moved(where, 0, Move::last, 0) == 4);
    // the selected icon's screen counts, not the one the key was typed on
    CHECK(moved(where, 5, Move::down, 0) == 6);
    CHECK(moved(where, 6, Move::first, 0) == 5);
    CHECK(moved(where, 5, Move::last, 0) == 6);
}

TEST_CASE("the wallpaper fills the window and keeps its shape", "[desktop]") {
    CHECK(cover(1920, 1080, 1920, 1080) == Cover{1920, 1080, 0, 0});
    CHECK(cover(3840, 2160, 1920, 1080) == Cover{1920, 1080, 0, 0});
    // a wider picture: full height, the sides cut equally
    CHECK(cover(2000, 1000, 1000, 1000) == Cover{2000, 1000, 500, 0});
    // a taller picture: full width, top and bottom cut
    CHECK(cover(1000, 3000, 500, 500) == Cover{500, 1500, 0, 500});
    // never smaller than the window, whatever the rounding
    for (int w = 1; w < 40; ++w) {
        for (int h = 1; h < 40; ++h) {
            const Cover c = cover(7, 3, w, h);
            REQUIRE(c.w >= w);
            REQUIRE(c.h >= h);
            REQUIRE(c.x >= 0);
            REQUIRE(c.y >= 0);
            REQUIRE(c.x + w <= c.w);
            REQUIRE(c.y + h <= c.h);
        }
    }
    CHECK(cover(0, 100, 10, 10) == Cover{});
    CHECK(cover(100, 100, 0, 10) == Cover{});
    CHECK(cover(60000, 10, 60000, 60000).h == 60000); // sizes whose product passes 32 bits
}

TEST_CASE("Explorer is ended only once our taskbar and desktop are both up", "[desktop]") {
    CHECK(shell_step(false, false, 0) == ShellStep::wait);
    CHECK(shell_step(true, false, 29) == ShellStep::wait);
    CHECK(shell_step(false, true, 29) == ShellStep::wait);
    CHECK(shell_step(true, false, 30) == ShellStep::give_up); // Explorer stays the shell
    CHECK(shell_step(true, true, 0) == ShellStep::take_over);
    CHECK(shell_step(true, true, 500) == ShellStep::take_over);
}

TEST_CASE("the guard brings Explorer back when the taskbar or the desktop stays gone", "[desktop]") {
    CHECK(!must_restore(false, 0));
    CHECK(!must_restore(false, 2)); // a taskbar that restarts is not gone
    CHECK(must_restore(false, 3));
    CHECK(!must_restore(true, 9)); // Explorer is the shell: nothing to bring back
    CHECK(guarded_process(L"--guard 1234") == 1234UL);
    CHECK(guarded_process(L"--guard 4294967295") == 4294967295UL);
    CHECK(!guarded_process(L"--guard 4294967296"));
    CHECK(!guarded_process(L"--guard"));
    CHECK(!guarded_process(L"--guard 0"));
    CHECK(!guarded_process(L"--guard 12a"));
    CHECK(!guarded_process(L"--guard 99999999999"));
    CHECK(!guarded_process(L"--restore"));
}

TEST_CASE("the desktop's view is written and read back", "[desktop]") {
    const View view{IconSize::big, Sort::date, false};
    CHECK(format_view(view) == "wincpp-desktop-view 1\nsize large\nsort date\nicons off\n");
    CHECK(parse_view(format_view(view)) == view);
    CHECK(parse_view(format_view(View{})) == View{});
    CHECK(parse_view("wincpp-desktop-view 1\nsize small\r\nsort type\r\n") == View{IconSize::little, Sort::type, true});
    CHECK(parse_view("wincpp-desktop-view 1\nsize huge\nsort\nicons maybe\n") == View{}); // unknown lines change nothing
    CHECK(!parse_view("wincpp-desktop-view 2\nsize small\n"));
    CHECK(!parse_view(""));
}

TEST_CASE("bigger icons take bigger cells", "[desktop]") {
    CHECK(measures(IconSize::medium).icon == 48);
    CHECK(measures(IconSize::little).icon < measures(IconSize::medium).icon);
    CHECK(measures(IconSize::big).icon > measures(IconSize::medium).icon);
    for (const IconSize size : {IconSize::little, IconSize::medium, IconSize::big}) {
        CHECK(measures(size).cell_w > measures(size).icon);
        CHECK(measures(size).cell_h > measures(size).icon + 30); // room for two lines of name
    }
}

TEST_CASE("icons sort by size, type and date, and keep name order among equals", "[desktop]") {
    const std::vector<Icon> named = {{L"C:\\d\\a.txt", L"a.txt", 30, 5, false}, {L"C:\\d\\b.exe", L"b.exe", 10, 9, false}, {L"C:\\d\\c.v2", L"c.v2", 0, 7, true},
        {L"C:\\d\\d.txt", L"d.txt", 10, 9, false}, {L"C:\\d\\e", L"e", 0, 1, true}};
    const auto labels = [&](Sort by) {
        std::vector<Icon> icons = named;
        sort(icons, by);
        std::wstring out;
        for (const Icon& icon : icons) {
            out += icon.label + L" ";
        }
        return out;
    };
    CHECK(labels(Sort::name) == L"a.txt b.exe c.v2 d.txt e ");
    CHECK(labels(Sort::size) == L"c.v2 e b.exe d.txt a.txt ");
    CHECK(labels(Sort::type) == L"c.v2 e b.exe a.txt d.txt "); // folders first, whatever their name ends in
    CHECK(labels(Sort::date) == L"b.exe d.txt c.v2 a.txt e ");
}

TEST_CASE("the program a Shell value of Winlogon starts", "[desktop][shell]") {
    CHECK(shell_program(L"explorer.exe") == L"explorer.exe");
    CHECK(shell_program(L"  \"C:\\Program Files\\WinCpp\\shell\\wincpp-shell.exe\" --x ") == L"C:\\Program Files\\WinCpp\\shell\\wincpp-shell.exe");
    CHECK(shell_program(L"C:\\PROGRA~1\\WinCpp\\shell\\wincpp-shell.exe") == L"C:\\PROGRA~1\\WinCpp\\shell\\wincpp-shell.exe");
    CHECK(shell_program(L"C:\\Program Files\\WinCpp\\shell\\wincpp-shell.EXE -k") == L"C:\\Program Files\\WinCpp\\shell\\wincpp-shell.EXE"); // not quoted, with spaces
    CHECK(shell_program(L"explorer.exe, C:\\more.exe") == L"explorer.exe");
    CHECK(shell_program(L"cmd /k") == L"cmd");
    CHECK(shell_program(L"").empty());
}

TEST_CASE("the programs of a sign-in are started once, by the start Windows made", "[desktop][shell]") {
    CHECK(signin_start(false, std::wstring_view(L"userinit.exe")));
    CHECK(signin_start(false, std::wstring_view(L"UserInit.EXE")));
    CHECK(signin_start(false, std::nullopt)); // userinit is gone a moment after it started the shell
    CHECK(signin_start(false, std::wstring_view(L"winlogon.exe"))); // started again before it got that far
    CHECK(!signin_start(true, std::wstring_view(L"winlogon.exe"))); // started again after a crash
    CHECK(!signin_start(true, std::nullopt));
    CHECK(!signin_start(false, std::wstring_view(L"WinCpp.exe"))); // the installer, in the middle of a session
    CHECK(!signin_start(false, std::wstring_view(L"explorer.exe")));
}

TEST_CASE("startup programs: what Task Manager switched off stays off, and nothing starts twice", "[desktop][shell]") {
    const std::uint8_t on[] = {2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, off[] = {3, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8}, on6[] = {6, 0, 0, 0}, off7[] = {7};
    CHECK(!startup_off(on));
    CHECK(startup_off(off));
    CHECK(!startup_off(on6));
    CHECK(startup_off(off7));
    CHECK(!startup_off({})); // never switched: on

    std::vector<std::wstring> seen;
    const std::vector<std::wstring> switched{L"onedrive", L"Old.lnk"};
    const auto first = startup_wanted({{L"OneDrive", L"\"C:\\one.exe\" /background"}, {L"Chat", L"C:\\chat.exe"}, {L"Empty", L""}, {L"Chat2", L"c:\\CHAT.exe"}}, switched, seen);
    REQUIRE(first.size() == 1);
    CHECK(first[0] == StartEntry{L"Chat", L"C:\\chat.exe"});
    // the 32-bit list names the same program again
    const auto second = startup_wanted({{L"Chat", L"C:\\chat.exe"}, {L"Mail", L"C:\\mail.exe"}}, {}, seen);
    REQUIRE(second.size() == 1);
    CHECK(second[0].name == L"Mail");
    const auto folder = startup_wanted({{L"old.LNK", L"C:\\s\\old.LNK"}, {L"New.lnk", L"C:\\s\\New.lnk"}}, switched, seen);
    REQUIRE(folder.size() == 1);
    CHECK(folder[0].name == L"New.lnk");
    CHECK(seen.size() == 3);
}

TEST_CASE("a taskbar or desktop that went away is started again a few times, then Explorer", "[desktop][shell]") {
    CHECK(may_restart(0));
    CHECK(may_restart(kShellRestarts - 1));
    CHECK(!may_restart(kShellRestarts));
}
