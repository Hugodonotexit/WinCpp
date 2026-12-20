#include <catch2/catch_test_macros.hpp>

#include <wincpp/journal.h>
#include <wincpp/text.h>
#include <wincpp/textblock.h>

#include "helpers.h"

using namespace wincpp;
using namespace wincpp::journal;

namespace {

const std::wstring kKey = LR"(HKLM\SOFTWARE\X)";

Entry round_trip(const Entry& entry) {
    const auto line = to_line(entry);
    REQUIRE(line);
    const auto back = parse_line(*line);
    REQUIRE(back);
    return *back;
}

} // namespace

TEST_CASE("journal records read back the same", "[journal]") {
    const Entry entries[] = {
        RegEntry{kKey, L"Debugger", std::nullopt},
        RegEntry{kKey, L"", reg_sz(L"\"C:\\a|b.exe\" /x")}, // the default value
        RegEntry{kKey, L"Count", reg_dword(26)},
        RegEntry{kKey, L"Blob", RegValue{3, {0x00, 0xFF, 0x10}}}, // REG_BINARY
        RegEntry{kKey, L"Empty", RegValue{1, {}}},
        KeyEntry{kKey},
        SvcEntry{L"WSearch", StartMode::delayed_auto},
        FileEntry{LR"(C:\Program Files\WinCpp\du\wincpp-du.exe)"},
        DirEntry{LR"(C:\Program Files\WinCpp\du)"},
    };
    for (const Entry& entry : entries) {
        CHECK(round_trip(entry) == entry);
    }
}

TEST_CASE("separators and other languages inside a field survive", "[journal]") {
    const Entry entry = RegEntry{L"HKCU\\Software\\Tab\there", L"100%\r\nname \x0444\x0430\x0439\x043B", reg_sz(L"x")};
    const auto line = to_line(entry);
    REQUIRE(line);
    CHECK(line->find('\n') == std::string::npos);
    CHECK(line->find('\r') == std::string::npos);
    CHECK(std::count(line->begin(), line->end(), '\t') == 4);
    CHECK(round_trip(entry) == entry);
}

TEST_CASE("what cannot be restored is not recorded", "[journal]") {
    CHECK_FALSE(to_line(RegEntry{L"", L"V", std::nullopt}));
    CHECK_FALSE(to_line(FileEntry{L""}));
    CHECK_FALSE(to_line(RegEntry{kKey, std::wstring(1, wchar_t(0xD800)), std::nullopt})); // a lone surrogate
}

TEST_CASE("damaged records are rejected", "[journal]") {
    for (const char* line : {"", "garbage", "reg", "reg\tK", "reg\tK\tV", "reg\tK\tV\tx", "reg\tK\tV\t1\tzz", "reg\tK\tV\t1\t123",
                             "reg\tK\tV\t-1\t00", "reg\t\tV\t-", "svc\tS\tboot", "svc\tS", "file", "file\t", "file\ta\tb", "dir\t%zz",
                             "dir\tabc%4", "key\tK\textra", "nope\tK"}) {
        INFO(line);
        CHECK_FALSE(parse_line(line));
    }
}

TEST_CASE("a journal is read in order", "[journal]") {
    const auto none = parse("", L"j");
    REQUIRE(none);
    CHECK(none.value().entries.empty());
    CHECK(none.value().valid_bytes == 0);

    const std::string text = "wincpp-journal\t1\r\nreg\tK\tV\t-\r\nsvc\tS\tauto\n";
    const auto parsed = parse(text, L"j");
    REQUIRE(parsed);
    REQUIRE(parsed.value().entries.size() == 2);
    CHECK(parsed.value().entries[0] == Entry{RegEntry{L"K", L"V", std::nullopt}});
    CHECK(parsed.value().entries[1] == Entry{SvcEntry{L"S", StartMode::automatic}});
    CHECK(parsed.value().valid_bytes == text.size());
}

