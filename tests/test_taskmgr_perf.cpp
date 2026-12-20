#include <catch2/catch_test_macros.hpp>

#include <limits>

#include "perf.h"
#include "procs.h"

using namespace wincpp::taskmgr;

TEST_CASE("a history keeps the last minute, oldest first", "[taskmgr]") {
    History h;
    CHECK(h.size() == 0);
    CHECK(h.last() == 0.0F);
    CHECK(h.max() == 0.0F);
    CHECK(h.values().empty());
    h.push(3);
    h.push(9);
    h.push(5);
    CHECK(h.values() == std::vector<float>{3, 9, 5});
    CHECK(h.last() == 5.0F);
    CHECK(h.max() == 9.0F);
    for (int i = 0; i < 100; ++i) {
        h.push(static_cast<float>(i));
    }
    const auto values = h.values();
    REQUIRE(values.size() == kHistory);
    CHECK(values.front() == 40.0F); // 100 values, the last 60 stay; the 9 has gone
    CHECK(values.back() == 99.0F);
    CHECK(h.max() == 99.0F);
}

TEST_CASE("disk counter names give the number and the letters", "[taskmgr]") {
    CHECK(parse_disk(L"0 C:") == DiskName{0, L"C:"});
    CHECK(parse_disk(L"1 D: E:") == DiskName{1, L"D: E:"});
    CHECK(parse_disk(L"12") == DiskName{12, L""});
    CHECK_FALSE(parse_disk(L"_Total"));
    CHECK_FALSE(parse_disk(L""));
    CHECK_FALSE(parse_disk(L" C:"));
    CHECK_FALSE(parse_disk(L"99999999999999999999 C:")); // no overflow
}

TEST_CASE("the graphics load is the busiest engine type", "[taskmgr]") {
    CHECK(engine_type(L"pid_4_luid_0x00000000_0x0000E4F8_phys_0_eng_0_engtype_3D") == L"3D");
    CHECK(engine_type(L"pid_4_luid_0x0_0x1_phys_0_eng_3_engtype_VideoDecode") == L"VideoDecode");
    CHECK(engine_type(L"nothing here").empty());

    const std::vector<std::pair<std::wstring, double>> engines = {{L"pid_1_eng_0_engtype_3D", 20.0}, {L"pid_2_eng_0_engtype_3D", 15.0},
        {L"pid_1_eng_1_engtype_Copy", 30.0}, {L"pid_3_eng_2_engtype_VideoDecode", -5.0}, {L"pid_9_eng_0_engtype_3D", std::numeric_limits<double>::quiet_NaN()}};
    CHECK(gpu_load(engines) == 35.0F); // 3D: 20 + 15; Copy: 30
    const std::vector<std::pair<std::wstring, double>> busy = {{L"a_engtype_3D", 80.0}, {L"b_engtype_3D", 70.0}};
    CHECK(gpu_load(busy) == 100.0F);
    CHECK(gpu_load({}) == 0.0F);

    // the card a line is about: two numbers in hex, the high one first
    CHECK(card_of(L"pid_4_luid_0x00000000_0x0000E4F8_phys_0_eng_0_engtype_3D") == std::uint64_t{0xE4F8});
    CHECK(card_of(L"luid_0x00000001_0x00013AbC_phys_0") == std::uint64_t{0x100013ABC});
    CHECK(card_of(L"luid_0x0_0x1_phys_0") == std::uint64_t{1});
    CHECK(!card_of(L"pid_1_eng_0_engtype_3D"));
    CHECK(!card_of(L"luid_0x_0x1"));
    CHECK(!card_of(L"luid_0x12"));
    CHECK(!card_of(L"luid_0x12_0x"));
}

