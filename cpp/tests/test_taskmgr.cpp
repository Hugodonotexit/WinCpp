#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include <windows.h>

#include "procs.h"

using namespace wincpp::taskmgr;

namespace {

// The offsets of the fields the parser reads, as 64-bit Windows lays the entry out (0x100 bytes in all).
constexpr std::size_t kEntry = 0x100, kNext = 0x00, kThreads = 0x04, kPrivateSet = 0x08, kUser = 0x28, kKernel = 0x30, kNameLength = 0x38, kNamePointer = 0x40,
                      kPid = 0x50, kParent = 0x58, kHandles = 0x60, kPrivateBytes = 0xC8, kRead = 0xE8, kWritten = 0xF0;

template <typename T>
void put(std::vector<std::byte>& buffer, std::size_t at, T value) {
    std::memcpy(buffer.data() + at, &value, sizeof(value));
}

/// Adds one entry with its name right behind it; returns where the entry starts.
std::size_t add_entry(std::vector<std::byte>& buffer, std::uint32_t pid, std::wstring_view name, bool last) {
    const std::size_t at = buffer.size();
    const std::size_t name_bytes = name.size() * sizeof(wchar_t);
    const std::size_t size = (kEntry + name_bytes + 7) & ~std::size_t{7};
    buffer.resize(at + size);
    put<ULONG>(buffer, at + kNext, last ? 0 : static_cast<ULONG>(size));
    put<ULONG>(buffer, at + kThreads, 3);
    put<LONGLONG>(buffer, at + kPrivateSet, 1000);
    put<LONGLONG>(buffer, at + kUser, 20);
    put<LONGLONG>(buffer, at + kKernel, 5);
    put<USHORT>(buffer, at + kNameLength, static_cast<USHORT>(name_bytes));
    put<std::uintptr_t>(buffer, at + kPid, pid);
    put<std::uintptr_t>(buffer, at + kParent, 4);
    put<ULONG>(buffer, at + kHandles, 7);
    put<SIZE_T>(buffer, at + kPrivateBytes, 2000);
    put<LONGLONG>(buffer, at + kRead, 30);
    put<LONGLONG>(buffer, at + kWritten, 12);
    std::memcpy(buffer.data() + at + kEntry, name.data(), name_bytes);
    return at;
}

/// The name pointers are absolute, so they are set once the buffer no longer moves.
void point_names(std::vector<std::byte>& buffer, std::initializer_list<std::size_t> entries) {
    for (const std::size_t at : entries) {
        put<const std::byte*>(buffer, at + kNamePointer, buffer.data() + at + kEntry);
    }
}

Proc proc(std::uint32_t pid, const wchar_t* name, float cpu, std::uint64_t memory, double disk = 0) {
    Proc p;
    p.pid = pid;
    p.name = name;
    p.cpu = cpu;
    p.memory = memory;
    p.disk = disk;
    return p;
}

std::vector<std::wstring> first_cells(const std::vector<Row>& rows) {
    std::vector<std::wstring> out;
    for (const Row& r : rows) {
        out.push_back(r.cells[0]);
    }
    return out;
}

} // namespace

#ifdef _WIN64
TEST_CASE("a process snapshot is read entry by entry", "[taskmgr]") {
    std::vector<std::byte> buffer;
    const std::size_t a = add_entry(buffer, 0, L"", false);
    const std::size_t b = add_entry(buffer, 1234, L"notepad.exe", false);
    const std::size_t c = add_entry(buffer, 99, L"\u0431.exe", true);
    point_names(buffer, {a, b, c});
    const auto all = parse_snapshot(buffer);
    REQUIRE(all.size() == 3);
    CHECK(all[0].pid == 0);
    CHECK(all[0].name.empty());
    const Sample expected{1234, 4, L"notepad.exe", 25, 1000, 2000, 42, 3, 7};
    CHECK(all[1] == expected);
    CHECK(all[2].name == L"\u0431.exe");
}

