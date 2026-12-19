#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include <wincpp/index.h>

#include "launchcore.h"

using namespace wincpp;
using namespace wincpp::launcher;

namespace {

std::vector<std::string> words(std::string_view typed) {
    return index::split_words(typed);
}

} // namespace

TEST_CASE("launcher: a path is shown as a name and a folder", "[launcher]") {
    CHECK(labels(LR"(C:\Users\me\notes.txt)") == std::pair<std::wstring, std::wstring>{L"notes.txt", LR"(C:\Users\me)"});
    CHECK(labels(LR"(C:\Start Menu\Programs\Notepad.LNK)") == std::pair<std::wstring, std::wstring>{L"Notepad", LR"(C:\Start Menu\Programs)"});
    CHECK(labels(L"plain") == std::pair<std::wstring, std::wstring>{L"plain", L""});
    CHECK(labels(L".lnk") == std::pair<std::wstring, std::wstring>{L".lnk", L""}); // a file named only ".lnk" keeps its name
    CHECK(labels(L"") == std::pair<std::wstring, std::wstring>{L"", L""});
}

TEST_CASE("launcher: Start Menu shortcuts become programs, once per name", "[launcher]") {
    const std::vector<std::wstring> paths = {LR"(C:\user\Programs\Notepad.lnk)", LR"(C:\all\Programs\notepad.lnk)", LR"(C:\all\Programs\Tool\Uninstall Tool.lnk)",
        LR"(C:\all\Programs\desktop.ini)", LR"(C:\all\Programs\Tool\Tool.lnk)"};
    const auto programs = programs_from(paths);
    REQUIRE(programs.size() == 2);
    CHECK(programs[0] == Program{L"Notepad", LR"(C:\user\Programs\Notepad.lnk)"}); // the first of two with one name
    CHECK(programs[1].name == L"Tool");
}

TEST_CASE("launcher: programs are matched by every word, the closest name first", "[launcher]") {
    const std::vector<Program> programs = {{L"Visual Studio Code", L"a"}, {L"Code", L"b"}, {L"Codecs Pack", L"c"}, {L"Notepad", L"d"}, {L"Barcode Studio", L"e"}};
    const auto found = match_programs(programs, words("code"), 10);
    REQUIRE(found.size() == 4);
    CHECK(found[0].name == L"Code");        // exact
    CHECK(found[1].name == L"Codecs Pack"); // starts with it
    CHECK(found[2].name == L"Barcode Studio");
    CHECK(found[3].name == L"Visual Studio Code");
    CHECK(match_programs(programs, words("studio CODE"), 10).size() == 2);
    CHECK(match_programs(programs, words("code"), 2).size() == 2);
    CHECK(match_programs(programs, words("zzz"), 10).empty());
    CHECK(match_programs(programs, {}, 10).empty());
}

TEST_CASE("launcher: arithmetic gets a row, plain numbers and words do not", "[launcher]") {
    const auto sum = calc_item(L"2+2*3");
    REQUIRE(sum);
    CHECK(sum->kind == Kind::calc);
    CHECK(sum->title == L"= 8");
    CHECK(sum->target == L"8");
    CHECK(calc_item(L"sqrt(16)"));
    CHECK(!calc_item(L"2026"));
    CHECK(!calc_item(L"notepad"));
    CHECK(!calc_item(L"report-2026 final")); // has a digit and a minus, but is no sum
    CHECK(!calc_item(L"1/0"));
    CHECK(!calc_item(L""));
    CHECK(!calc_item(std::wstring(500, L'1') + L"+1"));
}

TEST_CASE("launcher: the card's rows are the sum, programs, then files, without doubles", "[launcher]") {
    const std::vector<Program> programs = {{L"Notepad", LR"(C:\sm\Notepad.lnk)"}};
    const std::vector<std::wstring> files = {LR"(c:\SM\notepad.lnk)", LR"(C:\Windows\notepad.exe)", LR"(D:\notes\notepad.txt)"};
    const auto rows = merge(calc_item(L"1+1"), programs, files);
    REQUIRE(rows.size() == 4);
    CHECK(rows[0].kind == Kind::calc);
    CHECK(rows[1] == Item{Kind::program, L"Notepad", LR"(C:\sm)", LR"(C:\sm\Notepad.lnk)"});
    CHECK(rows[2] == Item{Kind::file, L"notepad.exe", LR"(C:\Windows)", LR"(C:\Windows\notepad.exe)"}); // the shortcut itself is not repeated
    CHECK(rows[3].title == L"notepad.txt");

    std::vector<std::wstring> many;
    for (int i = 0; i < 20; ++i) {
        many.push_back(L"C:\\f" + std::to_wstring(i));
    }
    CHECK(merge(std::nullopt, programs, many).size() == kMaxRows);
    CHECK(merge(std::nullopt, {}, {}).empty());
}

TEST_CASE("launcher: the card grows with its rows and the arrow keys wrap", "[launcher]") {
    CHECK(card_height(0) == kInputHeight + kFootHeight);
    CHECK(card_height(1) == kInputHeight + kRowHeight + kPad + kFootHeight);
    CHECK(card_height(50) == card_height(kMaxRows));

    CHECK(!row_at(10, 3));
    CHECK(row_at(kInputHeight, 3) == 0);
    CHECK(row_at(kInputHeight + kRowHeight * 2 + 1, 3) == 2);
    CHECK(!row_at(kInputHeight + kRowHeight * 3, 3));
    CHECK(!row_at(kInputHeight, 0));
    CHECK(!row_at(-5, 3));

    CHECK(move_selection(0, 1, 3) == 1);
    CHECK(move_selection(2, 1, 3) == 0);
    CHECK(move_selection(0, -1, 3) == 2);
    CHECK(move_selection(9, 1, 3) == 0); // a selection past the end counts as the last row
    CHECK(move_selection(0, 1, 0) == 0);
}
