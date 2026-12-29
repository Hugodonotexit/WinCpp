// The installer's logic against a temporary folder and a registry key of the test's own: nothing of the real system changes.
#include <thread>

#include <windows.h>

#include <objbase.h>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <wil/resource.h>
#include <wincpp/journal.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/utf16.h>

#include "helpers.h"
#include "choice.h"
#include "install.h"
#include "payload.h"

using namespace wincpp;
using namespace wincpp::installer;

namespace {

struct Sandbox {
    test::TempDir dir;
    test::TempKey key;
    Layout layout{dir.path / L"source", dir.path / L"Program Files" / L"WinCpp", key.path + L"\\App Paths", key.path + L"\\Exe Options", key.path + L"\\Blocked", key.path + L"\\Run", key.path + L"\\Classes", dir.path / L"Start Menu", false, key.path + L"\\Winlogon", key.path + L"\\GameConfigStore", key.path + L"\\GameDVR", key.path + L"\\User Run", key.path + L"\\Advanced", key.path + L"\\Links"};

    Sandbox() {
        std::filesystem::create_directories(layout.source);
        for (const Component& c : components()) {
            if (c.has_program()) {
                test::write_text(layout.source / c.exe, "MZ " + to_utf8(c.exe));
            }
        }
    }
};

const Component& du() {
    return *find_component(L"du");
}

} // namespace