TEST_CASE("a damaged snapshot is read as far as it is sound", "[taskmgr]") {
    CHECK(parse_snapshot({}).empty());
    std::vector<std::byte> buffer;
    const std::size_t a = add_entry(buffer, 1, L"a.exe", false);
    const std::size_t b = add_entry(buffer, 2, L"b.exe", true);
    point_names(buffer, {a, b});

    SECTION("cut off inside the second entry") {
        const auto all = parse_snapshot(std::span(buffer).first(b + 0x80));
        REQUIRE(all.size() == 1);
        CHECK(all[0].name == L"a.exe");
    }
    SECTION("shorter than one entry") {
        CHECK(parse_snapshot(std::span(buffer).first(0x40)).empty());
    }
    SECTION("the next entry is said to be far past the end") {
        put<ULONG>(buffer, a + kNext, 0x7FFFFFF0);
        CHECK(parse_snapshot(buffer).size() == 1);
    }
    SECTION("an entry that points at itself does not loop") {
        put<ULONG>(buffer, a + kNext, 8);
        CHECK(parse_snapshot(buffer).size() == 1);
    }
    SECTION("a name outside the buffer is not followed") {
        put<std::uintptr_t>(buffer, a + kNamePointer, 0x10);
        put<const std::byte*>(buffer, b + kNamePointer, buffer.data() + buffer.size() - 2); // starts inside, ends outside
        const auto all = parse_snapshot(buffer);
        REQUIRE(all.size() == 2);
        CHECK(all[0].name.empty());
        CHECK(all[1].name.empty());
    }
    SECTION("a name longer than what is left is not read") {
        put<USHORT>(buffer, b + kNameLength, 0xFFFE);
        const auto all = parse_snapshot(buffer);
        REQUIRE(all.size() == 2);
        CHECK(all[1].name.empty());
    }
}
#endif

TEST_CASE("two snapshots give rates", "[taskmgr]") {
    Tracker tracker;
    const std::uint64_t second = 10'000'000;
    std::vector<Sample> samples = {{0, 0, L"", 999, 0, 0, 0, 1, 0}, {4, 0, L"", 0, 10, 10, 0, 1, 0}, {10, 4, L"a.exe", 1000, 50, 60, 100, 2, 3}};
    auto procs = tracker.update(samples, 0, 4);
    REQUIRE(procs.size() == 2); // the idle process is left out
    CHECK(procs[0].name == L"System");
    CHECK(procs[1].cpu == 0);
    CHECK(procs[1].memory == 50);
    CHECK(procs[1].commit == 60);

    samples[2].cpu_time += second * 2; // two of four cores for one second
    samples[2].io_bytes += 4096;
    procs = tracker.update(samples, second, 4);
    CHECK(procs[1].cpu == 50.0F);
    CHECK(procs[1].disk == 4096.0);

    samples[2].cpu_time += second * 80; // more than there was: capped
    procs = tracker.update(samples, second, 4);
    CHECK(procs[1].cpu == 100.0F);

    samples[2].cpu_time = 5; // the pid was given to a new process
    procs = tracker.update(samples, second, 4);
    CHECK(procs[1].cpu == 0);
    samples[2].cpu_time += second;
    procs = tracker.update(samples, second * 2, 0); // no core count: counted as one
    CHECK(procs[1].cpu == 50.0F);

    samples.push_back({11, 4, L"new.exe", second * 50, 0, 0, 0, 1, 1}); // a process first seen now has no rate yet
    procs = tracker.update(samples, second, 4);
    CHECK(procs[2].cpu == 0);
}

TEST_CASE("numbers are written for people", "[taskmgr]") {
    CHECK(format_cpu(0.04F, L'.') == L"0%");
    CHECK(format_cpu(12.34F, L'.') == L"12.3%");
    CHECK(format_cpu(12.34F, L',') == L"12,3%");
    CHECK(format_memory(0, L'.') == L"0.0 MB");
    CHECK(format_memory(5 * 1'048'576 + 524'288, L',') == L"5,5 MB");
    CHECK(format_memory(250ULL * 1'048'576, L'.') == L"250 MB");
    CHECK(format_memory(1234ULL * 1'048'576, L'.') == L"1\u00A0234 MB");
    CHECK(format_memory(1234567ULL * 1'048'576, L'.') == L"1\u00A0234\u00A0567 MB");
    CHECK(format_rate(100, L'.') == L"0 MB/s");
    CHECK(format_rate(1.5 * 1'048'576, L'.') == L"1.5 MB/s");
    CHECK(without_exe(L"chrome.exe") == L"chrome");
    CHECK(without_exe(L"Chrome.EXE") == L"Chrome");
    CHECK(without_exe(L".exe") == L".exe");
    CHECK(without_exe(L"System") == L"System");
}

TEST_CASE("the Processes page adds up the processes of one program", "[taskmgr]") {
    const std::vector<Proc> procs = {proc(1, L"chrome.exe", 10, 100, 5), proc(2, L"Chrome.exe", 5, 200, 1), proc(3, L"notepad.exe", 1, 50)};
    auto rows = process_rows(procs, L'.');
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].key == L"chrome.exe");
    CHECK(rows[0].cells[0] == L"chrome (2)");
    CHECK(rows[0].cells[1] == L"15.0%");
    CHECK(rows[0].sort[2] == 300.0);
    CHECK(rows[0].sort[3] == 6.0);
    CHECK(rows[0].pids == std::vector<std::uint32_t>{1, 2});
    CHECK(rows[1].cells[0] == L"notepad");
    CHECK(rows[0].cells.size() == columns(Page::processes).size());
    CHECK(detail_rows(procs, L'.')[0].cells.size() == columns(Page::details).size());
}

