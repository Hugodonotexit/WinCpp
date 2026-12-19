#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>
#include <vector>

#include <wincpp/utf16.h>

#include "filecore.h"

using namespace wincpp;
namespace fm = wincpp::files;

namespace {

std::vector<std::wstring> names(const std::vector<fm::Entry>& entries) {
    std::vector<std::wstring> out;
    for (const fm::Entry& entry : entries) {
        out.push_back(entry.name);
    }
    return out;
}

fm::Entry file(std::wstring name, std::uint64_t size = 0, std::uint64_t written = 0, bool hidden = false) {
    return {std::move(name), false, hidden, size, written, {}};
}

fm::Entry folder(std::wstring name, std::uint64_t written = 0) {
    return {std::move(name), true, false, 0, written, {}};
}

} // namespace

TEST_CASE("names compare without case and with numbers by value", "[files]") {
    CHECK(fm::compare_names(L"a", L"B") < 0);
    CHECK(fm::compare_names(L"File2.txt", L"file10.txt") < 0);
    CHECK(fm::compare_names(L"file10", L"file9") > 0);
    CHECK(fm::compare_names(L"a007", L"a7") == 0);
    CHECK(fm::compare_names(L"a", L"a1") < 0);
    CHECK(fm::compare_names(L"", L"") == 0);
    CHECK(fm::compare_names(L"x99999999999999999999999", L"x100000000000000000000000") < 0); // longer than any integer
    CHECK(fm::compare_names(L"same", L"SAME") == 0);
}

TEST_CASE("a folder's rows sort with folders on top", "[files]") {
    std::vector<fm::Entry> entries = {file(L"b.txt", 5, 30), file(L"a10.md", 50, 10), folder(L"zeta", 5), file(L"a2.md", 7, 20), folder(L"Alpha", 99)};
    fm::sort_entries(entries, fm::SortBy::name, false);
    CHECK(names(entries) == std::vector<std::wstring>{L"Alpha", L"zeta", L"a2.md", L"a10.md", L"b.txt"});
    fm::sort_entries(entries, fm::SortBy::name, true);
    CHECK(names(entries) == std::vector<std::wstring>{L"zeta", L"Alpha", L"b.txt", L"a10.md", L"a2.md"});
    fm::sort_entries(entries, fm::SortBy::size, true);
    CHECK(names(entries) == std::vector<std::wstring>{L"Alpha", L"zeta", L"a10.md", L"a2.md", L"b.txt"});
    fm::sort_entries(entries, fm::SortBy::date, false);
    CHECK(names(entries) == std::vector<std::wstring>{L"zeta", L"Alpha", L"a10.md", L"a2.md", L"b.txt"});
    fm::sort_entries(entries, fm::SortBy::type, false);
    CHECK(names(entries) == std::vector<std::wstring>{L"Alpha", L"zeta", L"a2.md", L"a10.md", L"b.txt"}); // md before txt, ties by name
}

TEST_CASE("hidden files and the filter decide which rows show", "[files]") {
    const std::vector<fm::Entry> entries = {file(L"Report.txt"), file(L"desktop.ini", 0, 0, true), folder(L"reports"), file(L"notes.md")};
    CHECK(fm::visible(entries, false, L"") == std::vector<std::size_t>{0, 2, 3});
    CHECK(fm::visible(entries, true, L"") == std::vector<std::size_t>{0, 1, 2, 3});
    CHECK(fm::visible(entries, true, L" REPORT ") == std::vector<std::size_t>{0, 2});
    CHECK(fm::visible(entries, false, L"ini").empty());
    CHECK(fm::visible({}, true, L"x").empty());
}

TEST_CASE("paths lead up to This PC and no further", "[files]") {
    CHECK(fm::parent_of(L"C:\\Users\\me") == std::wstring(L"C:\\Users"));
    CHECK(fm::parent_of(L"C:\\Users") == std::wstring(L"C:\\"));
    CHECK(fm::parent_of(L"C:\\") == std::wstring());
    CHECK(!fm::parent_of(L""));
    CHECK(fm::parent_of(L"\\\\nas\\share\\dir\\sub") == std::wstring(L"\\\\nas\\share\\dir"));
    CHECK(fm::parent_of(L"\\\\nas\\share\\dir") == std::wstring(L"\\\\nas\\share"));
    CHECK(fm::parent_of(L"\\\\nas\\share") == std::wstring());
    CHECK(fm::parent_of(L"nonsense") == std::wstring());

    CHECK(fm::join(L"C:\\", L"a.txt") == L"C:\\a.txt");
    CHECK(fm::join(L"C:\\Users", L"me") == L"C:\\Users\\me");
    CHECK(fm::join(L"", L"C:\\") == L"C:\\");
    CHECK(fm::leaf_of(L"C:\\Users\\me") == L"me");
    CHECK(fm::leaf_of(L"C:\\") == L"C:\\");
    CHECK(fm::leaf_of(L"\\\\nas\\share") == L"\\\\nas\\share");
    CHECK(fm::extension_of(L"a.TXT") == L"txt");
    CHECK(fm::extension_of(L"archive.tar.gz") == L"gz");
    CHECK(fm::extension_of(L".gitignore").empty());
    CHECK(fm::extension_of(L"noext").empty());
    CHECK(fm::extension_of(L"dot.").empty());
}

