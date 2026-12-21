#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include "boost.h"

using namespace wincpp::taskmgr;
using namespace wincpp::taskmgr::boost;

TEST_CASE("boost: every switch has a key, a name and an explanation", "[taskmgr]") {
    for (const Id id : kAll) {
        CHECK(from_key(key(id)) == id);
        CHECK(!wincpp::t(title(id)).empty());
        CHECK(!wincpp::t(what(id)).empty());
    }
    CHECK(!from_key(L"nothing"));
    CHECK(!debloat_group(Id::game));
    CHECK(!debloat_group(Id::shell));
    CHECK(debloat_group(Id::updaters) == L"updaters");
    CHECK(debloat_group(Id::vbs) == L"vbs");
    CHECK(debloat_group(Id::search) == L"search");
    CHECK(asks_first(Id::search)); // search inside Outlook and by contents goes with it
    CHECK(asks_first(Id::vbs));
    CHECK(asks_first(Id::defender));
    CHECK(!asks_first(Id::game));
}

TEST_CASE("boost: a profile's programs are found whatever the case of the name", "[taskmgr]") {
    for (const Id id : {Id::game, Id::work}) {
        CHECK(!profile_services(id).empty());
        for (const Program& program : profile_programs(id)) {
            CHECK(std::wstring(program.name) == lower(program.name));
        }
    }
    CHECK(profile_services(Id::ntfs).empty());
    CHECK(profile_programs(Id::mem_now).empty());
    const Program* steam = profile_program(Id::work, L"Steam.exe");
    REQUIRE(steam != nullptr);
    CHECK(std::wstring(steam->again) == L"-silent");
    CHECK(profile_program(Id::game, L"steam.exe") == nullptr);
    const Program* helper = profile_program(Id::work, L"steamwebhelper.exe");
    REQUIRE(helper != nullptr);
    CHECK(helper->again == nullptr); // comes back with Steam
    const std::wstring one_drive = L"C:\\a b\\OneDrive.exe", command = L"\"C:\\a b\\OneDrive.exe\" /background";
    CHECK(restart_command(one_drive, L"/background") == command);
    CHECK(restart_command(L"C:\\x.exe", L"") == L"\"C:\\x.exe\"");
    CHECK(command_exe(command) == one_drive);
    CHECK(command_exe(L"cmd /c del") .empty());
    CHECK(command_exe(L"\"unfinished").empty());
}

TEST_CASE("boost: the profile file comes back as it was written", "[taskmgr]") {
    const Profile profile{Id::game, {L"wuauserv", L"BITS"}, {L"\"C:\\Users\\a\\OneDrive.exe\" /background", L"\"C:\\\x444.exe\""}};
    const std::string text = format_profile(profile);
    CHECK(text.starts_with(kProfileHead));
    CHECK(parse_profile(text) == profile);
    CHECK(parse_profile(std::string(kProfileHead) + "work\r\nsvc XblGameSave\r\n") == Profile{Id::work, {L"XblGameSave"}, {}});
    CHECK(!parse_profile(""));
    CHECK(!parse_profile("game\nsvc BITS\n"));                              // no head
    CHECK(!parse_profile("wincpp-profile 2\ngame\n"));                      // another version
    CHECK(!parse_profile(std::string(kProfileHead)));                       // no profile name
    CHECK(!parse_profile(std::string(kProfileHead) + "ntfs\n"));            // not a profile
    CHECK(!parse_profile(std::string(kProfileHead) + "game\ndel C:\\\n")); // an unknown line: nothing is guessed
}

TEST_CASE("boost: only our own debugger value counts as the block", "[taskmgr]") {
    CHECK(is_blocker(L"C:\\WINDOWS\\System32\\systray.exe"));
    CHECK(!is_blocker(L"cmd.exe /c exit"));
    CHECK(!is_blocker(L"C:\\Tools\\systray.exe"));
    CHECK(!is_blocker(L""));
}

TEST_CASE("boost: the cache is dropped only when memory is short, the cache is big and a minute has passed", "[taskmgr]") {
    constexpr std::uint64_t kGb = 1024ULL * 1024 * 1024;
    CHECK(should_purge({32 * kGb, kGb, 8 * kGb}, 60));
    CHECK(!should_purge({32 * kGb, kGb, 8 * kGb}, 59));       // too soon after the last time
    CHECK(!should_purge({32 * kGb, 2 * kGb, 8 * kGb}, 600));  // over 5% free
    CHECK(!should_purge({32 * kGb, kGb, kGb}, 600));          // the cache is small: nothing to win
    CHECK(should_purge({4 * kGb, 400ULL << 20, 2 * kGb}, 60)); // a small PC: the floor is 512 MB, not 5%
    CHECK(!should_purge({4 * kGb, 600ULL << 20, 2 * kGb}, 60));
}

TEST_CASE("boost: one row per switch, in the list's order", "[taskmgr]") {
    std::vector<State> states(kAll.size());
    states[0] = {Status::on, {}};
    states[2] = {Status::info, L"free 1 GB"};
    states[3] = {Status::unavailable, L"why not"};
    states[4] = {Status::busy, {}};
    std::vector<Row> made = rows(states, {L"On", L"Off", L"Working"});
    REQUIRE(made.size() == kAll.size());
    CHECK(made[0].key == L"boost:game");
    CHECK(made[0].cells[1] == L"On");
    CHECK(made[1].cells[1] == L"Off");
    CHECK(made[2].cells[1] == L"free 1 GB");
    CHECK(made[3].cells[1] == L"why not");
    CHECK(made[4].cells[1] == L"Working");
    sort_rows(made, 0, false);
    CHECK(made[0].key == L"boost:game");
    CHECK(made.back().key == L"boost:search");
    CHECK(columns(Page::boost).size() == made[0].cells.size());
}
