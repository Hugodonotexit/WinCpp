#include <catch2/catch_test_macros.hpp>

#include <limits>

#include "usage.h"

using namespace wincpp::taskmgr;

namespace {

Proc proc(std::uint32_t pid, const wchar_t* name, const wchar_t* user, float cpu, std::uint64_t memory, double disk) {
    Proc p;
    p.pid = pid;
    p.name = name;
    p.user = user;
    p.cpu = cpu;
    p.memory = memory;
    p.disk = disk;
    return p;
}

} // namespace

TEST_CASE("users add their processes up", "[taskmgr]") {
    const std::vector<Proc> procs = {proc(1, L"a.exe", L"PC\\Ann", 10, 1 << 20, 100), proc(2, L"b.exe", L"pc\\ann", 5, 2 << 20, 0), proc(3, L"lsass.exe", L"", 1, 1 << 20, 0),
        proc(4, L"c.exe", L"PC\\Bob", 0, 0, 0)};
    const auto rows = user_rows(procs, L"SYSTEM", L'.');
    REQUIRE(rows.size() == 3);
    const auto& ann = rows[0]; // by lowered account
    CHECK(ann.cells[0] == L"PC\\Ann"); // spelled as its first process has it
    CHECK(ann.cells[1] == L"2");
    CHECK(ann.sort[2] == 15.0);
    CHECK(ann.pids == std::vector<std::uint32_t>{1, 2});
    CHECK(rows[2].cells[0] == L"SYSTEM"); // no account known
    CHECK(rows[0].key != rows[1].key);
    CHECK(rows[0].cells.size() == columns(Page::users).size());
    CHECK(user_rows({}, L"SYSTEM", L'.').empty());
}

TEST_CASE("sixty seconds make a minute of history", "[taskmgr]") {
    MinuteMeter meter;
    std::vector<Proc> procs = {proc(1, L"quiet.exe", L"", 1, 0, 1000), proc(2, L"busy.exe", L"", 30, 0, 3000), proc(3, L"busy.exe", L"", 20, 0, 0),
        proc(0, L"Idle", L"", 90, 0, 0)};
    procs[0].description = L"Quiet Tool";
    for (int i = 0; i < 59; ++i) {
        CHECK_FALSE(meter.add(i < 30 ? 20.0F : 40.0F, 50.0F, procs, 1000 + i));
    }
    const auto minute = meter.add(40.0F, 50.0F, procs, 1059);
    REQUIRE(minute);
    CHECK(minute->time == 1059);
    CHECK(minute->cpu == 30.0F);
    CHECK(minute->memory == 50.0F);
    CHECK(minute->disk == 4000.0);
    CHECK(minute->top == L"busy"); // both busy.exe together; the idle process never counts

    // the next minute starts from nothing
    for (int i = 0; i < 59; ++i) {
        CHECK_FALSE(meter.add(0, 0, {}, 2000 + i));
    }
    const auto empty = meter.add(std::numeric_limits<float>::quiet_NaN(), 500.0F, {}, 2059);
    REQUIRE(empty);
    CHECK(empty->cpu == 0.0F);
    CHECK(empty->top.empty());
    CHECK(empty->memory < 10.0F); // one wild reading is cut to 100
}

TEST_CASE("the history log reads back what was written", "[taskmgr]") {
    const std::vector<Minute> minutes = {{1700000000, 12.5F, 61.0F, 2048.0, L"Google Chrome"}, {1700000060, 0.0F, 60.0F, 0.0, L""},
        {1700000120, 100.0F, 99.5F, 1e9, L"\x0438\x0433\x0440\x0430"}};
    const std::string file = write_log(minutes);
    CHECK(file.starts_with(kLogHeader));
    const auto back = read_log(file);
    REQUIRE(back);
    CHECK(*back == minutes);

    // only the newest are kept
    const auto last = read_log(file, 2);
    REQUIRE(last);
    REQUIRE(last->size() == 2);
    CHECK(last->front().time == 1700000060);

    // a name cannot break the line
    Minute odd{5, 1, 1, 1, L"a\tb\nc"};
    const auto cleaned = read_log(write_log({&odd, 1}));
    REQUIRE(cleaned);
    REQUIRE(cleaned->size() == 1);
    CHECK(cleaned->front().top == L"a b c");
}

TEST_CASE("a damaged or foreign history log does no harm", "[taskmgr]") {
    CHECK(read_log("")->empty()); // no file yet
    CHECK_FALSE(read_log("wincpp-taskmgr-history 2\n1\t1\t1\t1\tx\n")); // a newer version: left alone
    CHECK_FALSE(read_log("something else entirely"));

    std::string file(kLogHeader);
    file += "1700000000\t10.0\t50.0\t0.0\tgood\n";
    file += "not a number\t10.0\t50.0\t0.0\tx\n";
    file += "1700000060\t250.0\t50.0\t0.0\tx\n";  // no such load
    file += "1700000060\t10.0\t50.0\n";           // fields missing
    file += "1700000060\t1\t1\t1\tx\textra\n";    // one too many
    file += "1700000060\tnan\t50.0\t0.0\tx\n";
    file += "-5\t10.0\t50.0\t0.0\tx\n";
    file += "1700000120\t20.0\t50.0\t0.0\t\n";    // no busiest program is fine
    file += "1700000180\t20.0\t50.0\t0.0\tcut off"; // the write was interrupted
    const auto minutes = read_log(file);
    REQUIRE(minutes);
    REQUIRE(minutes->size() == 2);
    CHECK(minutes->front().top == L"good");
    CHECK(minutes->back().time == 1700000120);
}

TEST_CASE("history rows are newest first", "[taskmgr]") {
    const std::vector<Minute> minutes = {{100, 10.0F, 50.0F, 0.0, L"Old"}, {160, 20.0F, 51.0F, 0.0, L"New Tool"}};
    auto rows = history_rows(minutes, [](std::int64_t time) { return L"t" + std::to_wstring(time); }, L'.');
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].cells[0] == L"t160");
    CHECK(rows[0].cells[4] == L"New Tool");
    CHECK(rows[0].cells.size() == columns(Page::history).size());
    CHECK(rows[0].key != rows[1].key);
    sort_rows(rows, 0, false); // by the moment, not by its text
    CHECK(rows[0].cells[0] == L"t100");
    filter_rows(rows, L"new t"); // by the program
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].cells[0] == L"t160");
    CHECK(default_sort(Page::history) == std::pair(0, true));
}
