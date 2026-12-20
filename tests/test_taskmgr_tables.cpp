#include <catch2/catch_test_macros.hpp>

#include "tables.h"

using namespace wincpp::taskmgr;

namespace {
const Words kWords = {L"Running", L"Stopped", L"Enabled", L"Disabled", {L"user key", L"machine key", L"machine key 32", L"user folder", L"machine folder"}};
}

TEST_CASE("a startup entry runs unless its approval value is odd", "[taskmgr]") {
    CHECK(approval_enabled(std::nullopt)); // never switched: it runs
    CHECK(approval_enabled(std::uint8_t{2}));
    CHECK(approval_enabled(std::uint8_t{6}));
    CHECK(approval_enabled(std::uint8_t{0}));
    CHECK_FALSE(approval_enabled(std::uint8_t{3}));
    CHECK_FALSE(approval_enabled(std::uint8_t{7}));
    CHECK_FALSE(approval_enabled(std::uint8_t{1}));
}

TEST_CASE("the approval value is what Windows writes", "[taskmgr]") {
    CHECK(approval_value(true, 0x1122334455667788ULL) == std::array<std::uint8_t, 12>{2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    CHECK(approval_value(false, 0x1122334455667788ULL) == std::array<std::uint8_t, 12>{3, 0, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11});
    // what is written reads back as what was meant
    CHECK(approval_enabled(approval_value(true, 5)[0]));
    CHECK_FALSE(approval_enabled(approval_value(false, 5)[0]));
}

TEST_CASE("each startup source has its switch and its rights", "[taskmgr]") {
    CHECK(approved_key(Source::run_user) == L"Run");
    CHECK(approved_key(Source::run_machine) == L"Run");
    CHECK(approved_key(Source::run_machine_32) == L"Run32");
    CHECK(approved_key(Source::folder_user) == L"StartupFolder");
    CHECK(approved_key(Source::folder_machine) == L"StartupFolder");
    CHECK_FALSE(needs_admin(Source::run_user));
    CHECK_FALSE(needs_admin(Source::folder_user));
    CHECK(needs_admin(Source::run_machine));
    CHECK(needs_admin(Source::run_machine_32));
    CHECK(needs_admin(Source::folder_machine));
}

TEST_CASE("service and startup rows fill their page's columns", "[taskmgr]") {
    const std::vector<Service> services = {{L"Spooler", L"Print Spooler", 1234, true}, {L"Fax", L"Fax", 0, false}};
    const auto rows = service_rows(services, kWords);
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].cells == std::vector<std::wstring>{L"Spooler", L"1234", L"Print Spooler", L"Running"});
    CHECK(rows[0].pids == std::vector<std::uint32_t>{1234});
    CHECK(rows[1].cells == std::vector<std::wstring>{L"Fax", L"", L"Fax", L"Stopped"});
    CHECK(rows[1].pids.empty());
    CHECK(rows[0].cells.size() == columns(Page::services).size());

    // the same name in two sources stays two rows with keys of their own
    const std::vector<StartupItem> items = {{L"App", L"\"C:\\a.exe\" -x", Source::run_user, true}, {L"App", L"C:\\b.exe", Source::run_machine, false}};
    const auto startup = startup_rows(items, kWords);
    REQUIRE(startup.size() == 2);
    CHECK(startup[0].cells == std::vector<std::wstring>{L"App", L"Enabled", L"\"C:\\a.exe\" -x", L"user key"});
    CHECK(startup[1].cells == std::vector<std::wstring>{L"App", L"Disabled", L"C:\\b.exe", L"machine key"});
    CHECK(startup[0].key != startup[1].key);
    CHECK(startup[1].key == startup_key(items[1]));
    CHECK(startup[0].cells.size() == columns(Page::startup).size());
    CHECK(default_sort(Page::startup) == std::pair(0, false));
}