TEST_CASE("rows are sorted by number or by name and stay put when equal", "[taskmgr]") {
    const std::vector<Proc> procs = {proc(30, L"beta.exe", 5, 100), proc(10, L"Alpha.exe", 5, 300), proc(20, L"gamma.exe", 9, 200)};
    auto rows = detail_rows(procs, L'.');
    sort_rows(rows, 2, true); // CPU, largest first; the two equal ones by key
    CHECK(first_cells(rows) == std::vector<std::wstring>{L"gamma.exe", L"Alpha.exe", L"beta.exe"});
    sort_rows(rows, 2, false);
    CHECK(first_cells(rows) == std::vector<std::wstring>{L"Alpha.exe", L"beta.exe", L"gamma.exe"});
    sort_rows(rows, 0, false); // names without regard to case
    CHECK(first_cells(rows) == std::vector<std::wstring>{L"Alpha.exe", L"beta.exe", L"gamma.exe"});
    sort_rows(rows, 0, true);
    CHECK(first_cells(rows) == std::vector<std::wstring>{L"gamma.exe", L"beta.exe", L"Alpha.exe"});
    sort_rows(rows, 3, true);
    CHECK(first_cells(rows) == std::vector<std::wstring>{L"Alpha.exe", L"gamma.exe", L"beta.exe"});
    sort_rows(rows, 99, true); // no such column: nothing breaks
    CHECK(rows.size() == 3);
    std::vector<Row> none;
    sort_rows(none, 0, true);
}

TEST_CASE("the search finds a name or a pid", "[taskmgr]") {
    const std::vector<Proc> procs = {proc(30, L"beta.exe", 0, 0), proc(10, L"Alpha.exe", 0, 0), proc(300, L"gamma.exe", 0, 0)};
    auto rows = detail_rows(procs, L'.');
    filter_rows(rows, L"");
    CHECK(rows.size() == 3);
    filter_rows(rows, lower(L"ALP"));
    CHECK(first_cells(rows) == std::vector<std::wstring>{L"Alpha.exe"});
    rows = detail_rows(procs, L'.');
    filter_rows(rows, L"30"); // the pid 30 exactly, not 300
    CHECK(first_cells(rows) == std::vector<std::wstring>{L"beta.exe"});
    filter_rows(rows, L"nothing");
    CHECK(rows.empty());
}

TEST_CASE("processes Windows cannot live without are not ended", "[taskmgr]") {
    CHECK(is_critical(L"csrss.exe", 700));
    CHECK(is_critical(L"LSASS.EXE", 900));
    CHECK(is_critical(L"anything", 4));
    CHECK(is_critical(L"", 0));
    CHECK(is_critical(L"Registry", 150));
    CHECK_FALSE(is_critical(L"notepad.exe", 1234));
    CHECK_FALSE(is_critical(L"svchost.exe", 1000));
}

TEST_CASE("a program is called by its file's description", "[taskmgr]") {
    CHECK(clean_description(L"  Google Chrome \r\n") == L"Google Chrome");
    CHECK(clean_description(std::wstring(L"Edge\0junk", 9)) == L"Edge");
    CHECK(clean_description(L"a\tb") == L"a b");
    CHECK(clean_description(L" \t ").empty());
    CHECK(clean_description(L"").empty());
    CHECK(clean_description(std::wstring(500, L'x')).size() == 120);

    std::vector<Proc> procs(3);
    procs[0].pid = 10;
    procs[0].name = L"chrome.exe";
    procs[1].pid = 11;
    procs[1].name = L"Chrome.exe";
    procs[1].description = L"Google Chrome";
    procs[1].path = L"C:\\chrome.exe";
    procs[2].pid = 12;
    procs[2].name = L"tool.exe";

    auto rows = process_rows(procs, L'.');
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].cells[0] == L"Google Chrome (2)"); // the description of the first process that has one
    CHECK(rows[0].icon == L"C:\\chrome.exe");
    CHECK(rows[0].key == L"chrome.exe"); // the selection still follows the file name
    CHECK(rows[1].cells[0] == L"tool");
    CHECK(rows[1].icon.empty());

    // the search finds a row by the file name under its description
    filter_rows(rows, L"chrome.e");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].cells[0] == L"Google Chrome (2)");
    rows = process_rows(procs, L'.');
    filter_rows(rows, L"google");
    CHECK(rows.size() == 1);

    const auto details = detail_rows(procs, L'.');
    CHECK(details[1].cells.back() == L"Google Chrome");
    CHECK(details[1].icon == L"C:\\chrome.exe");
    CHECK(details[0].cells.size() == columns(Page::details).size());
}