TEST_CASE("tunnels and the loopback are not network cards", "[taskmgr]") {
    CHECK(is_virtual_adapter(L"Software Loopback Interface 1"));
    CHECK(is_virtual_adapter(L"Teredo Tunneling Pseudo-Interface"));
    CHECK(is_virtual_adapter(L"isatap.home"));
    CHECK(is_virtual_adapter(L"6to4 Adapter"));
    CHECK_FALSE(is_virtual_adapter(L"Intel[R] Ethernet Controller I226-V"));
    CHECK_FALSE(is_virtual_adapter(L""));
}

TEST_CASE("a graph without a natural limit gets a round top", "[taskmgr]") {
    CHECK(graph_top(0, 1000) == 1000);
    CHECK(graph_top(900, 1000) == 1000);
    CHECK(graph_top(1001, 1000) == 2000);
    CHECK(graph_top(2000, 1000) == 2000);
    CHECK(graph_top(4200, 1000) == 5000);
    CHECK(graph_top(5001, 1000) == 10000);
    CHECK(graph_top(73e6, 1000) == 100e6);
    CHECK(graph_top(std::numeric_limits<double>::quiet_NaN(), 1000) == 1000);
    CHECK(graph_top(std::numeric_limits<double>::infinity(), 1000) == 1000);
    CHECK(graph_top(-5, 1000) == 1000);
}

TEST_CASE("graph points end at the right edge and stay inside", "[taskmgr]") {
    CHECK(graph_points({}, 590, 100, 100).empty());
    const std::vector<float> one = {50};
    CHECK(graph_points(one, 590, 100, 100).empty());
    const std::vector<float> flat = {0, 100};
    CHECK(graph_points(flat, 0, 100, 100).empty());
    CHECK(graph_points(flat, 590, 100, 0).empty());

    // 59 steps of 10 pixels in a width of 590
    const std::vector<float> three = {0, 50, 100};
    const auto points = graph_points(three, 590, 101, 100);
    REQUIRE(points.size() == 3);
    CHECK(points[0] == Point{570, 100});
    CHECK(points[1] == Point{580, 50});
    CHECK(points[2] == Point{590, 0});

    const std::vector<float> wild = {-20, 250, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()};
    for (const Point& p : graph_points(wild, 590, 101, 100)) {
        CHECK(p.y >= 0);
        CHECK(p.y <= 100);
        CHECK(p.x >= 0);
        CHECK(p.x <= 590);
    }

    // more than a minute: only the last minute is drawn, from the left edge
    const std::vector<float> long_run(200, 10.0F);
    const auto full = graph_points(long_run, 590, 101, 100);
    REQUIRE(full.size() == kHistory);
    CHECK(full.front().x == 0);
    CHECK(full.back().x == 590);
}

TEST_CASE("performance figures read like the rest of the table", "[taskmgr]") {
    CHECK(format_uptime(0) == L"0:00:00");
    CHECK(format_uptime(3725) == L"1:02:05");
    CHECK(format_uptime(3 * 86400 + 7 * 3600 + 15 * 60 + 42) == L"3:07:15:42");
    CHECK(format_link(1e9, L'.') == L"1 Gbit/s");
    CHECK(format_link(2.5e9, L',') == L"2,5 Gbit/s");
    CHECK(format_link(100e6, L'.') == L"100 Mbit/s");
    CHECK(format_link(866.7e6, L'.') == L"866.7 Mbit/s");
    CHECK(format_link(0, L'.').empty());
    CHECK(format_ghz(4200, L'.') == L"4.20 GHz");
    CHECK(format_ghz(3394, L',') == L"3,39 GHz");
    CHECK(format_ghz(0, L'.').empty());
    CHECK(format_ms(1.44, L'.') == L"1.4 ms");
    CHECK(format_ms(-3, L'.') == L"0.0 ms");
    CHECK(format_gb(17ULL << 30, L'.') == L"17.0 GB");
    CHECK(format_gb(512ULL << 20, L'.') == L"512 MB");
    CHECK(format_gb(0, L'.') == L"0 MB");
}

TEST_CASE("the performance page is no table", "[taskmgr]") {
    CHECK(columns(Page::performance).empty());
    CHECK(default_sort(Page::performance) == std::pair(0, false));
}