TEST_CASE("a record cut off by a crash is ignored, a damaged one refuses the journal", "[journal]") {
    set_lang(Lang::en);
    const std::string good = "wincpp-journal\t1\nfile\tC:\\a\n";
    const auto torn = parse(good + "reg\tK\tV\t1\t61", L"j");
    REQUIRE(torn);
    CHECK(torn.value().entries.size() == 1);
    CHECK(torn.value().valid_bytes == good.size());

    const auto bad = parse(good + "garbage\nfile\tC:\\b\n", L"j");
    REQUIRE_FALSE(bad);
    CHECK(bad.error().message == L"j: invalid journal record on line 3");
}

TEST_CASE("a journal of another version or kind is refused", "[journal]") {
    set_lang(Lang::en);
    const auto newer = parse("wincpp-journal\t2\nfile\tC:\\a\n", L"j");
    REQUIRE_FALSE(newer);
    CHECK(newer.error().message == L"j: the journal has format version 2, this WinCpp knows version 1");
    CHECK_FALSE(parse("file\tC:\\a\n", L"j"));
    CHECK_FALSE(parse("reg|K|V|-\n", L"j")); // a WinRust journal
}

TEST_CASE("the same target in any case is the same", "[journal]") {
    CHECK(same_target(RegEntry{kKey, L"Debugger", std::nullopt}, RegEntry{L"hklm\\software\\x", L"DEBUGGER", reg_sz(L"y")}));
    CHECK_FALSE(same_target(RegEntry{kKey, L"Debugger", std::nullopt}, RegEntry{kKey, L"Other", std::nullopt}));
    CHECK_FALSE(same_target(RegEntry{kKey, L"Debugger", std::nullopt}, SvcEntry{L"Debugger", StartMode::automatic}));
    CHECK(same_target(FileEntry{L"C:\\A\\b.exe"}, FileEntry{L"c:\\a\\B.EXE"}));
    CHECK_FALSE(same_target(FileEntry{L"C:\\a"}, DirEntry{L"C:\\a"}));
}

TEST_CASE("undo removes what an install added", "[journal][system]") {
    const test::TempDir dir;
    const test::TempKey key;
    const auto file = dir.path / L"journal" / L"x.journal";
    auto journal = Journal::open(file);
    REQUIRE(journal);

    const std::wstring deep = key.path + LR"(\a\b)";
    REQUIRE(journal.value().set_reg(deep, L"Path", reg_sz(L"C:\\x.exe")));
    REQUIRE(journal.value().set_reg(deep, L"", reg_dword(7)));
    const auto target = dir.path / L"app" / L"bin" / L"x.exe";
    test::write_text(dir.path / L"src.exe", "MZ");
    REQUIRE(journal.value().make_dir(target.parent_path()));
    REQUIRE(journal.value().put_file(dir.path / L"src.exe", target));

    CHECK(reg_as_string(*reg_read(deep, L"Path").value()) == L"C:\\x.exe");
    CHECK(test::read_text(target) == "MZ");
    CHECK(test::read_text(file).starts_with("wincpp-journal\t1\n"));
    const auto entries = journal.value().entries();
    REQUIRE(entries);
    CHECK(entries.value().size() == 7); // 2 keys, 2 values, 2 folders, 1 file

    REQUIRE(journal.value().undo());
    CHECK_FALSE(std::filesystem::exists(dir.path / L"app"));
    CHECK_FALSE(reg_key_exists(key.path + LR"(\a)").value());
    CHECK(reg_key_exists(key.path).value()); // it was there before
    CHECK_FALSE(std::filesystem::exists(file));
    CHECK_FALSE(std::filesystem::exists(file.parent_path())); // the empty journal folder goes too
}

TEST_CASE("undo puts the first original back, however often a value was changed", "[journal][system]") {
    const test::TempDir dir;
    const test::TempKey key;
    const RegValue original{2, reg_sz(L"%SystemRoot%\\old.exe").data}; // REG_EXPAND_SZ
    REQUIRE(reg_write(key.path, L"Shell", original));

    auto journal = Journal::open(dir.path / L"x.journal");
    REQUIRE(journal);
    REQUIRE(journal.value().set_reg(key.path, L"Shell", reg_sz(L"first")));
    REQUIRE(journal.value().set_reg(key.path, L"SHELL", reg_sz(L"second"))); // an update: nothing new is recorded
    CHECK(journal.value().entries().value().size() == 1);
    CHECK(reg_as_string(*reg_read(key.path, L"Shell").value()) == L"second");

    // a journal opened again (the uninstall is another run of the installer) restores the same
    auto later = Journal::open(dir.path / L"x.journal");
    REQUIRE(later);
    REQUIRE(later.value().undo());
    CHECK(*reg_read(key.path, L"Shell").value() == original);
}

