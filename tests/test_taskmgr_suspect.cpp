#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

#include "perf.h"
#include "procs.h"
#include "suspect.h"
#include "usage.h"

using namespace wincpp::taskmgr;

namespace {

Facts facts(std::wstring_view name, std::wstring_view path, std::wstring_view parent, bool exists, Signature signature) {
    return {name, path, parent, exists, signature, L"C:\\Windows"};
}

int level(const std::vector<Reason>& reasons) {
    return reasons.empty() ? 0 : reasons.front().level;
}

bool has(const std::vector<Reason>& reasons, Reason::Kind kind) {
    for (const Reason& reason : reasons) {
        if (reason.kind == kind) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("ordinary programs are not pointed at", "[taskmgr]") {
    CHECK(assess(facts(L"chrome.exe", L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe", L"explorer.exe", true, Signature::good)).empty());
    CHECK(assess(facts(L"svchost.exe", L"C:\\Windows\\System32\\svchost.exe", L"services.exe", true, Signature::unknown)).empty());
    // Windows' own files are signed through a catalogue: no signature in the file says nothing
    CHECK(assess(facts(L"notepad.exe", L"C:\\Windows\\notepad.exe", L"", true, Signature::none)).empty());
    CHECK(assess(facts(L"WidgetService.exe", L"C:\\Program Files\\WindowsApps\\Microsoft.Widgets_1.0\\WidgetService.exe", L"", true, Signature::none)).empty()); // a Store app
    // a process whose file Windows does not tell, and whose parent is gone
    CHECK(assess(facts(L"System", L"", L"", true, Signature::unknown)).empty());
}

TEST_CASE("a program with a Windows process's name outside Windows is grave", "[taskmgr]") {
    const auto found = assess(facts(L"svchost.exe", L"C:\\Users\\me\\AppData\\Local\\Temp\\svchost.exe", L"services.exe", true, Signature::none));
    CHECK(level(found) == 3);
    CHECK(has(found, Reason::Kind::fake_system));
    CHECK(has(found, Reason::Kind::risky_folder));
    CHECK(has(found, Reason::Kind::unsigned_risky));
    CHECK(found.front().kind == Reason::Kind::fake_system); // the gravest first
    // a folder whose name only starts like the Windows folder is not it
    CHECK(has(assess(facts(L"SVCHOST.EXE", L"C:\\Windows2\\svchost.exe", L"services.exe", true, Signature::good)), Reason::Kind::fake_system));
    CHECK(assess(facts(L"svchost.exe", L"c:/windows/system32/svchost.exe", L"Services.exe", true, Signature::good)).empty());
}

TEST_CASE("a wrong parent and a deleted file are grave", "[taskmgr]") {
    const auto svchost = assess(facts(L"svchost.exe", L"C:\\Windows\\System32\\svchost.exe", L"cmd.exe", true, Signature::unknown));
    REQUIRE(svchost.size() == 1);
    CHECK(svchost[0] == Reason{Reason::Kind::wrong_parent, Reason::Folder::none, 3, {L"svchost.exe", L"services.exe", L"cmd.exe"}});
    CHECK(level(assess(facts(L"lsass.exe", L"C:\\Windows\\System32\\lsass.exe", L"services.exe", true, Signature::unknown))) == 3);
    CHECK(assess(facts(L"lsass.exe", L"C:\\Windows\\System32\\lsass.exe", L"", true, Signature::unknown)).empty()); // parent unknown: no claim
    const auto gone = assess(facts(L"a.exe", L"C:\\Tools\\a.exe", L"", false, Signature::good));
    CHECK(level(gone) == 3);
    CHECK(has(gone, Reason::Kind::file_gone));
}

TEST_CASE("folders and signatures give the lower levels", "[taskmgr]") {
    const auto downloads = assess(facts(L"x.exe", L"C:\\Users\\me\\Downloads\\x.exe", L"", true, Signature::good));
    REQUIRE(downloads.size() == 1);
    CHECK(downloads[0].level == 2);
    CHECK(downloads[0].folder == Reason::Folder::downloads);
    CHECK(level(assess(facts(L"x.exe", L"C:\\Users\\me\\Downloads\\x.exe", L"", true, Signature::none))) == 2);
    CHECK(assess(facts(L"x.exe", L"C:\\Users\\Public\\x.exe", L"", true, Signature::good))[0].folder == Reason::Folder::shared);
    CHECK(assess(facts(L"x.exe", L"D:\\$Recycle.Bin\\S-1\\x.exe", L"", true, Signature::good))[0].folder == Reason::Folder::recycle_bin);
    const auto tool = assess(facts(L"tool.exe", L"C:\\Tools\\tool.exe", L"", true, Signature::none));
    REQUIRE(tool.size() == 1);
    CHECK(tool[0].kind == Reason::Kind::unsigned_file);
    CHECK(tool[0].level == 1);
    CHECK(level(assess(facts(L"tool.exe", L"C:\\Tools\\tool.exe", L"", true, Signature::bad))) == 2);
    CHECK(assess(facts(L"tool.exe", L"C:\\Tools\\tool.exe", L"", true, Signature::unknown)).empty()); // still being checked
}

TEST_CASE("a long path is shown by its end", "[taskmgr]") {
    CHECK(short_path(L"C:\\a.exe") == L"C:\\a.exe");
    const std::wstring path = L"C:\\" + std::wstring(100, L'x') + L"\\tool.exe";
    const std::wstring cut = short_path(path);
    CHECK(cut.size() == 69);
    CHECK(cut.front() == L'\x2026');
    CHECK(cut.ends_with(L"\\tool.exe"));
}

TEST_CASE("letters typed on the list change the search", "[taskmgr]") {
    CHECK(typed(L"", L'f') == std::wstring(L"f"));
    CHECK(typed(L"fi", L'r') == std::wstring(L"fir"));
    CHECK(typed(L"fir", 0x08) == std::wstring(L"fi"));
    CHECK(!typed(L"", 0x08)); // nothing left to take away
    CHECK(typed(L"fir", 0x1B) == std::wstring());
    CHECK(!typed(L"", 0x1B)); // already empty
    CHECK(!typed(L"fir", L'\t'));
    CHECK(!typed(L"fir", L'\r'));
    CHECK(typed(L"\x444\x430\x439", 0x08) == std::wstring(L"\x444\x430"));
    CHECK(typed(L"a\xD83D\xDE00", 0x08) == std::wstring(L"a")); // a character of two units goes whole

    CHECK(key_char('F', false) == L'f');
    CHECK(key_char('F', true) == L'F');
    CHECK(key_char('7', false) == L'7');
    CHECK(key_char(0x20, false) == L' ');
    CHECK(key_char(0x08, false) == wchar_t(0x08));
    CHECK(key_char(0x1B, false) == wchar_t(0x1B));
    CHECK(!key_char(0x09, false)); // Tab
    CHECK(!key_char(0x0D, false)); // Enter
    CHECK(!key_char(0x25, false)); // Left
    CHECK(!key_char(0x70, false)); // F1
}

TEST_CASE("a user's row opens to its processes", "[taskmgr]") {
    std::vector<Proc> procs(4);
    procs[0].pid = 1, procs[0].name = L"a.exe", procs[0].user = L"PC\\Ann", procs[0].cpu = 10;
    procs[1].pid = 2, procs[1].name = L"b.exe", procs[1].user = L"pc\\ann", procs[1].description = L"Bee", procs[1].cpu = 30;
    procs[2].pid = 3, procs[2].name = L"lsass.exe";
    procs[3].pid = 4, procs[3].name = L"c.exe", procs[3].user = L"PC\\Bob";
    const auto ann = user_process_rows(procs, L"user:pc\\ann", L"SYSTEM", L'.');
    REQUIRE(ann.size() == 2);
    CHECK(ann[0].key == L"userproc:1");
    CHECK(ann[0].cells[0] == L"        a");
    CHECK(ann[1].cells[0] == L"        Bee");
    CHECK(ann[0].cells.size() == columns(Page::users).size());
    CHECK(ann[0].sort.size() == columns(Page::users).size());
    CHECK(ann[1].pids == std::vector<std::uint32_t>{2});
    CHECK(is_user_process(ann[0]));
    CHECK(user_process_rows(procs, L"user:system", L"SYSTEM", L'.').size() == 1); // those Windows names no account for
    CHECK(user_process_rows(procs, L"user:nobody", L"SYSTEM", L'.').empty());

    std::vector<Row> rows = user_rows(procs, L"SYSTEM", L'.');
    CHECK(!is_user_process(rows[0]));
    const std::vector<std::wstring> open{L"user:pc\\ann", L"user:gone"};
    open_rows(rows, open, [&](const Row& user) { return user_process_rows(procs, user.key, L"SYSTEM", L'.'); });
    REQUIRE(rows.size() == 5);
    CHECK(rows[0].key == L"user:pc\\ann");
    CHECK(rows[1].key == L"userproc:1");
    CHECK(rows[2].key == L"userproc:2");
    CHECK(rows[3].key == L"user:pc\\bob");
    CHECK(rows[4].key == L"user:system");
}

TEST_CASE("network events name their process and size", "[taskmgr]") {
    const std::vector<std::uint8_t> data{0x34, 0x12, 0, 0, 0xDC, 0x05, 0, 0, 1, 2, 3, 4};
    CHECK(net_event(10, data) == NetEvent{0x1234, 1500, false});
    CHECK(net_event(11, data) == NetEvent{0x1234, 1500, true});
    CHECK(net_event(59, data) == NetEvent{0x1234, 1500, true});
    CHECK(net_event(42, data) == NetEvent{0x1234, 1500, false});
    CHECK(!net_event(12, data)); // a connection made: no traffic
    CHECK(!net_event(10, std::span<const std::uint8_t>(data.data(), 7)));
    CHECK(!net_event(10, {}));
}

TEST_CASE("the Network column is empty until someone measures", "[taskmgr]") {
    std::vector<Proc> procs(3);
    procs[0].pid = 1, procs[0].name = L"a.exe";
    procs[1].pid = 2, procs[1].name = L"b.exe", procs[1].net = 2.0 * 1'048'576;
    procs[2].pid = 3, procs[2].name = L"b.exe", procs[2].net = 0;
    const auto details = detail_rows(procs, L'.');
    CHECK(details[0].cells[9].empty());
    CHECK(details[1].cells[9] == L"2.0 MB/s");
    const auto rows = process_rows(procs, L'.');
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].cells[5].empty());
    CHECK(rows[1].cells[5] == L"2.0 MB/s");
    CHECK(rows[0].cells.size() == columns(Page::processes).size());
}