TEST_CASE("what is typed into the address box becomes a path or is refused", "[files]") {
    CHECK(fm::typed_path(L"  \"c:\\Users\\me\\\"  ") == std::wstring(L"C:\\Users\\me"));
    CHECK(fm::typed_path(L"d:") == std::wstring(L"D:\\"));
    CHECK(fm::typed_path(L"C:/Windows/System32/") == std::wstring(L"C:\\Windows\\System32"));
    CHECK(fm::typed_path(L"C:\\") == std::wstring(L"C:\\"));
    CHECK(fm::typed_path(L"\\\\nas\\share\\") == std::wstring(L"\\\\nas\\share"));
    CHECK(fm::typed_path(L"\\\\nas\\share\\dir") == std::wstring(L"\\\\nas\\share\\dir"));
    for (const wchar_t* bad : {L"", L"Users\\me", L"\\Windows", L"\\\\nas", L"\\\\\\share", L"C:\\a\\\\b", L"C:\\a*", L"C:\\a?b", L"C:\\a|b", L"https://example.com", L"1:\\x"}) {
        INFO(to_utf8(bad));
        CHECK(!fm::typed_path(bad));
    }
}

TEST_CASE("names Windows would refuse or quietly change are refused first", "[files]") {
    CHECK(!fm::name_problem(L"Report 2026.txt"));
    CHECK(!fm::name_problem(L".gitignore"));
    CHECK(!fm::name_problem(L"console.log"));
    CHECK(!fm::name_problem(L"com10"));
    CHECK(fm::name_problem(L"") == Text::fm_name_empty);
    CHECK(fm::name_problem(L" . ") == Text::fm_name_empty);
    CHECK(fm::name_problem(std::wstring(256, L'a')) == Text::fm_name_long);
    CHECK(fm::name_problem(L"a/b") == Text::fm_name_chars);
    CHECK(fm::name_problem(L"a:b") == Text::fm_name_chars);
    CHECK(fm::name_problem(L"a\tb") == Text::fm_name_chars);
    CHECK(fm::name_problem(L"trailing.") == Text::fm_name_end);
    CHECK(fm::name_problem(L"trailing ") == Text::fm_name_end);
    CHECK(fm::name_problem(L"CON") == Text::fm_name_reserved);
    CHECK(fm::name_problem(L"nul.txt") == Text::fm_name_reserved);
    CHECK(fm::name_problem(L"Com1.log") == Text::fm_name_reserved);
    CHECK(fm::name_problem(L"LPT9") == Text::fm_name_reserved);
}

TEST_CASE("a new item gets the first name that is free", "[files]") {
    const std::set<std::wstring> there = {L"New folder", L"New folder (2)", L"a.txt"};
    const auto exists = [&there](const std::wstring& name) { return there.contains(name); };
    CHECK(fm::free_name(L"Fresh", exists) == L"Fresh");
    CHECK(fm::free_name(L"New folder", exists) == L"New folder (3)");
    CHECK(fm::free_name(L"a.txt", exists) == L"a (2).txt");
}

TEST_CASE("a window remembers where it has been", "[files]") {
    fm::History history(L"C:\\");
    CHECK(!history.can_back());
    CHECK(!history.back());
    history.go(L"C:\\Users");
    history.go(L"C:\\Users"); // where it already is: no new step
    history.go(L"C:\\Users\\me");
    CHECK(history.current() == L"C:\\Users\\me");
    CHECK(history.back());
    CHECK(history.back());
    CHECK(history.current() == L"C:\\");
    CHECK(!history.can_back());
    CHECK(history.forward());
    CHECK(history.current() == L"C:\\Users");
    history.go(L"D:\\"); // somewhere new: the way forward is forgotten
    CHECK(!history.can_forward());
    CHECK(history.back());
    CHECK(history.current() == L"C:\\Users");
    for (int i = 0; i < 300; ++i) {
        history.go(L"C:\\" + std::to_wstring(i));
    }
    int steps = 0;
    while (history.back()) {
        ++steps;
    }
    CHECK(steps == 100); // the oldest steps fall away
}

TEST_CASE("a size is text for files only", "[files]") {
    CHECK(fm::size_text(folder(L"x")).empty());
    CHECK(!fm::size_text(file(L"x", 1536)).empty());
}