TEST_CASE("undo leaves a folder the user put files in, and a file that is gone is no error", "[journal][system]") {
    const test::TempDir dir;
    auto journal = Journal::open(dir.path / L"x.journal");
    REQUIRE(journal);
    test::write_text(dir.path / L"src", "1");
    REQUIRE(journal.value().make_dir(dir.path / L"app"));
    REQUIRE(journal.value().put_file(dir.path / L"src", dir.path / L"app" / L"a"));
    REQUIRE(journal.value().put_file(dir.path / L"src", dir.path / L"app" / L"b"));
    std::filesystem::remove(dir.path / L"app" / L"b");
    test::write_text(dir.path / L"app" / L"notes.txt", "mine");

    REQUIRE(journal.value().undo());
    CHECK_FALSE(std::filesystem::exists(dir.path / L"app" / L"a"));
    CHECK(test::read_text(dir.path / L"app" / L"notes.txt") == "mine");
}

TEST_CASE("recording goes on after a cut-off record, and a damaged journal changes nothing", "[journal][system]") {
    const test::TempDir dir;
    const test::TempKey key;
    const auto file = dir.path / L"x.journal";
    test::write_text(file, "wincpp-journal\t1\nfile\tC:\\gone\nreg\tK\tV\t1\t6");
    auto journal = Journal::open(file);
    REQUIRE(journal);
    REQUIRE(journal.value().set_reg(key.path, L"V", reg_dword(1)));
    CHECK(test::read_text(file).starts_with("wincpp-journal\t1\nfile\tC:\\gone\nreg\tHKCU"));
    CHECK(journal.value().entries().value().size() == 2);

    test::write_text(file, "wincpp-journal\t1\ngarbage\n");
    CHECK_FALSE(Journal::open(file));
    CHECK_FALSE(journal.value().set_reg(key.path, L"W", reg_dword(1)));
    CHECK_FALSE(reg_read(key.path, L"W").value().has_value()); // not recorded, so not written
    CHECK_FALSE(journal.value().undo());
    CHECK(std::filesystem::exists(file)); // kept for a person to look at
}

TEST_CASE("task, exclusion and block records read back the same", "[journal]") {
    const Entry entries[] = {
        TaskEntry{LR"(\Mozilla\Firefox Background Update 30)", true},
        TaskEntry{LR"(\X)", false},
        NewTaskEntry{LR"(\WinCpp\Update apps)"},
        DefenderEntry{defender::Kind::path, LR"(C:\Users\Имя\.cargo)"},
        DefenderEntry{defender::Kind::process, L"cl.exe"},
        BlockEntry{LR"(C:\Windows\System32\drivers\etc\hosts)", L"# >>> a\tb >>>", L"# <<< 100% <<<"},
    };
    for (const Entry& entry : entries) {
        CHECK(round_trip(entry) == entry);
    }
    CHECK(*to_line(Entry{TaskEntry{L"\\X", false}}) == "task\t\\X\toff");
    CHECK(*to_line(Entry{DefenderEntry{defender::Kind::process, L"cl.exe"}}) == "mpx\tproc\tcl.exe");

    CHECK_FALSE(to_line(Entry{TaskEntry{L"", true}}));
    CHECK_FALSE(to_line(Entry{NewTaskEntry{L""}}));
    CHECK_FALSE(to_line(Entry{DefenderEntry{defender::Kind::path, L""}}));
    CHECK_FALSE(to_line(Entry{BlockEntry{L"C:\\hosts", L"", L"end"}}));
    for (const char* bad : {"task\t\\X", "task\t\\X\tmaybe", "task\t\\X\ton\textra", "newtask", "mpx\tfile\tx", "mpx\tpath\t", "mpx\tpath",
                            "block\tC:\\hosts\tbegin", "block\tC:\\hosts\t\tend", "block\tC:\\hosts\ta\tb\tc"}) {
        INFO(bad);
        CHECK_FALSE(parse_line(bad));
    }

    CHECK(same_target(TaskEntry{L"\\A", true}, TaskEntry{L"\\a", false}));
    CHECK_FALSE(same_target(TaskEntry{L"\\A", true}, NewTaskEntry{L"\\A"}));
    CHECK(same_target(DefenderEntry{defender::Kind::path, L"C:\\X"}, DefenderEntry{defender::Kind::path, L"c:\\x"}));
    CHECK_FALSE(same_target(DefenderEntry{defender::Kind::path, L"x"}, DefenderEntry{defender::Kind::process, L"x"}));
}

