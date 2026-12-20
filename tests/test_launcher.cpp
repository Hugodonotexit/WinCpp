#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include <wincpp/index.h>

#include "launchcore.h"
#include "runcore.h"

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

TEST_CASE("a history keeps the newest first, once, and survives the trip to disk", "[launcher][history]") {
    namespace recent = wincpp::launcher::recent;
    std::vector<std::wstring> list;
    recent::remember(list, L"C:\\a.txt", 3);
    recent::remember(list, L"C:\\b.txt", 3);
    recent::remember(list, L"  c:\\A.TXT ", 3); // the same file again, any case: moved up, as typed last
    CHECK(list == std::vector<std::wstring>{L"c:\\A.TXT", L"C:\\b.txt"});
    recent::remember(list, L"C:\\c.txt", 3);
    recent::remember(list, L"C:\\d.txt", 3);
    CHECK(list == std::vector<std::wstring>{L"C:\\d.txt", L"C:\\c.txt", L"c:\\A.TXT"});
    recent::remember(list, L"", 3);
    recent::remember(list, L"two\nlines", 3);
    CHECK(list.size() == 3);
    CHECK(recent::forget(list, L"c:\\C.TXT"));
    CHECK(!recent::forget(list, L"not there"));
    CHECK(list == std::vector<std::wstring>{L"C:\\d.txt", L"c:\\A.TXT"});

    const std::string bytes = recent::format(list);
    CHECK(bytes == "wincpp-history 1\nC:\\d.txt\nc:\\A.TXT\n");
    CHECK(recent::parse(bytes) == list);
    CHECK(recent::parse("wincpp-history 1\r\nline one\r\n\r\nbad\x01line\r\n") == std::vector<std::wstring>{L"line one"});
    CHECK(recent::parse("wincpp-history 1") == std::vector<std::wstring>{});
    CHECK(!recent::parse("wincpp-history 2\nC:\\a.txt\n")); // a newer version: not read, and so never written over
    CHECK(!recent::parse(""));
    CHECK(!recent::parse("C:\\a.txt\n"));
}

TEST_CASE("a line to run is split the way the Run box does", "[launcher][run]") {
    namespace run = wincpp::launcher::run;
    using run::Command;
    CHECK(run::is_run(L"  > cmd"));
    CHECK(!run::is_run(L"cmd >"));
    CHECK(!run::is_run(L""));
    CHECK(run::line_of(L" >  ping  -n 2 host ") == L"ping  -n 2 host");
    CHECK(run::line_of(L">").empty());

    const auto none = [](const std::wstring&) { return false; };
    const auto there = [](const std::wstring& path) { return path == L"C:\\Program Files\\My App\\app.exe"; };
    CHECK(run::split(L"notepad", none) == Command{L"notepad", L""});
    CHECK(run::split(L"ping -n 2  host", none) == Command{L"ping", L"-n 2  host"});
    CHECK(run::split(L"\"C:\\My Tools\\t.exe\" /fast  x", none) == Command{L"C:\\My Tools\\t.exe", L"/fast  x"});
    CHECK(run::split(L"\"unclosed quote", none) == Command{L"unclosed quote", L""});
    CHECK(run::split(L"C:\\Program Files\\My App\\app.exe", there) == Command{L"C:\\Program Files\\My App\\app.exe", L""}); // exists: taken whole
    CHECK(run::split(L"C:\\Program Files\\My App\\app.exe", none) == Command{L"C:\\Program", L"Files\\My App\\app.exe"});
    CHECK(run::split(L"https://example.com/a b", none) == Command{L"https://example.com/a b", L""});
    CHECK(run::split(L"ms-settings:display", none) == Command{L"ms-settings:display", L""});
    CHECK(run::split(L"MMSYS.cpl", none) == Command{L"control.exe", L"MMSYS.cpl"});
    CHECK(run::split(L"desk.cpl ,2", none) == Command{L"control.exe", L"desk.cpl ,2"});
    CHECK(run::split(L"C:\\x\\my.cpl", none) == Command{L"C:\\x\\my.cpl", L""}); // a path: left alone
    CHECK(run::split(L"", none) == Command{});

    CHECK(run::can_admin(L"regedit"));
    CHECK(run::can_admin(L"C:\\tools\\prog.EXE"));
    CHECK(run::can_admin(L"services.msc"));
    CHECK(run::can_admin(L"C:\\some.dir\\prog"));
    CHECK(!run::can_admin(L"https://example.com/x.exe"));
    CHECK(!run::can_admin(L"C:\\docs\\a.txt"));
    CHECK(!run::can_admin(L""));
}

