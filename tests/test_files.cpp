#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>
#include <vector>

#include <wincpp/utf16.h>

#include "bin.h"
#include "filecore.h"
#include "helpers.h"
#include "newkinds.h"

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

TEST_CASE("tabs: their labels and which one is active after a close", "[files]") {
    using namespace wincpp::files;
    CHECK(tab_label(L"", L"This PC") == L"This PC");
    CHECK(tab_label(L"C:\\Users\\me\\Documents", L"This PC") == L"Documents");
    CHECK(!tab_label(L"C:\\", L"This PC").empty());
    // closing the active tab keeps the place on the strip; closing the last one moves left
    CHECK(after_close(1, 1, 3) == 1);
    CHECK(after_close(2, 2, 3) == 1);
    CHECK(after_close(0, 0, 3) == 0);
    // closing another tab keeps the active one active
    CHECK(after_close(2, 0, 3) == 1);
    CHECK(after_close(0, 2, 3) == 0);
    CHECK(after_close(0, 0, 1) == 0);
    CHECK(after_close(5, 5, 0) == 0);
}

TEST_CASE("moving tabs, the way down the tree, and whose icon is its own", "[files]") {
    using namespace wincpp::files;
    CHECK(tab_at(0, 100, 3) == 0);
    CHECK(tab_at(199, 100, 3) == 1);
    CHECK(tab_at(950, 100, 3) == 2); // right of the last tab: the last
    CHECK(tab_at(-5, 100, 3) == 0);
    CHECK(tab_at(50, 0, 3) == 0);
    CHECK(tab_at(50, 100, 0) == 0);
    // the active tab stays the same tab
    CHECK(after_move(1, 1, 3) == 3);
    CHECK(after_move(2, 0, 3) == 1);
    CHECK(after_move(2, 0, 2) == 1);
    CHECK(after_move(1, 3, 0) == 2);
    CHECK(after_move(1, 3, 1) == 2);
    CHECK(after_move(0, 2, 3) == 0);
    CHECK(after_move(3, 1, 2) == 3);

    CHECK(same_folder(L"C:\\Users", L"c:\\users\\"));
    CHECK(same_folder(L"C:\\", L"C:"));
    CHECK(same_folder(L"", L""));
    CHECK(!same_folder(L"C:\\Users", L"C:\\User"));
    CHECK(!same_folder(L"C:\\", L""));
    const auto down = chain(L"C:\\Users\\me");
    REQUIRE(down.size() == 4);
    CHECK(down[0].empty());
    CHECK(same_folder(down[1], L"C:\\"));
    CHECK(same_folder(down[2], L"C:\\Users"));
    CHECK(down[3] == L"C:\\Users\\me");
    CHECK(chain(L"") == std::vector<std::wstring>{L""});
    CHECK(chain(L"\\\\server\\share\\dir").size() == 3);

    CHECK(own_icon(L"exe"));
    CHECK(own_icon(L"lnk"));
    CHECK(!own_icon(L"txt"));
    CHECK(!own_icon(L""));
}

TEST_CASE("the side panel: pinned folders, a drive's name and how full it is", "[files]") {
    std::vector<std::wstring> pins;
    CHECK(fm::add_bookmark(pins, L"d:/work/notes/"));
    CHECK(pins == std::vector<std::wstring>{L"D:\\work\\notes"});
    CHECK(!fm::add_bookmark(pins, L"D:\\WORK\\Notes")); // the same folder under another case
    CHECK(!fm::add_bookmark(pins, L"notes"));
    CHECK(!fm::add_bookmark(pins, L""));
    CHECK(fm::add_bookmark(pins, L"\\\\server\\share\\Фото"));
    CHECK(fm::parse_bookmarks(fm::format_bookmarks(pins)) == pins);
    CHECK(fm::parse_bookmarks("wincpp-bookmarks 1\r\nC:\\a\r\n\r\nnot a folder\nc:\\A\\\n") == std::vector<std::wstring>{L"C:\\a"});
    CHECK(fm::parse_bookmarks("wincpp-bookmarks 1\n") == std::vector<std::wstring>{});
    CHECK(!fm::parse_bookmarks(""));
    CHECK(!fm::parse_bookmarks("wincpp-bookmarks 2\nC:\\a\n"));
    CHECK(!fm::remove_bookmark(pins, L"C:\\other"));
    CHECK(fm::remove_bookmark(pins, L"d:\\work\\NOTES\\"));
    CHECK(pins.size() == 1);
    std::vector<std::wstring> full;
    for (int i = 0; i < 100; ++i) {
        fm::add_bookmark(full, L"C:\\f" + std::to_wstring(i));
    }
    CHECK(full.size() == fm::kMaxBookmarks);

    CHECK(fm::drive_title(L"D:\\", L"DATA", L"Local disk") == L"DATA (D:)");
    CHECK(fm::drive_title(L"C:\\", L"", L"Local disk") == L"Local disk (C:)");
    CHECK(fm::used_share(100, 25) == 0.75);
    CHECK(fm::used_share(0, 0) == 0.0);
    CHECK(fm::used_share(100, 400) == 0.0); // a share that reports more free space than it has
    CHECK(fm::used_share(100, 0) == 1.0);
}

