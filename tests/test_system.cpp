// Registry, services and processes against the real system: a registry key of the test's own, and read-only queries.
#include <catch2/catch_test_macros.hpp>

#include <windows.h>

#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/services.h>

#include "helpers.h"

using namespace wincpp;

TEST_CASE("registry values are written, read and deleted", "[registry][system]") {
    const test::TempKey key;
    const std::wstring sub = key.path + L"\\sub";
    const auto none = reg_read(sub, L"Name");
    REQUIRE(none);
    CHECK_FALSE(none.value().has_value()); // no such key

    REQUIRE(reg_write(sub, L"Name", reg_sz(L"text")));
    REQUIRE(reg_write(sub, L"", reg_dword(0xDEADBEEF)));
    const RegValue binary{REG_BINARY, {1, 2, 3}};
    REQUIRE(reg_write(sub, L"Blob", binary));
    CHECK(reg_as_string(*reg_read(sub, L"Name").value()) == L"text");
    CHECK(reg_as_dword(*reg_read(sub, L"").value()) == 0xDEADBEEF);
    CHECK(*reg_read(sub, L"Blob").value() == binary);
    CHECK_FALSE(reg_as_dword(binary).has_value());
    CHECK_FALSE(reg_as_string(binary).has_value());
    CHECK_FALSE(reg_read(sub, L"Other").value().has_value()); // no such value

    REQUIRE(reg_delete_key_if_empty(sub));
    CHECK(reg_key_exists(sub).value()); // it has values: left alone
    REQUIRE(reg_delete_value(sub, L"Name"));
    REQUIRE(reg_delete_value(sub, L"Name")); // already gone
    REQUIRE(reg_delete_value(sub, L""));
    REQUIRE(reg_delete_value(sub, L"Blob"));
    REQUIRE(reg_delete_key_if_empty(sub));
    CHECK_FALSE(reg_key_exists(sub).value());
    REQUIRE(reg_delete_key_if_empty(sub)); // already gone
}

TEST_CASE("only real registry roots are accepted", "[registry]") {
    CHECK_FALSE(reg_read(L"HKXX\\Software", L"a"));
    CHECK_FALSE(reg_write(L"Software\\X", L"a", reg_dword(1)));
    CHECK_FALSE(reg_delete_tree(L"HKCU")); // never a whole root
    CHECK(reg_key_exists(L"HKEY_CURRENT_USER\\Software").value());
    CHECK(reg_key_exists(L"hklm\\SOFTWARE").value());
}

TEST_CASE("start modes map to the service manager's numbers and to their names", "[services]") {
    CHECK(start_mode_from(SERVICE_AUTO_START, false) == StartMode::automatic);
    CHECK(start_mode_from(SERVICE_AUTO_START, true) == StartMode::delayed_auto);
    CHECK(start_mode_from(SERVICE_DEMAND_START, true) == StartMode::demand);
    CHECK(start_mode_from(SERVICE_DISABLED, false) == StartMode::disabled);
    CHECK_FALSE(start_mode_from(SERVICE_BOOT_START, false).has_value());
    CHECK_FALSE(start_mode_from(SERVICE_SYSTEM_START, false).has_value());
    for (const StartMode mode : {StartMode::automatic, StartMode::delayed_auto, StartMode::demand, StartMode::disabled}) {
        CHECK(start_mode_from_string(to_string(mode)) == mode);
    }
    CHECK_FALSE(start_mode_from_string("boot").has_value());
}

TEST_CASE("a service's start mode is read", "[services][system]") {
    const auto none = service_start_mode(L"wincpp-no-such-service");
    REQUIRE(none);
    CHECK_FALSE(none.value().has_value());
    const auto rpc = service_start_mode(L"RpcSs"); // every Windows has it, started automatically
    REQUIRE(rpc);
    CHECK(rpc.value() == StartMode::automatic);
}

TEST_CASE("the running processes are listed", "[processes][system]") {
    const std::wstring self = exe_path().filename().native();
    CHECK(process_running(self));
    CHECK_FALSE(process_running(L"wincpp-no-such-process.exe"));
    bool found = false;
    for (const ProcessInfo& process : list_processes()) {
        found = found || process.pid == GetCurrentProcessId();
    }
    CHECK(found);
}

TEST_CASE("a program's output and exit code are captured", "[processes][system]") {
    wchar_t system[MAX_PATH] = {};
    REQUIRE(GetSystemDirectoryW(system, MAX_PATH) != 0);
    const std::filesystem::path cmd = std::filesystem::path(system) / L"cmd.exe";
    const auto ran = run_captured(cmd, L"/d /c \"echo out& echo err 1>&2& exit 7\"");
    REQUIRE(ran);
    CHECK(ran.value().code == 7);
    CHECK(ran.value().output.find("out") != std::string::npos);
    CHECK(ran.value().output.find("err") != std::string::npos);
    CHECK(!run_captured(std::filesystem::path(system) / L"wincpp-no-such-program.exe", L""));
}

TEST_CASE("the folders WinCpp uses are known", "[files][system]") {
    CHECK(install_root().filename() == L"WinCpp");
    CHECK(install_root().is_absolute());
    CHECK(config_path().filename() == L"config.ini");
    CHECK(io_error(L"a.txt", 5).message.starts_with(L"a.txt: error 5 (")); // then what Windows says, in its language
    CHECK(system_text(0x2FFFFFFF).empty());
    CHECK(std::filesystem::exists(exe_path()));
}