TEST_CASE("a block added to a file is cut out by undo, and the user's later lines stay", "[journal][system]") {
    const test::TempDir dir;
    const auto file = dir.path / L"journal" / L"x.journal";
    const auto hosts = dir.path / L"hosts";
    test::write_text(hosts, "127.0.0.1 localhost\r\n");
    auto journal = Journal::open(file);
    REQUIRE(journal);

    REQUIRE(journal.value().add_text_block(hosts, "# >>> t >>>", "0.0.0.0 a.example\r\n", "# <<< t <<<"));
    CHECK(test::read_text(hosts) == "127.0.0.1 localhost\r\n\r\n# >>> t >>>\r\n0.0.0.0 a.example\r\n# <<< t <<<\r\n");
    REQUIRE(journal.value().add_text_block(hosts, "# >>> t >>>", "0.0.0.0 b.example\r\n", "# <<< t <<<")); // already there
    CHECK(test::read_text(hosts).find("b.example") == std::string::npos);
    CHECK(journal.value().entries().value().size() == 1);

    test::write_text(hosts, test::read_text(hosts) + "10.0.0.1 nas\r\n");
    REQUIRE(journal.value().undo());
    CHECK(test::read_text(hosts) == "127.0.0.1 localhost\r\n10.0.0.1 nas\r\n");
    CHECK_FALSE(std::filesystem::exists(file));
}

TEST_CASE("undo of a block is content when the file or the block is gone", "[journal][system]") {
    const test::TempDir dir;
    const auto hosts = dir.path / L"hosts";
    auto journal = Journal::open(dir.path / L"journal" / L"x.journal");
    REQUIRE(journal);
    REQUIRE(journal.value().add_text_block(hosts, "# b", "x\r\n", "# e")); // the file did not exist
    CHECK(test::read_text(hosts) == "# b\r\nx\r\n# e\r\n");
    std::filesystem::remove(hosts);
    REQUIRE(journal.value().undo());
    CHECK_FALSE(std::filesystem::exists(hosts));
}

TEST_CASE("a journal without a record is thrown away, one with a record is kept", "[journal][system]") {
    const test::TempDir dir;
    const test::TempKey key;
    const auto file = dir.path / L"journal" / L"x.journal";
    {
        auto journal = Journal::open(file);
        REQUIRE(journal);
        CHECK(std::filesystem::exists(file));
        journal.value().discard_if_empty();
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK_FALSE(std::filesystem::exists(file.parent_path()));
    }
    auto journal = Journal::open(file);
    REQUIRE(journal);
    REQUIRE(journal.value().set_reg(key.path, L"V", reg_dword(1)));
    journal.value().discard_if_empty();
    CHECK(std::filesystem::exists(file));
    REQUIRE(journal.value().undo());
}

TEST_CASE("a task that does not exist is not recorded and not changed", "[journal][system]") {
    const test::TempDir dir;
    auto journal = Journal::open(dir.path / L"journal" / L"x.journal");
    REQUIRE(journal);
    CHECK_FALSE(journal.value().set_task_enabled(LR"(\WinCppTests\no such task)", false));
    CHECK(journal.value().entries().value().empty());
    // restoring a record of a task that is gone since has nothing to do
    CHECK(restore(Entry{TaskEntry{LR"(\WinCppTests\no such task)", true}}));
    CHECK(restore(Entry{NewTaskEntry{LR"(\WinCppTests\no such task)"}}));
}
