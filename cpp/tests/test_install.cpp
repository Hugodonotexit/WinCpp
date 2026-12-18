// The installer's logic against a temporary folder and a registry key of the test's own: nothing of the real system changes.
#include <catch2/catch_test_macros.hpp>

#include <wincpp/journal.h>
#include <wincpp/registry.h>
#include <wincpp/utf16.h>

#include "helpers.h"
#include "install.h"

using namespace wincpp;
using namespace wincpp::installer;

namespace {

struct Sandbox {
    test::TempDir dir;
    test::TempKey key;
    Layout layout{dir.path / L"source", dir.path / L"Program Files" / L"WinCpp", key.path + L"\\App Paths"};

    Sandbox() {
        std::filesystem::create_directories(layout.source);
        for (const Component& c : components()) {
            test::write_text(layout.source / c.exe, "MZ " + to_utf8(c.exe));
        }
    }
};

const Component& du() {
    return *find_component(L"du");
}

} // namespace

TEST_CASE("components are found by their name", "[install]") {
    CHECK(components().size() == 10);
    REQUIRE(find_component(L"diskmap") != nullptr);
    CHECK(find_component(L"diskmap")->exe == L"wincpp-diskmap.exe");
    CHECK(find_component(L"topbar") == nullptr);
}

TEST_CASE("install puts the program in place and uninstall removes every trace", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    CHECK_FALSE(is_installed(du(), layout));
    CHECK(plan(du(), layout).size() == 3);

    REQUIRE(install(du(), layout));
    CHECK(is_installed(du(), layout));
    CHECK(test::read_text(layout.target(du())) == "MZ wincpp-du.exe");
    CHECK(reg_as_string(*reg_read(layout.app_path_key(du()), L"").value()) == layout.target(du()).native());
    CHECK_FALSE(is_installed(*find_component(L"diskmap"), layout));

    REQUIRE(uninstall(du(), layout));
    CHECK_FALSE(is_installed(du(), layout));
    CHECK_FALSE(std::filesystem::exists(layout.root)); // nothing of WinCpp is left
    CHECK_FALSE(reg_key_exists(layout.app_paths).value());
    CHECK(std::filesystem::exists(layout.source / du().exe)); // the installer's own copy stays
}

TEST_CASE("an update replaces the program and still uninstalls cleanly", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    REQUIRE(install(du(), layout));
    test::write_text(layout.source / du().exe, "MZ v2");
    REQUIRE(install(du(), layout));
    CHECK(test::read_text(layout.target(du())) == "MZ v2");
    REQUIRE(uninstall(du(), layout));
    CHECK_FALSE(std::filesystem::exists(layout.root));
}

TEST_CASE("two components share the root and leave one by one", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const Component& map = *find_component(L"diskmap");
    REQUIRE(install(du(), layout));
    REQUIRE(install(map, layout));
    REQUIRE(uninstall(du(), layout));
    CHECK_FALSE(std::filesystem::exists(layout.target(du())));
    CHECK(std::filesystem::exists(layout.target(map)));
    CHECK(reg_key_exists(layout.app_path_key(map)).value());
    REQUIRE(uninstall(map, layout));
    CHECK_FALSE(std::filesystem::exists(layout.root));
}

TEST_CASE("a failed first install is rolled back", "[install][system]") {
    Sandbox box;
    box.layout.app_paths = L"HKXX\\nowhere"; // the last step fails
    const auto done = install(du(), box.layout);
    CHECK_FALSE(done);
    CHECK_FALSE(is_installed(du(), box.layout));
    CHECK_FALSE(std::filesystem::exists(box.layout.root));
}

TEST_CASE("a missing program and a component that is not installed are errors", "[install][system]") {
    const Sandbox box;
    std::filesystem::remove(box.layout.source / du().exe);
    CHECK_FALSE(install(du(), box.layout));
    CHECK_FALSE(std::filesystem::exists(box.layout.root));
    CHECK_FALSE(uninstall(du(), box.layout));
}

TEST_CASE("an installed WinRust is noticed", "[install]") {
    const test::TempDir dir;
    CHECK_FALSE(winrust_dir(dir.path).has_value());
    std::filesystem::create_directories(dir.path / L"WinRust");
    CHECK_FALSE(winrust_dir(dir.path).has_value()); // an empty folder left behind is no install
    test::write_text(dir.path / L"WinRust" / L"topbar.exe", "MZ");
    CHECK(winrust_dir(dir.path) == dir.path / L"WinRust");
}

TEST_CASE("uninstalling debloat first puts back what debloat changed", "[install][system]") {
    Sandbox f;
    const Component* debloat = find_component(L"debloat");
    REQUIRE(debloat);
    REQUIRE(install(*debloat, f.layout));

    const std::wstring tweak = f.key.path + LR"(\Policies)";
    {
        auto journal = journal::Journal::open(f.layout.root / L"journal" / L"tweaks-base.journal");
        REQUIRE(journal);
        REQUIRE(journal.value().set_reg(tweak, L"AllowTelemetry", reg_dword(0)));
    }
    CHECK(reg_read(tweak, L"AllowTelemetry").value());

    REQUIRE(uninstall(*debloat, f.layout));
    CHECK_FALSE(reg_key_exists(tweak).value());
    CHECK_FALSE(std::filesystem::exists(f.layout.root));
}
