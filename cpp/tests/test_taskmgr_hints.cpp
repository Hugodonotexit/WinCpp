#include <catch2/catch_test_macros.hpp>

#include <limits>

#include "hints.h"
#include "perf.h"

using namespace wincpp::taskmgr;

namespace {

Proc proc(std::uint32_t pid, const wchar_t* name, float average, float now, std::uint64_t memory = 0, float gpu = 0) {
    Proc p;
    p.pid = pid;
    p.name = name;
    p.average = average;
    p.cpu = now;
    p.memory = memory;
    p.gpu = gpu;
    return p;
}

} // namespace

TEST_CASE("a quiet machine gets one hint: all is well", "[taskmgr]") {
    const std::vector<Proc> procs = {proc(1, L"a.exe", 1, 2), proc(2, L"b.exe", 7.9F, 30)};
    CHECK(hints(procs, {}, L'.') == std::vector<Hint>{{Hint::Kind::fine, {}}});
    CHECK(hints({}, {}, L'.') == std::vector<Hint>{{Hint::Kind::fine, {}}});
}

TEST_CASE("busy programs are named, at most three, by their average", "[taskmgr]") {
    std::vector<Proc> procs = {proc(1, L"chrome.exe", 6, 1), proc(2, L"chrome.exe", 5, 2), proc(3, L"game.exe", 40, 55), proc(4, L"a.exe", 9, 9), proc(5, L"b.exe", 8, 8),
        proc(6, L"spike.exe", 2, 99)};
    procs[1].description = L"Google Chrome";
    const auto found = hints(procs, {}, L'.');
    REQUIRE(found.size() == 3);
    CHECK(found[0] == Hint{Hint::Kind::cpu, {L"game", L"40", L"55"}});
    CHECK(found[1] == Hint{Hint::Kind::cpu, {L"Google Chrome (2)", L"11", L"3"}}); // the two together, by the description
    CHECK(found[2] == Hint{Hint::Kind::cpu, {L"a", L"9", L"9"}});
}

TEST_CASE("full memory, a busy or slow disk, the graphics card and hung windows are told", "[taskmgr]") {
    const std::vector<Proc> procs = {proc(1, L"big.exe", 0, 0, 3ULL << 30), proc(2, L"mid.exe", 0, 0, 2ULL << 30), proc(3, L"mid.exe", 0, 0, 2ULL << 30),
        proc(4, L"small.exe", 0, 0, 1ULL << 20, 80), proc(5, L"tiny.exe", 0, 0, 1)};
    HintInput input;
    input.cpu = 95;
    input.memory = 91.4F;
    input.disk = L"Disk 0 (C:)";
    input.disk_active = 97;
    input.disk_bytes = 200.0 * 1024 * 1024;
    input.disk_response = 120;
    input.hung = {{4, L"Frozen window"}, {999, L"Gone"}};
    const auto found = hints(procs, input, L'.');
    REQUIRE(found.size() == 7);
    CHECK(found[0] == Hint{Hint::Kind::cpu_full, {}});
    CHECK(found[1].kind == Hint::Kind::memory);
    CHECK(found[1].args[0] == L"91");
    CHECK(found[1].args[1].starts_with(L"mid (2) \x2014 ")); // 4 GB together, ahead of big's 3
    CHECK(found[1].args[1].find(L"big") != std::wstring::npos);
    CHECK(found[1].args[1].find(L"tiny") == std::wstring::npos); // only three
    CHECK(found[2] == Hint{Hint::Kind::disk, {L"Disk 0 (C:)", L"97", L"200"}});
    CHECK(found[3] == Hint{Hint::Kind::disk_slow, {L"Disk 0 (C:)", L"120", L"97"}});
    CHECK(found[4] == Hint{Hint::Kind::gpu, {L"small", L"80"}});
    CHECK(found[5] == Hint{Hint::Kind::hung, {L"Frozen window", L"small.exe"}});
    CHECK(found[6] == Hint{Hint::Kind::hung, {L"Gone", L"PID 999"}});

    // wild readings do not break the texts
    HintInput wild;
    wild.disk_active = 95;
    wild.disk_bytes = std::numeric_limits<double>::quiet_NaN();
    const auto odd = hints({}, wild, L'.');
    REQUIRE(odd.size() == 1);
    CHECK(odd[0].args[2] == L"0");
}

TEST_CASE("the average follows the load over half a minute", "[taskmgr]") {
    Tracker tracker;
    Sample s;
    s.pid = 8;
    s.name = L"a.exe";
    const std::uint64_t second = 10'000'000;
    CHECK(tracker.update({&s, 1}, 0, 1)[0].average == 0.0F);
    float average = 0;
    for (int i = 0; i < 10; ++i) { // ten seconds flat out
        s.cpu_time += second;
        average = tracker.update({&s, 1}, second, 1)[0].average;
    }
    CHECK(average > 85.0F); // the first reading had no rate
    for (int i = 0; i < 5; ++i) { // then idle: the average comes down, but not at once
        average = tracker.update({&s, 1}, second, 1)[0].average;
    }
    CHECK(average > 40.0F);
    CHECK(average < 80.0F);
    for (int i = 0; i < 200; ++i) {
        average = tracker.update({&s, 1}, second, 1)[0].average;
    }
    CHECK(average < 1.0F);
}

TEST_CASE("the graphics load of a process is its busiest engine type", "[taskmgr]") {
    const std::vector<std::pair<std::wstring, double>> engines = {{L"pid_10_luid_0x0_0x1_phys_0_eng_0_engtype_3D", 20.0}, {L"pid_10_luid_0x0_0x1_phys_0_eng_1_engtype_3D", 15.0},
        {L"pid_10_luid_0x0_0x1_phys_0_eng_2_engtype_Copy", 30.0}, {L"pid_11_luid_0x0_0x1_phys_0_eng_0_engtype_VideoDecode", 250.0}, {L"pid_12_eng_0_engtype_3D", 0.0},
        {L"luid_0x0_0x1_phys_0", 50.0}, {L"pid_x_engtype_3D", 50.0}, {L"pid_99999999999_engtype_3D", 50.0}, {L"pid_13_engtype_3D", std::numeric_limits<double>::infinity()}};
    const auto by_pid = gpu_by_process(engines);
    REQUIRE(by_pid.size() == 2);
    CHECK(by_pid.at(10) == 35.0F);
    CHECK(by_pid.at(11) == 100.0F);
}
