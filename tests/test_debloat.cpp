#include <catch2/catch_test_macros.hpp>

#include <set>

#include <wincpp/textblock.h>
#include <wincpp/utf16.h>

#include "rules.h"

using namespace wincpp;
using namespace wincpp::debloat;

TEST_CASE("groups are named on the command line, the base group is not", "[debloat]") {
    CHECK(parse_group(L"dns") == Group::dns);
    CHECK(parse_group(L"vbs") == Group::vbs);
    CHECK(parse_group(L"search") == Group::search);
    CHECK(journal_name(Group::search) == L"tweaks-search.journal");
    CHECK_FALSE(parse_group(L"base"));
    CHECK_FALSE(parse_group(L"DNS"));
    CHECK_FALSE(parse_group(L""));
    CHECK(journal_name(Group::base) == L"tweaks-base.journal");
    CHECK(journal_name(Group::updaters) == L"tweaks-updaters.journal");
}

TEST_CASE("every group changes something, and only in places debloat may touch", "[debloat]") {
    CHECK(services(Group::base).size() == 12);
    CHECK(registry(Group::base).size() == 23);
    CHECK(registry(Group::ntfs).size() == 2);
    CHECK(registry(Group::background).size() == 3);
    CHECK(registry(Group::vbs).size() == 2);
    CHECK(services(Group::dns).empty());
    REQUIRE(services(Group::search).size() == 1);
    CHECK(services(Group::search)[0].name == L"WSearch"); // Windows' index only, never ours
    CHECK(registry(Group::search).empty());
    CHECK(registry(Group::defender).empty());
    for (const Group group : {Group::base, Group::updaters, Group::ntfs, Group::background, Group::vbs, Group::search}) {
        for (const RegItem& item : registry(group)) {
            INFO(to_utf8(item.key));
            CHECK((item.key.starts_with(L"HKLM\\") || item.key.starts_with(L"HKCU\\")));
            CHECK_FALSE(item.value.empty());
        }
        for (const ServiceItem& item : services(group)) {
            INFO(to_utf8(item.name));
            CHECK(item.name != L"WinDefend"); // protection is never switched off
            CHECK(item.name != L"wuauserv");
        }
    }
}

TEST_CASE("updater tasks are found by the start of their path, in any case", "[debloat]") {
    CHECK(is_updater_task(LR"(\Adobe Acrobat Update Task)"));
    CHECK(is_updater_task(LR"(\mozilla\firefox background update 308046B0AF4A39CB)"));
    CHECK(is_updater_task(LR"(\OneDrive Standalone Update Task-S-1-5-21-1-2-3-1001)"));
    CHECK_FALSE(is_updater_task(LR"(\Microsoft\Windows\WindowsUpdate\Scheduled Start)"));
    CHECK_FALSE(is_updater_task(LR"(\GoogleUpdateTaskMachineCore)")); // a browser must patch itself
    CHECK_FALSE(is_updater_task(LR"(\MicrosoftEdgeUpdateTaskMachineUA)"));
    CHECK_FALSE(is_updater_task(std::wstring(kWingetTask)));
    CHECK_FALSE(is_updater_task(L""));
}

TEST_CASE("Steam's library list gives its folders", "[debloat]") {
    const std::string vdf = "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n\t\t\"label\"\t\t\"\"\n\t}\n"
                            "\t\"1\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\Игры\"\r\n\t\t\"apps\"\n\t\t{\n\t\t\t\"730\"\t\t\"1\"\n\t\t}\n\t}\n}\n";
    const auto paths = parse_vdf_paths(vdf);
    REQUIRE(paths.size() == 2);
    CHECK(paths[0] == LR"(C:\Program Files (x86)\Steam)");
    CHECK(paths[1] == L"D:\\Игры");
    CHECK(parse_vdf_paths("").empty());
    CHECK(parse_vdf_paths("\"path\"").empty());
    CHECK(parse_vdf_paths("\"path\" \"unclosed").empty());
}

TEST_CASE("the hosts block lists each domain once and no Microsoft host", "[debloat]") {
    const std::string body = hosts_body();
    std::set<std::string> seen;
    std::size_t at = 0;
    while (at < body.size()) {
        const std::size_t end = body.find("\r\n", at);
        REQUIRE(end != std::string::npos);
        const std::string row = body.substr(at, end - at);
        at = end + 2;
        INFO(row);
        REQUIRE(row.starts_with("0.0.0.0 "));
        const std::string domain = row.substr(8);
        CHECK(domain.find_first_of(" \t#") == std::string::npos);
        CHECK(domain.find('.') != std::string::npos);
        CHECK(domain.find("microsoft") == std::string::npos);
        CHECK(domain.find("windows") == std::string::npos);
        CHECK(seen.insert(domain).second);
    }
    CHECK(seen.size() == hosts_count());
    CHECK(hosts_count() > 150);
}

TEST_CASE("a block is added after the file's own lines and cut out without a trace", "[textblock]") {
    const std::string own = "# hosts\r\n127.0.0.1 localhost\r\n";
    const std::string with = with_block(own, kHostsBegin, "0.0.0.0 a.example\r\n", kHostsEnd);
    CHECK(with == own + "\r\n" + std::string(kHostsBegin) + "\r\n0.0.0.0 a.example\r\n" + std::string(kHostsEnd) + "\r\n");
    CHECK(has_block(with, kHostsBegin));
    CHECK_FALSE(has_block(own, kHostsBegin));
    CHECK(strip_block(with, kHostsBegin, kHostsEnd) == own);

    // an empty file, a file without a last line end, and lines the user added after the block
    CHECK(strip_block(with_block("", kHostsBegin, "x\r\n", kHostsEnd), kHostsBegin, kHostsEnd).empty());
    CHECK(strip_block(with_block("a", kHostsBegin, "x\r\n", kHostsEnd), kHostsBegin, kHostsEnd) == "a\r\n");
    CHECK(strip_block(with + "10.0.0.1 nas\r\n", kHostsBegin, kHostsEnd) == own + "10.0.0.1 nas\r\n");
}

TEST_CASE("a block that is not whole is left alone", "[textblock]") {
    const std::string begin(kHostsBegin), end(kHostsEnd);
    CHECK(strip_block("a\r\n" + begin + "\r\nx\r\n", begin, end) == "a\r\n" + begin + "\r\nx\r\n"); // no end
    CHECK(strip_block(end + "\r\n" + begin + "\r\n", begin, end) == end + "\r\n" + begin + "\r\n"); // wrong order
    CHECK(strip_block("plain", begin, end) == "plain");
    CHECK(strip_block("plain", "", "") == "plain");
}