TEST_CASE("components are found by their name", "[install]") {
    CHECK(components().size() == 33);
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

TEST_CASE("Settings opens the store's links, also after an update from a version without them", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const Component& settings = *find_component(L"settings");
    const auto command = [&layout] { return reg_read(layout.links + LR"(\shell\open\command)", L"").value(); };
    refresh_starts(layout);
    CHECK_FALSE(command()); // not installed: nothing is written
    REQUIRE(install(settings, layout));
    CHECK(reg_as_string(*command()) == L"\"" + layout.target(settings).native() + L"\" --link \"%1\"");
    CHECK(reg_read(layout.links, L"URL Protocol").value());
    REQUIRE(reg_delete_tree(layout.links));
    refresh_starts(layout);
    CHECK(command());
    REQUIRE(uninstall(settings, layout));
    CHECK_FALSE(reg_key_exists(layout.links).value());
}

TEST_CASE("window snapping turns Windows' own snap bar off, once, and gives it back", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const Component& snap = *find_component(L"snap");
    const auto bar = [&layout] { return reg_as_dword(*reg_read(layout.explorer_advanced, Layout::kSnapBar).value()); };
    REQUIRE(reg_write(layout.explorer_advanced, Layout::kSnapBar, reg_dword(1)));
    CHECK_FALSE(behind(snap, layout)); // not installed

    { // as an earlier version left it: installed, the bar untouched
        auto journal = journal::Journal::open(layout.journal(snap));
        REQUIRE(journal);
        REQUIRE(journal.value().make_dir(layout.target(snap).parent_path()));
        REQUIRE(journal.value().put_file(layout.source / snap.exe, layout.target(snap)));
    }
    REQUIRE(is_installed(snap, layout));
    CHECK(behind(snap, layout));

    REQUIRE(install(snap, layout));
    CHECK(bar() == 0U);
    CHECK_FALSE(behind(snap, layout));

    REQUIRE(reg_write(layout.explorer_advanced, Layout::kSnapBar, reg_dword(1))); // the user wants Windows' bar
    REQUIRE(install(snap, layout)); // an update leaves that alone
    CHECK(bar() == 1U);
    REQUIRE(reg_write(layout.explorer_advanced, Layout::kSnapBar, reg_dword(0)));

    REQUIRE(uninstall(snap, layout));
    CHECK(bar() == 1U);
    CHECK_FALSE(std::filesystem::exists(layout.root));

    REQUIRE(reg_delete_value(layout.explorer_advanced, Layout::kSnapBar)); // as on a fresh Windows
    REQUIRE(install(snap, layout));
    CHECK(bar() == 0U);
    REQUIRE(uninstall(snap, layout));
    CHECK_FALSE(reg_read(layout.explorer_advanced, Layout::kSnapBar).value());
}

TEST_CASE("game recording goes off without a program and comes back as it was", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const Component& recording = *find_component(L"gamerecording");
    REQUIRE(reg_write(layout.game_store, L"GameDVR_Enabled", reg_dword(1))); // the other value does not exist, as on a fresh Windows
    CHECK(plan(recording, layout).size() == 2);

    REQUIRE(install(recording, layout));
    CHECK(is_installed(recording, layout));
    CHECK(reg_as_dword(*reg_read(layout.game_store, L"GameDVR_Enabled").value()) == 0U);
    CHECK(reg_as_dword(*reg_read(layout.game_capture, L"AppCaptureEnabled").value()) == 0U);
    CHECK_FALSE(std::filesystem::exists(layout.root / L"gamerecording")); // no folder, no "App Paths" entry
    CHECK_FALSE(reg_key_exists(layout.app_paths).value());
    REQUIRE(install(recording, layout)); // a second time keeps the first old state

    REQUIRE(uninstall(recording, layout));
    CHECK(reg_as_dword(*reg_read(layout.game_store, L"GameDVR_Enabled").value()) == 1U);
    CHECK_FALSE(reg_read(layout.game_capture, L"AppCaptureEnabled").value());
    CHECK_FALSE(std::filesystem::exists(layout.root));
}

TEST_CASE("the Windows Start menu and search stay off only beside our taskbar", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const auto [id, exe] = GENERATE(std::pair{L"windowsstart", L"\\StartMenuExperienceHost.exe"}, std::pair{L"windowssearch", L"\\SearchHost.exe"});
    const Component &start = *find_component(id), &taskbar = *find_component(L"taskbar");
    const std::wstring key = layout.kept_off_key(start);
    CHECK(key.ends_with(exe));
    CHECK(plan(start, layout).size() == 1);
    CHECK_FALSE(install(start, layout)); // no taskbar of ours: that would leave no Start menu at all
    CHECK_FALSE(is_installed(start, layout));

    REQUIRE(install(taskbar, layout));
    REQUIRE(install(start, layout));
    const auto value = [&key] { return reg_read(key, L"Debugger").value(); };
    REQUIRE(value());
    const std::wstring quiet = *reg_as_string(*value());
    CHECK(quiet.ends_with(L"\\systray.exe"));
    CHECK_FALSE(behind(start, layout));
    REQUIRE(install(start, layout)); // again: the first old state stays

    REQUIRE(uninstall(taskbar, layout)); // Windows' menu comes back with it
    CHECK_FALSE(is_installed(start, layout));
    CHECK_FALSE(value());
    CHECK_FALSE(reg_key_exists(key).value());

    // the task manager's Boost page wrote the same before: removing this component must not bring that back
    REQUIRE(install(taskbar, layout));
    REQUIRE(reg_write(key, L"Debugger", reg_sz(quiet)));
    REQUIRE(install(start, layout));
    REQUIRE(reg_delete_value(key, L"Debugger")); // Boost's "Turn off"
    CHECK(behind(start, layout));
    REQUIRE(install(start, layout));
    CHECK(value());
    REQUIRE(uninstall(start, layout));
    CHECK_FALSE(value());

    // somebody else's debugger is not ours to replace
    REQUIRE(reg_write(key, L"Debugger", reg_sz(L"C:\\tools\\windbg.exe")));
    CHECK_FALSE(install(start, layout));
    CHECK(reg_as_string(*value()) == L"C:\\tools\\windbg.exe");
    CHECK_FALSE(is_installed(start, layout));
    REQUIRE(uninstall(taskbar, layout));
}

TEST_CASE("the search card of earlier versions goes with the first update check", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    CHECK(find_component(L"launcher") == nullptr); // no longer offered
    REQUIRE(find_retired(L"launcher") != nullptr);
    CHECK(find_retired(L"clip") == nullptr);
    const Component& card = *find_retired(L"launcher");
    test::write_text(layout.source / card.exe, "MZ card");
    REQUIRE(install(card, layout)); // as an earlier version did
    REQUIRE(install(*find_component(L"clip"), layout));
    CHECK(is_installed(card, layout));

    refresh_starts(layout);
    CHECK_FALSE(is_installed(card, layout));
    CHECK_FALSE(std::filesystem::exists(layout.root / L"launcher"));
    CHECK_FALSE(reg_key_exists(layout.app_path_key(card)).value());
    CHECK(is_installed(*find_component(L"clip"), layout));
    REQUIRE(uninstall(*find_component(L"clip"), layout));
}

TEST_CASE("files without a program open in the picker, and uninstall gives them back", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const Component& picker = *find_component(L"openwith");
    // somebody pointed one of the dead links elsewhere already
    const std::wstring link = layout.classes + LR"(\ms-gamebar\shell\open\command)";
    REQUIRE(reg_write(link, L"", reg_sz(L"systray.exe")));
    const std::vector<Layout::ClassValue> values = layout.open_with_values(picker, true);
    CHECK(values.size() == 14);
    CHECK(layout.open_with_values(picker, false).size() == 8);
    CHECK(plan(picker, layout).size() == 3 + values.size());

    REQUIRE(install(picker, layout));
    const std::wstring command = L"\"" + layout.target(picker).native() + L"\" \"%1\"";
    for (const Layout::ClassValue& one : values) {
        CHECK(reg_as_string(*reg_read(one.key, one.name).value()) == one.value);
        CHECK((one.name.empty() ? one.value == command : one.value.empty()));
    }
    REQUIRE(install(picker, layout)); // an update keeps the first old state

    REQUIRE(uninstall(picker, layout));
    CHECK(reg_as_string(*reg_read(link, L"").value()) == L"systray.exe");
    CHECK_FALSE(reg_read(layout.classes + L"\\ms-gamebar", L"URL Protocol").value());
    CHECK_FALSE(reg_key_exists(layout.classes + L"\\ms-gamingoverlay").value());
    CHECK_FALSE(reg_key_exists(layout.classes + L"\\Unknown").value());
    CHECK_FALSE(reg_key_exists(layout.classes + L"\\Undecided").value());
    CHECK_FALSE(std::filesystem::exists(layout.root));
}

TEST_CASE("the volume bar starts at sign-in, and with the installer", "[install][system]") {
    const Sandbox box;
    const Component& bar = *find_component(L"volume");
    const auto steps = plan(bar, box.layout);
    CHECK(steps.back().find(Layout::kVolumeTask) != std::wstring::npos);
    CHECK(starts_with(bar) == std::optional<std::wstring_view>(L""));
    for (const Component* c : {&bar, find_component(L"openwith")}) {
        CHECK(group_of(*c) == Group::replacements);
        CHECK(full(*c));
        CHECK_FALSE(recommended(*c));
    }
    REQUIRE(install(bar, box.layout));
    REQUIRE(uninstall(bar, box.layout));
    CHECK_FALSE(std::filesystem::exists(box.layout.root));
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

TEST_CASE("a program that runs is replaced beside itself", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const Component& shell = *find_component(L"shell");
    // a copy of a real program, started and held before its first instruction: Windows holds its file
    wchar_t system[MAX_PATH] = {};
    REQUIRE(GetSystemDirectoryW(system, MAX_PATH) != 0);
    std::filesystem::copy_file(std::filesystem::path(system) / L"where.exe", layout.source / shell.exe, std::filesystem::copy_options::overwrite_existing);
    REQUIRE(install(shell, layout));
    const std::filesystem::path target = layout.target(shell);
    const std::wstring brief = shell_command(target); // as Windows starts it: "WINCPP~1.EXE" where short names exist
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information running;
    REQUIRE(CreateProcessW(brief.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, system, &startup, &running));
    const auto end = wil::scope_exit([&] {
        TerminateProcess(running.hProcess, 1);
        WaitForSingleObject(running.hProcess, 5000);
    });
    bool listed = false;
    for (const ProcessInfo& process : list_processes()) {
        listed = listed || (process.pid == running.dwProcessId && process.exe == shell.exe);
    }
    CHECK(listed); // by its whole name

    test::write_text(layout.source / shell.exe, "MZ v2");
    REQUIRE(install(shell, layout));
    CHECK(test::read_text(target) == "MZ v2");
    CHECK(std::filesystem::exists(target.native() + L".old")); // the running one
    test::write_text(layout.source / shell.exe, "MZ v3");
    REQUIRE(install(shell, layout));
    CHECK(test::read_text(target) == "MZ v3");

    TerminateProcess(running.hProcess, 1);
    WaitForSingleObject(running.hProcess, 5000);
    REQUIRE(uninstall(shell, layout));
    CHECK_FALSE(std::filesystem::exists(layout.root)); // the old file went too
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

TEST_CASE("uninstalling the task manager first puts back what its Boost page changed", "[install][system]") {
    Sandbox f;
    const Component* taskmgr = find_component(L"taskmgr");
    REQUIRE(taskmgr);
    REQUIRE(install(*taskmgr, f.layout));

    const std::wstring blocked = f.key.path + LR"(\Image File Execution Options\Widgets.exe)";
    {
        auto journal = journal::Journal::open(f.layout.root / L"journal" / L"boost-shell.journal");
        REQUIRE(journal);
        REQUIRE(journal.value().set_reg(blocked, L"Debugger", reg_sz(LR"(C:\Windows\System32\systray.exe)")));
    }
    test::write_text(f.layout.root / L"journal" / L"boost-profile.txt", "wincpp-profile 1\ngame\n");
    CHECK(reg_read(blocked, L"Debugger").value());

    REQUIRE(uninstall(*taskmgr, f.layout));
    CHECK_FALSE(reg_key_exists(blocked).value());
    CHECK_FALSE(std::filesystem::exists(f.layout.root));
}

namespace {

/// Every key and value under `key`, one line each.
void picture(const std::wstring& key, std::vector<std::wstring>& out) {
    out.push_back(key);
    for (const std::wstring& name : reg_value_names(key).value()) {
        const RegValue value = *reg_read(key, name).value();
        std::wstring line = key + L"|" + name + L"|" + std::to_wstring(value.type) + L"|";
        for (const std::uint8_t byte : value.data) {
            line += std::to_wstring(byte) + L",";
        }
        out.push_back(std::move(line));
    }
    for (const std::wstring& sub : reg_subkeys(key).value()) {
        picture(key + L"\\" + sub, out);
    }
}

std::vector<std::wstring> picture(const std::wstring& key) {
    std::vector<std::wstring> out;
    picture(key, out);
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

TEST_CASE("everything installed and switched, then WinCpp removed: Windows is as it was", "[install][system]") {
    Sandbox f;
    const Layout& layout = f.layout;
    // a PC with settings of its own in some of the places
    REQUIRE(reg_write(layout.winlogon_key, L"Shell", reg_sz(L"explorer.exe")));
    REQUIRE(reg_write(layout.game_store, L"GameDVR_Enabled", reg_dword(1)));
    REQUIRE(reg_write(layout.task_manager_key(), L"Debugger", reg_sz(L"C:\\tools\\procexp.exe")));
    REQUIRE(reg_write(layout.classes + LR"(\Folder\shell\open\command)", L"", reg_sz(L"\"C:\\other\\files.exe\" \"%1\"")));
    REQUIRE(reg_write(layout.user_run, L"Steam", reg_sz(L"steam.exe -silent")));
    REQUIRE(reg_write(layout.blocked_menu, L"{11111111-1111-1111-1111-111111111111}", reg_sz(L"")));
    const std::vector<std::wstring> before = picture(f.key.path);

    const std::span<const Component> all = components();
    std::vector<Mark> marks(all.size());
    for (Mark& mark : marks) {
        mark.ticked = true;
    }
    for (const Component* c : choose(marks).install) {
        INFO(to_utf8(c->id));
        REQUIRE(install(*c, layout));
    }
    // and what the programs change while they are used
    const std::filesystem::path journals = layout.root / L"journal";
    const auto change = [&](const wchar_t* file, const wchar_t* key) {
        auto journal = journal::Journal::open(journals / file);
        REQUIRE(journal);
        REQUIRE(journal.value().set_reg(f.key.path + key, L"Value", reg_dword(4)));
    };
    change(L"tweaks-base.journal", LR"(\Policies)");
    change(L"boost-shell.journal", LR"(\Exe Options\Widgets.exe)");
    test::write_text(journals / L"boost-profile.txt", "wincpp-profile 1\ngame\nsvc WinCppNoSuchService\n");
    test::write_text(layout.root / L"version.txt", "v0.2.6");
    std::filesystem::create_directories(layout.root / L"launcher"); // the empty folder of an older version
    REQUIRE(reg_write(layout.blocked_menu, L"{22222222-2222-2222-2222-222222222222}", reg_sz(L"WinCpp")));
    REQUIRE(reg_write(layout.user_run, L"WinCppNightLight", reg_sz(L"\"" + layout.target(*find_component(L"settings")).native() + L"\" --nightlight")));
    REQUIRE(reg_write(layout.classes + LR"(\WinCpp.open.abc\shell\open\command)", L"", reg_sz(L"\"" + layout.target(*find_component(L"notepad")).native() + L"\" \"%1\"")));
    REQUIRE(reg_write(layout.classes + LR"(\.abc)", L"", reg_sz(L"WinCpp.open.abc")));

    for (Mark& mark : marks) {
        mark = {true, false, false};
    }
    const Choice choice = choose(marks);
    REQUIRE(choice.remove.size() == all.size());
    CHECK(choice.remove[0]->id == L"windowssearch"); // Explorer comes back to a Windows whose Start menu may run
    CHECK(choice.remove[1]->id == L"windowsstart");
    for (const Component* c : choice.remove) {
        INFO(to_utf8(c->id));
        REQUIRE(uninstall(*c, layout));
    }
    CHECK(picture(f.key.path) == before);
    CHECK_FALSE(std::filesystem::exists(layout.root));
    CHECK_FALSE(std::filesystem::exists(layout.start_menu / L"WinCpp"));
}

TEST_CASE("the last component takes along what debloat and Boost changed without being installed", "[install][system]") {
    Sandbox f;
    const std::wstring tweak = f.key.path + LR"(\Policies )";
    REQUIRE(install(du(), f.layout));
    REQUIRE(install(*find_component(L"calc"), f.layout));
    for (const wchar_t* file : {L"tweaks-base.journal", L"boost-shell.journal"}) {
        auto journal = journal::Journal::open(f.layout.root / L"journal" / file);
        REQUIRE(journal);
        REQUIRE(journal.value().set_reg(tweak + file, L"Value", reg_dword(0)));
    }
    REQUIRE(uninstall(du(), f.layout));
    CHECK(reg_key_exists(tweak + L"tweaks-base.journal").value()); // WinCpp is still there: so are the switches
    REQUIRE(uninstall(*find_component(L"calc"), f.layout));
    CHECK_FALSE(reg_key_exists(tweak + L"tweaks-base.journal").value());
    CHECK_FALSE(reg_key_exists(tweak + L"boost-shell.journal").value());
    CHECK_FALSE(std::filesystem::exists(f.layout.root));
}

TEST_CASE("a choice of another program for a kind of file stays after uninstall", "[install][system]") {
    Sandbox f;
    const Component& notepad = *find_component(L"notepad");
    REQUIRE(install(notepad, f.layout));
    const std::wstring key = f.layout.classes + LR"(\WinCpp.open.xyz\shell\open\command)";
    REQUIRE(reg_write(key, L"", reg_sz(L"\"C:\\other\\editor.exe\" \"%1\"")));
    REQUIRE(reg_write(f.layout.classes + LR"(\.xyz)", L"", reg_sz(L"WinCpp.open.xyz")));
    REQUIRE(uninstall(notepad, f.layout));
    CHECK(reg_read(key, L"").value());
    CHECK(reg_read(f.layout.classes + LR"(\.xyz)", L"").value());
}

TEST_CASE("the task manager takes Windows' place and gives it back", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const Component& tm = *find_component(L"taskmgr");
    CHECK_FALSE(layout.live); // a test never ends running programs
    CHECK(plan(tm, layout).size() == 6);

    REQUIRE(install(tm, layout));
    // Start finds it by its shortcut; a program without a window has none
    REQUIRE(layout.shortcut(tm));
    CHECK(layout.shortcut(tm)->filename() == L"Task Manager.lnk");
    CHECK(std::filesystem::file_size(*layout.shortcut(tm)) > 0);
    CHECK_FALSE(layout.shortcut(du()));
    // quoted: the path has a space, and Windows puts taskmgr.exe's own path behind it
    CHECK(reg_as_string(*reg_read(layout.task_manager_key(), L"Debugger").value()) == L"\"" + layout.target(tm).native() + L"\"");
    REQUIRE(install(tm, layout)); // an update
    REQUIRE(uninstall(tm, layout));
    CHECK_FALSE(reg_key_exists(layout.exe_options).value()); // no trace
    CHECK_FALSE(std::filesystem::exists(layout.root));
    CHECK_FALSE(std::filesystem::exists(layout.start_menu / L"WinCpp"));

    // no other component touches that key
    REQUIRE(install(du(), layout));
    CHECK_FALSE(reg_key_exists(layout.exe_options).value());
    REQUIRE(uninstall(du(), layout));
}

TEST_CASE("the file manager opens the folders other programs ask for, and gives them back", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const Component& files = *find_component(L"files");
    const std::vector<Layout::FolderCommand> keys = layout.folder_commands(files);
    REQUIRE(keys.size() == 5);
    // another file manager had the drives; folders were Explorer's, with nothing written for the user
    const std::wstring other = L"\"C:\\Tools\\other.exe\" \"%1\"";
    REQUIRE(reg_write(keys[2].key, L"", reg_sz(other)));

    CHECK(behind(files, layout));
    REQUIRE(install(files, layout));
    CHECK_FALSE(behind(files, layout));
    const std::wstring program = L"\"" + layout.target(files).native() + L"\"";
    for (const auto& [key, command] : keys) {
        CHECK(command == (key.ends_with(LR"(\opennewwindow\command)") ? program : program + L" \"%1\"")); // a new window has no folder
        CHECK(reg_as_string(*reg_read(key, L"").value()) == command);
        CHECK(reg_as_string(*reg_read(key, L"DelegateExecute").value()) == std::wstring()); // there, and empty
    }
    REQUIRE(install(files, layout)); // an update must not forget whose command it was
    REQUIRE(uninstall(files, layout));
    CHECK_FALSE(reg_key_exists(layout.classes + L"\\Directory").value()); // no trace
    CHECK_FALSE(reg_key_exists(layout.classes + L"\\Folder").value());
    CHECK_FALSE(reg_key_exists(layout.classes + L"\\CLSID").value());
    CHECK(reg_as_string(*reg_read(keys[2].key, L"").value()) == other);
    CHECK_FALSE(reg_read(keys[2].key, L"DelegateExecute").value().has_value());
}

TEST_CASE("a shortcut is made on a thread that has COM in the other mode", "[install][system]") {
    // the installer's window installs on a worker that opened COM for the restore point
    const Sandbox box;
    const Component& tm = *find_component(L"taskmgr");
    bool installed = false;
    std::thread([&] {
        const HRESULT opened = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        installed = static_cast<bool>(install(tm, box.layout));
        if (SUCCEEDED(opened)) {
            CoUninitialize();
        }
    }).join();
    CHECK(installed);
    CHECK(std::filesystem::file_size(*box.layout.shortcut(tm)) > 0);
    REQUIRE(uninstall(tm, box.layout));
}

TEST_CASE("another replacement of Task Manager comes back on uninstall", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const Component& tm = *find_component(L"taskmgr");
    const std::wstring other = L"\"C:\\Tools\\procexp64.exe\"";
    REQUIRE(reg_write(layout.task_manager_key(), L"Debugger", reg_sz(other)));
    REQUIRE(reg_write(layout.task_manager_key(), L"Other", reg_sz(L"kept")));

    REQUIRE(install(tm, layout));
    CHECK(reg_as_string(*reg_read(layout.task_manager_key(), L"Debugger").value()) != other);
    REQUIRE(install(tm, layout)); // an update must not forget whose value it was
    REQUIRE(uninstall(tm, layout));
    CHECK(reg_as_string(*reg_read(layout.task_manager_key(), L"Debugger").value()) == other);
    CHECK(reg_as_string(*reg_read(layout.task_manager_key(), L"Other").value()) == L"kept");
}

TEST_CASE("uninstalling settings gives back the menu entries it switched off, and only those", "[install][system]") {
    const Sandbox box;
    const Layout& layout = box.layout;
    const Component& settings = *find_component(L"settings");
    REQUIRE(install(settings, layout));
    const std::wstring ours = L"{11111111-1111-1111-1111-111111111111}", theirs = L"{22222222-2222-2222-2222-222222222222}";
    REQUIRE(reg_write(layout.blocked_menu, ours, reg_sz(L"WinCpp")));
    REQUIRE(reg_write(layout.blocked_menu, theirs, reg_sz(L"")));
    REQUIRE(reg_write(layout.blocked_menu, L"number", reg_dword(1)));
    CHECK(reg_value_names(layout.blocked_menu).value().size() == 3);

    REQUIRE(uninstall(settings, layout));
    CHECK_FALSE(reg_read(layout.blocked_menu, ours).value().has_value());
    CHECK(reg_read(layout.blocked_menu, theirs).value().has_value()); // the user's own block stays
    CHECK(reg_read(layout.blocked_menu, L"number").value().has_value());
    REQUIRE(reg_delete_tree(layout.blocked_menu));
}

TEST_CASE("the programs that wait in the background are started by a task, and an older version's start-up entry goes", "[install][system]") {
    Sandbox box;
    const std::wstring run = box.layout.run_key;
    struct One {
        std::wstring_view id;
        const wchar_t* old_value;
        const wchar_t* task;
        std::wstring_view options;
    };
    const One all[] = {{L"clip", Layout::kClipRun, Layout::kClipTask, L""}, {L"snap", Layout::kSnapRun, Layout::kSnapTask, L""},
        {L"switch", Layout::kSwitchRun, Layout::kSwitchTask, L""}, {L"taskbar", Layout::kTaskbarRun, Layout::kTaskbarTask, L" --replace"}};
    for (const One& one : all) {
        const Component& c = *find_component(one.id);
        // what versions up to 0.2.1 wrote
        REQUIRE(reg_write(run, one.old_value, reg_sz(L"\"" + box.layout.target(c).native() + L"\"" + std::wstring(one.options))));
        REQUIRE(install(c, box.layout));
        CHECK(!reg_read(run, one.old_value).value());
        const auto steps = plan(c, box.layout);
        CHECK(std::any_of(steps.begin(), steps.end(), [&](const std::wstring& step) { return step.find(one.task) != std::wstring::npos; }));
        CHECK(std::none_of(steps.begin(), steps.end(), [&](const std::wstring& step) { return step.find(one.old_value) != std::wstring::npos; }));
    }
    // nothing of ours stands in the list of startup programs, and the task is made on the real system only
    REQUIRE(install(*find_component(L"panel"), box.layout));
    REQUIRE(install(*find_component(L"snip"), box.layout));
    CHECK(reg_value_names(run).value().empty());
    for (const std::wstring_view id : {L"clip", L"snap", L"switch", L"taskbar", L"panel", L"snip"}) {
        REQUIRE(uninstall(*find_component(id), box.layout));
    }
    CHECK(reg_value_names(run).value().empty());
}

TEST_CASE("another program's start-up entry under one of our names is left alone", "[install][system]") {
    Sandbox box;
    const Component& clip = *find_component(L"clip");
    REQUIRE(reg_write(box.layout.run_key, Layout::kClipRun, reg_sz(L"C:\\other.exe")));
    REQUIRE(install(clip, box.layout));
    CHECK(reg_as_string(*reg_read(box.layout.run_key, Layout::kClipRun).value()) == L"C:\\other.exe");
    REQUIRE(uninstall(clip, box.layout));
    CHECK(reg_as_string(*reg_read(box.layout.run_key, Layout::kClipRun).value()) == L"C:\\other.exe");
    REQUIRE(reg_delete_value(box.layout.run_key, Layout::kClipRun));
}

TEST_CASE("the plan names the task of the index server and the tasks of the programs that wait", "[install]") {
    Sandbox box;
    const auto search = plan(*find_component(L"search"), box.layout);
    CHECK(search.size() == 4);
    CHECK(search.back().find(L"\\WinCpp\\Search index") != std::wstring::npos);
    const auto clip = plan(*find_component(L"clip"), box.layout);
    CHECK(clip.size() == 4);
    CHECK(clip[3].find(Layout::kClipTask) != std::wstring::npos);
    // in a test layout the task is not made: installing search changes files and its own key only
    REQUIRE(install(*find_component(L"search"), box.layout));
    REQUIRE(uninstall(*find_component(L"search"), box.layout));
}

TEST_CASE("a per-user key is aimed at a named user's registry", "[registry]") {
    CHECK(user_key(LR"(HKCU\Software\X)", L"S-1-5-21-1-2-3-1001") == LR"(HKU\S-1-5-21-1-2-3-1001\Software\X)");
    CHECK(user_key(L"hkey_current_user", L"S-1-5-18") == LR"(HKU\S-1-5-18)");
    CHECK(user_key(LR"(HKCU\Software\X)", L"") == LR"(HKCU\Software\X)");
    CHECK(user_key(LR"(HKLM\Software\X)", L"S-1-5-18") == LR"(HKLM\Software\X)");
    CHECK(user_key(LR"(HKCUX\Software)", L"S-1-5-18") == LR"(HKCUX\Software)");
    CHECK(desktop_user_sid().empty()); // the tests run as the user at the desktop, or with no desktop at all
    CHECK(current_user_sid().starts_with(L"S-1-5-"));
}

TEST_CASE("a key's values and subkeys are listed; a missing key has none", "[registry][system]") {
    const Sandbox box;
    const std::wstring key = box.layout.app_paths + L"\\Listing";
    CHECK(reg_value_names(key).value().empty());
    CHECK(reg_subkeys(key).value().empty());
    REQUIRE(reg_write(key, L"one", reg_dword(1)));
    REQUIRE(reg_write(key, L"", reg_sz(L"default")));
    REQUIRE(reg_write(key + L"\\Child", L"x", reg_dword(1)));
    CHECK(reg_value_names(key).value().size() == 2);
    CHECK(reg_subkeys(key).value() == std::vector<std::wstring>{L"Child"});
    CHECK_FALSE(reg_value_names(L"HKXX\\nowhere"));
    REQUIRE(reg_delete_tree(key));
}

TEST_CASE("the shell component names itself as the shell Windows starts, and uninstall names the old one again", "[install]") {
    Sandbox box;
    const Component& shell = *find_component(L"shell");
    const std::wstring winlogon = box.layout.winlogon_key;
    REQUIRE(reg_write(winlogon, L"Shell", reg_sz(L"explorer.exe")));
    REQUIRE(reg_write(box.layout.run_key, Layout::kShellRun, reg_sz(L"\"" + box.layout.target(shell).native() + L"\""))); // of a version up to 0.2.1
    REQUIRE(install(shell, box.layout));
    const auto named = reg_read(winlogon, L"Shell");
    REQUIRE(named);
    REQUIRE(named.value());
    const std::wstring value = *reg_as_string(*named.value());
    CHECK(value == shell_command(box.layout.target(shell)));
    CHECK(value.front() != L'"'); // Windows takes the value as it stands
    std::error_code ec;
    CHECK(std::filesystem::equivalent(value, box.layout.target(shell), ec)); // short or long, it is that file
    CHECK(reg_value_names(box.layout.run_key).value().empty());
    const auto steps = plan(shell, box.layout);
    CHECK(std::any_of(steps.begin(), steps.end(), [](const std::wstring& step) { return step.find(L"Winlogon\\Shell") != std::wstring::npos; }));

    // an update swaps files only: the new installer brings an older install's entries up to date, and leaves
    // current ones alone
    const std::wstring old_start = L"\"" + box.layout.target(shell).native() + L"\"";
    REQUIRE(reg_write(winlogon, L"Shell", reg_sz(L"explorer.exe")));
    REQUIRE(reg_write(box.layout.run_key, Layout::kShellRun, reg_sz(old_start)));
    refresh_starts(box.layout);
    CHECK(*reg_as_string(*reg_read(winlogon, L"Shell").value()) == value);
    CHECK(reg_read(box.layout.run_key, Layout::kShellRun).value()); // still what starts it in this session
    refresh_starts(box.layout);
    CHECK(*reg_as_string(*reg_read(winlogon, L"Shell").value()) == value);
    CHECK(!reg_read(box.layout.run_key, Layout::kShellRun).value()); // a sign-in later it goes

    REQUIRE(uninstall(shell, box.layout));
    CHECK(*reg_as_string(*reg_read(winlogon, L"Shell").value()) == L"explorer.exe");
    refresh_starts(box.layout); // not installed: nothing is written
    CHECK(*reg_as_string(*reg_read(winlogon, L"Shell").value()) == L"explorer.exe");
    REQUIRE(reg_delete_value(winlogon, L"Shell"));
}

TEST_CASE("unpacking a carried program that is not there is an error, not a silent miss", "[install]") {
    const test::TempDir dir;
    const installer::Embedded table[] = {{L"wincpp-calc.exe", 100}};
    const std::wstring_view unknown[] = {L"wincpp-nothing.exe"};
    const auto missing = installer::unpack(table, unknown, dir.path / L"payload");
    REQUIRE(!missing);
    CHECK(missing.error().message.find(L"wincpp-nothing.exe") != std::wstring::npos);
    CHECK(std::filesystem::is_directory(dir.path / L"payload"));
    // the test program carries nothing: the name is known, its resource is not
    const std::wstring_view known[] = {L"wincpp-calc.exe"};
    CHECK(!installer::unpack(table, known, dir.path / L"payload"));
    CHECK(!std::filesystem::exists(dir.path / L"payload" / L"wincpp-calc.exe"));
    CHECK(installer::unpack(table, std::span<const std::wstring_view>(), dir.path / L"payload"));
}

TEST_CASE("the installer's window: groups, ticks and what Apply does", "[install]") {
    const std::span<const Component> all = components();
    const auto at = [all](std::wstring_view id) { return static_cast<std::size_t>(find_component(id) - all.data()); };
    CHECK(group_of(*find_component(L"shell")) == Group::shell);
    CHECK(group_of(*find_component(L"taskmgr")) == Group::replacements);
    CHECK(group_of(*find_component(L"calc")) == Group::programs);
    CHECK(group_of(*find_component(L"purge")) == Group::cleanup);
    for (const Component& c : all) { // what is recommended replaces and removes nothing
        CHECK((!recommended(c) || group_of(c) == Group::programs || c.id == L"settings"));
    }

    CHECK(full(*find_component(L"shell"))); // everything but what takes things away for good
    CHECK(!full(*find_component(L"purge")));
    CHECK(!full(*find_component(L"debloat")));
    CHECK(group_of(*find_component(L"gamerecording")) == Group::cleanup);
    CHECK(!full(*find_component(L"gamerecording")));
    CHECK(starts_with(*find_component(L"taskbar")) == std::optional<std::wstring_view>(L"--replace")); // as its Run value
    CHECK(starts_with(*find_component(L"shell")) == std::optional<std::wstring_view>(L""));
    CHECK(!starts_with(*find_component(L"calc")));

    std::vector<Mark> marks(all.size());
    CHECK(choose(marks).install.empty());
    CHECK(choose(marks).remove.empty());

    tick(marks, at(L"shell"), true); // the shell brings what it needs
    CHECK(marks[at(L"taskbar")].ticked);
    CHECK(marks[at(L"desktop")].ticked);
    Choice choice = choose(marks);
    REQUIRE(choice.install.size() == 3);
    CHECK(choice.install[0]->id == L"taskbar"); // in install order
    CHECK(choice.install[2]->id == L"shell");
    tick(marks, at(L"desktop"), false); // and goes when one of them goes
    CHECK(!marks[at(L"shell")].ticked);
    CHECK(marks[at(L"taskbar")].ticked);

    marks.assign(all.size(), Mark{});
    tick(marks, at(L"windowsstart"), true); // Windows' Start menu goes only where ours comes
    CHECK(marks[at(L"taskbar")].ticked);
    tick(marks, at(L"windowssearch"), true);
    tick(marks, at(L"taskbar"), false);
    CHECK(!marks[at(L"windowsstart")].ticked);
    CHECK(!marks[at(L"windowssearch")].ticked);
    CHECK(full(*find_component(L"windowsstart")));

    marks.assign(all.size(), Mark{});
    marks[at(L"du")] = {true, false, true}; // installed and ticked: left alone
    marks[at(L"calc")] = {true, true, true}; // installed from another file: installed again
    marks[at(L"taskbar")] = {true, false, false}; // installed, tick taken away: removed
    marks[at(L"shell")] = {true, false, false};
    choice = choose(marks);
    REQUIRE(choice.install.size() == 1);
    CHECK(choice.install[0]->id == L"calc");
    REQUIRE(choice.remove.size() == 2);
    CHECK(choice.remove[0]->id == L"shell"); // last installed first
    CHECK(choice.remove[1]->id == L"taskbar");
    tick(marks, all.size(), true); // no such component: nothing happens
}