TEST_CASE("Run suggests the typed line, then history and known commands", "[launcher][run]") {
    namespace run = wincpp::launcher::run;
    using run::Source, run::Suggestion;
    const std::vector<std::wstring> history = {L"ping host", L"regedit", L"notepad C:\\a.txt"};
    const auto lines = [](const std::vector<Suggestion>& list) {
        std::vector<std::wstring> out;
        for (const Suggestion& one : list) {
            out.push_back(one.line);
        }
        return out;
    };
    // nothing typed: the history, then the common commands, none twice
    const auto empty = run::suggest(L"", history, 6);
    CHECK(lines(empty) == std::vector<std::wstring>{L"ping host", L"regedit", L"notepad C:\\a.txt", L"cmd", L"powershell", L"control"});
    CHECK(empty[0].source == Source::history);
    CHECK(empty[3].source == Source::known);

    const auto re = run::suggest(L"re", history, 7);
    REQUIRE(re.size() >= 2);
    CHECK(re[0] == Suggestion{L"re", Source::typed, 0}); // Enter runs what is in the box
    CHECK(re[1] == Suggestion{L"regedit", Source::history, 0});
    CHECK(std::find(re.begin(), re.end(), Suggestion{L"regedit", Source::known, 3}) == re.end()); // not twice

    const auto exact = run::suggest(L"CMD", {}, 7);
    REQUIRE(!exact.empty());
    CHECK(exact[0].line == L"CMD");
    CHECK(exact[0].source == Source::known); // described, though typed
    CHECK(lines(exact).size() == 1);

    // by description ("Registry Editor"), and inside a history line
    const auto described = run::suggest(L"registry", history, 7);
    CHECK(lines(described) == std::vector<std::wstring>{L"registry", L"regedit"});
    CHECK(lines(run::suggest(L"host", history, 7)) == std::vector<std::wstring>{L"host", L"ping host"});
    CHECK(run::suggest(L"re", history, 1).size() == 1);
    CHECK(run::suggest(L"x", history, 0).empty());
    for (const run::Known& one : run::known()) {
        CHECK(!wincpp::t(one.description).empty());
    }
}

TEST_CASE("Run mode knows a path that is being typed", "[launcher]") {
    using run::PathParts, run::path_parts;
    CHECK(path_parts(L"C:\\Us") == PathParts{L"C:\\", L"Us"});
    CHECK(path_parts(L" c:\\Users\\") == PathParts{L"c:\\Users\\", L""});
    CHECK(path_parts(L"\"C:\\Program Files\\Wi") == PathParts{L"C:\\Program Files\\", L"Wi"});
    CHECK(path_parts(L"\\\\server\\share\\do") == PathParts{L"\\\\server\\share\\", L"do"});
    for (const wchar_t* no : {L"", L"C:", L"C:Us", L"cmd", L"ping C:\\x", L"\\\\server", L"\\\\server\\", L"\\\\server\\share", L"\\\\\\x\\y\\", L"C:\\a*", L"C:\\a\"b", L"https://x/y", L"1:\\x"}) {
        CHECK(!path_parts(no));
    }
    CHECK(run::program_name(L"Notepad.EXE") == L"notepad");
    CHECK(run::program_name(L"my tool.exe").empty()); // could not be typed as one word
    CHECK(run::program_name(L"a.dll").empty());
    CHECK(run::program_name(L".exe").empty());
    CHECK(run::program_name(L"C:\\x\\a.exe").empty());
}

TEST_CASE("Run mode suggests programs and the entries of a typed folder", "[launcher]") {
    const std::vector<std::wstring> history = {L"notepad C:\\Users\\x.txt", L"C:\\Users\\me\\"};
    const std::vector<std::wstring> programs = {L"node", L"notepad", L"nslookup", L"regedit", L"robocopy"};
    const std::vector<std::wstring> entries = {L"C:\\Users\\", L"C:\\Usage\\", L"C:\\Windows\\", L"C:\\users.txt"};
    const auto lines = [](const std::vector<run::Suggestion>& all) {
        std::vector<std::wstring> out;
        for (const auto& one : all) {
            out.push_back(one.line);
        }
        return out;
    };
    // the line, history that starts with it, then programs by their start: never by what they hold
    const auto no = run::suggest(L"NO", history, 7, {programs, entries});
    CHECK(lines(no) == std::vector<std::wstring>{L"NO", L"notepad C:\\Users\\x.txt", L"node", L"notepad"});
    CHECK(no[2].source == run::Source::program);
    CHECK(lines(run::suggest(L"pad", {}, 7, {programs, {}})) == std::vector<std::wstring>{L"pad"});
    // a known command is not listed a second time as a program, and the typed word is not its own suggestion
    CHECK(lines(run::suggest(L"regedit", {}, 7, {programs, {}})) == std::vector<std::wstring>{L"regedit"});
    CHECK(lines(run::suggest(L"reg", {}, 7, {programs, {}})) == std::vector<std::wstring>{L"reg", L"regedit"});
    // arguments are being typed: no programs any more
    CHECK(lines(run::suggest(L"no x", {}, 7, {programs, {}})) == std::vector<std::wstring>{L"no x"});
    // a path: the folder's entries right after the line, before history; any case; not the line itself again
    const auto us = run::suggest(L"c:\\us", history, 7, {programs, entries});
    CHECK(lines(us) == std::vector<std::wstring>{L"c:\\us", L"C:\\Users\\", L"C:\\Usage\\", L"C:\\users.txt", L"C:\\Users\\me\\", L"notepad C:\\Users\\x.txt"});
    CHECK(us[1].source == run::Source::entry);
    CHECK(us[4].source == run::Source::history);
    CHECK(lines(run::suggest(L"C:\\Users\\", {}, 7, {programs, entries})) == std::vector<std::wstring>{L"C:\\Users\\"});
    // entries take half of the rows at most, so the rest stays visible
    const std::vector<std::wstring> many = {L"C:\\a1", L"C:\\a2", L"C:\\a3", L"C:\\a4", L"C:\\a5"};
    CHECK(run::suggest(L"C:\\a", {}, 4, {{}, many}).size() == 3);
    // entries are not offered for a line that is no path
    CHECK(lines(run::suggest(L"zz", {}, 7, {{}, entries})) == std::vector<std::wstring>{L"zz"});
}