namespace {

/// An "$I" file as Windows 10 writes it.
std::string info_bytes(std::uint64_t size, std::uint64_t deleted, std::wstring_view path, std::uint64_t version = 2) {
    std::string out;
    const auto put = [&out](std::uint64_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out.push_back(static_cast<char>(value >> (8 * i)));
        }
    };
    put(version, 8);
    put(size, 8);
    put(deleted, 8);
    if (version == 2) {
        put(path.size() + 1, 4);
    }
    for (const wchar_t c : path) {
        put(c, 2);
    }
    put(0, 2);
    if (version == 1) {
        out.resize(24 + 520, '\0');
    }
    return out;
}

std::optional<fm::bin::Info> parsed(const std::string& bytes) {
    return fm::bin::parse_info({reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
}

void write(const std::filesystem::path& file, const std::string& bytes) {
    std::ofstream(file, std::ios::binary) << bytes;
}

} // namespace

TEST_CASE("the Recycle Bin's records are read with care", "[files]") {
    const fm::bin::Info wanted{1234, 0x01DB000000000000ULL, L"C:\\Users\\me\\Отчёт.txt"};
    CHECK(parsed(info_bytes(1234, 0x01DB000000000000ULL, wanted.original)) == wanted);
    CHECK(parsed(info_bytes(1234, 0x01DB000000000000ULL, wanted.original, 1)) == wanted);
    CHECK(!parsed(""));
    CHECK(!parsed(info_bytes(1, 2, L"C:\\a.txt", 3)));          // a layout nobody has written yet
    CHECK(!parsed(info_bytes(1, 2, L"a.txt")));                   // no full path
    CHECK(!parsed(info_bytes(1, 2, L"C:\\")));                  // a drive is not put back
    CHECK(!parsed(info_bytes(1, 2, L"C:\\a\\..\\..\\b*"))); // nothing a name cannot hold
    std::string cut = info_bytes(1, 2, L"C:\\folder\\file.txt");
    cut.resize(cut.size() - 6); // the path says it is longer than the file
    CHECK(!parsed(cut));
    const std::string good = info_bytes(7, 8, L"D:\\x\\y.bin");
    for (std::size_t length = 0; length < good.size(); ++length) { // any piece of a record: never a crash
        (void)parsed(good.substr(0, length));
    }
    CHECK(fm::bin::data_name(L"$IAB12CD.txt") == L"$RAB12CD.txt");
    CHECK(fm::bin::data_name(L"$IAB12CD") == L"$RAB12CD");
    CHECK(!fm::bin::data_name(L"$RAB12CD.txt"));
    CHECK(!fm::bin::data_name(L"desktop.ini"));
}

TEST_CASE("a thing in the Recycle Bin is put back, under a free name when its place is taken, or removed for good", "[files]") {
    const test::TempDir dir;
    const std::filesystem::path bin = dir.path / L"bin", home = dir.path / L"home" / L"deep";
    std::filesystem::create_directories(bin);
    // a file, a folder with a read-only file in it, a record without its thing, and a file that is no record
    write(bin / L"$IAAAAAA.txt", info_bytes(5, 100, (home / L"note.txt").native()));
    write(bin / L"$RAAAAAA.txt", "hello");
    write(bin / L"$IBBBBBB", info_bytes(3, 200, (home / L"stuff").native()));
    std::filesystem::create_directories(bin / L"$RBBBBBB" / L"inner");
    write(bin / L"$RBBBBBB" / L"inner" / L"locked.txt", "abc");
    SetFileAttributesW((bin / L"$RBBBBBB" / L"inner" / L"locked.txt").c_str(), FILE_ATTRIBUTE_READONLY);
    write(bin / L"$ICCCCCC.txt", info_bytes(1, 300, (home / L"gone.txt").native()));
    write(bin / L"desktop.ini", "x");

    std::vector<fm::bin::Item> items = fm::bin::list(bin);
    std::sort(items.begin(), items.end(), [](const fm::bin::Item& a, const fm::bin::Item& b) { return a.what.deleted < b.what.deleted; });
    REQUIRE(items.size() == 2);
    CHECK(!items[0].folder);
    CHECK(items[1].folder);
    CHECK(items[0].what.size == 5);

    // the folder it was in is gone: it is made again
    const auto back = fm::bin::restore(items[0]);
    REQUIRE(back);
    CHECK(back.value() == home / L"note.txt");
    CHECK(std::filesystem::exists(home / L"note.txt"));
    CHECK(!std::filesystem::exists(bin / L"$IAAAAAA.txt"));
    CHECK(!std::filesystem::exists(bin / L"$RAAAAAA.txt"));

    // deleted again while another file took its name: the newer file is not written over
    write(bin / L"$IDDDDDD.txt", info_bytes(3, 400, (home / L"note.txt").native()));
    write(bin / L"$RDDDDDD.txt", "old");
    const auto again = fm::bin::list(bin);
    const auto old = std::find_if(again.begin(), again.end(), [](const fm::bin::Item& item) { return item.what.deleted == 400; });
    REQUIRE(old != again.end());
    const auto second = fm::bin::restore(*old);
    REQUIRE(second);
    CHECK(second.value() == home / L"note (2).txt");
    CHECK(std::filesystem::file_size(home / L"note.txt") == 5);

    REQUIRE(fm::bin::destroy(items[1]));
    CHECK(!std::filesystem::exists(bin / L"$RBBBBBB"));
    CHECK(!std::filesystem::exists(bin / L"$IBBBBBB"));
    CHECK(std::filesystem::exists(bin / L"desktop.ini"));
    CHECK(fm::bin::list(bin).empty());
}

TEST_CASE("a step is taken back last thing first", "[files]") {
    using fm::Back, fm::Done;
    // a rename gets the old name back
    CHECK(fm::undo_of(std::vector<Done>{{Done::Kind::renamed, L"C:\\a\\old.txt", L"C:\\a\\new.txt"}}) == std::vector<Back>{{Back::Kind::rename, L"C:\\a\\new.txt", L"old.txt"}});
    // a new folder and a copy go to the Recycle Bin, a moved file goes home
    const std::vector<Done> paste{{Done::Kind::copied, L"D:\\src\\one", L"C:\\a\\one"}, {Done::Kind::moved, L"D:\\src\\two.txt", L"C:\\a\\two.txt"}, {Done::Kind::made, L"", L"C:\\a\\New folder"}};
    CHECK(fm::undo_of(paste) == std::vector<Back>{{Back::Kind::remove, L"C:\\a\\New folder", L""}, {Back::Kind::move, L"C:\\a\\two.txt", L"D:\\src"}, {Back::Kind::remove, L"C:\\a\\one", L""}});
    CHECK(fm::can_undo(paste));
    // a delete is not undone from here, and neither is a step that holds one
    const std::vector<Done> gone{{Done::Kind::removed, L"C:\\a\\x", L""}};
    CHECK(!fm::can_undo(gone));
    CHECK(fm::undo_of(gone).empty());
    CHECK(fm::undo_of(std::vector<Done>{{Done::Kind::made, L"", L"C:\\a\\f"}, {Done::Kind::removed, L"C:\\a\\x", L""}}).empty());
    CHECK(!fm::can_undo({}));
    // nothing is guessed for a step that names no place
    CHECK(fm::undo_of(std::vector<Done>{{Done::Kind::copied, L"C:\\a\\x", L""}, {Done::Kind::moved, L"", L"C:\\a\\y"}, {Done::Kind::renamed, L"", L"C:\\a\\z"}}).empty());
}

TEST_CASE("archives are named after what they hold", "[files]") {
    CHECK(fm::stem_of(L"report.txt") == L"report");
    CHECK(fm::stem_of(L"a.tar.gz") == L"a.tar");
    CHECK(fm::stem_of(L"folder") == L"folder");
    CHECK(fm::stem_of(L".gitignore") == L".gitignore");
    CHECK(fm::zip_stem(std::vector<std::wstring>{L"report.txt"}, L"C:\\Users\\me\\Docs") == L"report");
    CHECK(fm::zip_stem(std::vector<std::wstring>{L"a", L"b"}, L"C:\\Users\\me\\Docs\\") == L"Docs");
    CHECK(fm::zip_stem(std::vector<std::wstring>{L"a", L"b"}, L"C:\\") == L"Archive");
}

TEST_CASE("the tar command line keeps every name one argument", "[files]") {
    CHECK(fm::quoted(L"plain") == L"\"plain\"");
    CHECK(fm::quoted(L"two words") == L"\"two words\"");
    CHECK(fm::quoted(L"C:\\") == L"\"C:\\\\\"");          // the backslash must not swallow the closing quote
    CHECK(fm::quoted(L"C:\\a\\b") == L"\"C:\\a\\b\"");    // those in the middle stay single
    CHECK(fm::quoted(L"a\"b") == L"\"a\\\"b\"");
    CHECK(fm::quoted(L"a\\\"b") == L"\"a\\\\\\\"b\"");
    CHECK(fm::quoted(L"") == L"\"\"");
}

TEST_CASE("the view, the order and the columns keep their names in the settings file", "[files]") {
    for (const fm::View view : fm::kViews) {
        CHECK(fm::view_from(fm::view_name(view)) == view);
    }
    CHECK(fm::view_from("tiles") == fm::View::details);
    for (const fm::SortBy by : {fm::SortBy::name, fm::SortBy::date, fm::SortBy::type, fm::SortBy::size}) {
        CHECK(fm::sort_from(fm::sort_name(by)) == by);
    }
    CHECK(fm::columns_from("size,date") == std::vector<fm::SortBy>{fm::SortBy::name, fm::SortBy::date, fm::SortBy::size}); // in their own order
    CHECK(fm::columns_from("") == std::vector<fm::SortBy>{fm::SortBy::name});
    CHECK(fm::columns_from("dates,xsize") == std::vector<fm::SortBy>{fm::SortBy::name});
    CHECK(fm::column_names(fm::columns_from("date,type,size")) == "date,type,size");
}

TEST_CASE("a box drawn over the list takes the rows it touches", "[files]") {
    using Rows = std::vector<std::size_t>;
    const auto table = [](std::size_t row) { const int y = static_cast<int>(row) * 20; return fm::Area{0, y, 300, y + 20}; };
    CHECK(fm::rows_in({10, 25, 50, 61}, 10, false, table) == Rows{1, 2, 3});
    CHECK(fm::rows_in({10, 20, 50, 40}, 10, false, table) == Rows{1}); // an edge that only meets the next row does not take it
    CHECK(fm::rows_in({310, 0, 350, 100}, 10, false, table).empty());
    CHECK(fm::rows_in({10, 190, 50, 900}, 10, false, table) == Rows{9});
    CHECK(fm::rows_in({10, 500, 50, 900}, 10, false, table).empty());
    CHECK(fm::rows_in({0, 0, 50, 50}, 0, false, table).empty());
    const auto icons = [](std::size_t row) { const int x = static_cast<int>(row % 4) * 100 + 5, y = static_cast<int>(row / 4) * 100 + 5; return fm::Area{x, y, x + 90, y + 90}; };
    CHECK(fm::rows_in({150, 50, 250, 150}, 11, false, icons) == Rows{1, 2, 5, 6});
    CHECK(fm::rows_in({96, 0, 104, 300}, 11, false, icons).empty()); // between two columns
    const auto columns = [](std::size_t row) { const int x = static_cast<int>(row / 3) * 200, y = static_cast<int>(row % 3) * 30; return fm::Area{x, y, x + 190, y + 30}; };
    CHECK(fm::rows_in({100, 40, 300, 70}, 8, true, columns) == Rows{1, 2, 4, 5});

    std::size_t asked = 0;
    CHECK(fm::rows_in({0, 1'000'000, 10, 1'000'050}, 100'000, false, [&](std::size_t row) { ++asked; return table(row); }).size() == 3);
    CHECK(asked < 50);

    const Rows before{1, 4}, inside{2, 4};
    CHECK(fm::boxed(before, inside, false) == Rows{1, 2, 4});
    CHECK(fm::boxed(before, inside, true) == Rows{1, 2});
    CHECK(fm::boxed({}, inside, true) == inside);
}

TEST_CASE("the wheel and the arrow keys stop at the ends", "[files]") {
    CHECK(fm::stepped(fm::View::details, true) == fm::View::list);
    CHECK(fm::stepped(fm::View::details, false) == fm::View::details);
    CHECK(fm::stepped(fm::View::huge, true) == fm::View::huge);
    CHECK(fm::icon_step(2, 5, 10) == 7);
    CHECK(fm::icon_step(2, -5, 10) == 2);
    CHECK(fm::icon_step(8, 5, 10) == 8);
    CHECK(fm::icon_step(9, 1, 10) == 9);
}

TEST_CASE("typing jumps to the next name that begins so", "[files]") {
    const std::vector<std::wstring_view> names = {L"alpha", L"Beta", L"bravo", L"zeta"};
    CHECK(fm::starts_with(names, L"b", 0) == std::optional<std::size_t>(1));
    CHECK(fm::starts_with(names, L"B", 2) == std::optional<std::size_t>(2));
    CHECK(fm::starts_with(names, L"b", 3) == std::optional<std::size_t>(1)); // round from the top
    CHECK_FALSE(fm::starts_with(names, L"q", 0));
    CHECK_FALSE(fm::starts_with(names, L"", 0));
    CHECK_FALSE(fm::starts_with({}, L"b", 0));
}

TEST_CASE("the New menu offers what a new file can begin as, and nothing that starts a program", "[files]") {
    using What = fm::NewKind::What;
    CHECK(fm::kind_of(L".abc", {.null_file = true})->what == What::empty);
    const auto copied = fm::kind_of(L".docx", {.file = L"C:\\t\\word.docx"});
    REQUIRE(copied);
    CHECK(copied->what == What::copy);
    CHECK(copied->pattern == L"C:\\t\\word.docx");
    const auto filled = fm::kind_of(L".zip", {.null_file = true, .data = {80, 75, 5, 6}});
    REQUIRE(filled);
    CHECK(filled->what == What::data);
    CHECK(filled->data.size() == 4);
    CHECK_FALSE(fm::kind_of(L".mdb", {.runs_program = true}));
    CHECK_FALSE(fm::kind_of(L".lnk", {.null_file = true, .runs_program = true}));
    CHECK_FALSE(fm::kind_of(L".cst", {})); // an empty key
    CHECK_FALSE(fm::kind_of(L".", {.null_file = true}));
}

TEST_CASE("a new file gets its extension when none was typed", "[files]") {
    CHECK(fm::with_extension(L"report", L".docx") == L"report.docx");
    CHECK(fm::with_extension(L"notes.md", L".txt") == L"notes.md");
    CHECK(fm::with_extension(L".gitignore", L".txt") == L".gitignore");
    CHECK(fm::for_a_name(L"New CD/DVD: \"list\"") == L"New CDDVD list");
}

TEST_CASE("the kinds this PC registers can all be made", "[files][system]") {
    for (const fm::NewKind& kind : fm::registered_kinds()) {
        INFO(to_utf8(kind.extension));
        CHECK_FALSE(kind.label.empty());
        CHECK(kind.extension != L".lnk");
        CHECK((kind.what != fm::NewKind::What::copy || std::filesystem::is_regular_file(kind.pattern)));
    }
}

TEST_CASE("a drop that would change nothing is seen", "[files]") {
    using Paths = std::vector<std::wstring>;
    CHECK(fm::drop_stays(Paths{L"C:\\a\\x.txt", L"c:\\A\\y"}, L"C:\\a"));
    CHECK(fm::drop_stays(Paths{L"C:\\a\\x.txt"}, L"C:\\a\\"));
    CHECK(fm::drop_stays(Paths{L"C:\\x.txt"}, L"C:\\"));
    CHECK(fm::drop_stays(Paths{L"C:\\a\\in"}, L"C:\\a\\IN")); // a folder onto itself
    CHECK(!fm::drop_stays(Paths{L"C:\\a\\x.txt", L"C:\\b\\y"}, L"C:\\a"));
    CHECK(!fm::drop_stays(Paths{L"C:\\a\\x.txt"}, L"C:\\a\\in"));
    CHECK(!fm::drop_stays(Paths{L"C:\\a\\x.txt"}, L"C:\\"));
    CHECK(!fm::drop_stays(Paths{L"D:\\"}, L"C:\\"));
    CHECK(!fm::drop_stays(Paths{L"C:\\a\\x.txt"}, L"::{645FF040-5081-101B-9F08-00AA002F954E}"));
    CHECK(!fm::drop_stays(Paths{}, L"C:\\a"));
}

TEST_CASE("a paste asks about names that are taken by something else") {
    using Paths = std::vector<std::wstring>;
    const auto taken = [](const std::wstring&, const std::wstring& name) { return iequals(name, L"a.txt") || iequals(name, L"b.txt"); };
    const auto sorted = [&taken](const Paths& paths, bool cut) { return fm::sort_paste(paths, L"C:\\to", cut, taken); };
    CHECK(sorted(Paths{L"C:\\x\\a.txt", L"C:\\x\\new.txt"}, false) == fm::PasteSort{{L"C:\\x\\new.txt"}, {L"C:\\x\\a.txt"}});
    CHECK(sorted(Paths{L"C:\\x\\a.txt"}, true) == fm::PasteSort{{}, {L"C:\\x\\a.txt"}});
    // two of one name: the second never writes over the first
    CHECK(sorted(Paths{L"C:\\x\\a.txt", L"C:\\y\\A.TXT", L"C:\\y\\b.txt"}, false) == fm::PasteSort{{L"C:\\y\\A.TXT"}, {L"C:\\x\\a.txt", L"C:\\y\\b.txt"}});
    // where they are already: a copy gets another name, cut files stay
    CHECK(sorted(Paths{L"c:\\TO\\a.txt"}, false) == fm::PasteSort{{L"c:\\TO\\a.txt"}, {}});
    CHECK(sorted(Paths{L"C:\\to\\a.txt"}, true) == fm::PasteSort{});
    CHECK(sorted(Paths{L"D:\\"}, false) == fm::PasteSort{{L"D:\\"}, {}});
}

TEST_CASE("what was overwritten is left alone by undo") {
    using fm::Back;
    using fm::Done;
    const std::vector<Done> only{{Done::Kind::overwrote, L"D:\\src\\one", L"C:\\a\\one"}};
    CHECK(!fm::can_undo(only));
    CHECK(fm::undo_of(only).empty());
    const std::vector<Done> mixed{{Done::Kind::overwrote, L"D:\\src\\one", L"C:\\a\\one"}, {Done::Kind::moved, L"D:\\src\\two", L"C:\\a\\two"}};
    CHECK(fm::can_undo(mixed));
    CHECK(fm::undo_of(mixed) == std::vector<Back>{{Back::Kind::move, L"C:\\a\\two", L"D:\\src"}});
}

TEST_CASE("what arrived in a folder is told from what was there", "[files]") {
    const std::vector<fm::Entry> before{file(L"a.txt"), file(L"B.txt")}, now{file(L"A.TXT"), file(L"b.txt"), file(L"c.txt"), file(L"d.txt")};
    const std::vector<std::wstring> awaited{L"C.txt", L"a.txt"};
    CHECK(fm::arrivals(before, now, awaited, false) == std::vector<std::wstring>{L"c.txt"});
    CHECK(fm::arrivals(before, now, awaited, true) == std::vector<std::wstring>{L"c.txt", L"d.txt"});
    CHECK(fm::arrivals(now, before, awaited, true).empty());
    CHECK(fm::arrivals({}, now, {}, false).empty());
}
