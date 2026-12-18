#include <catch2/catch_test_macros.hpp>

#include <wincpp/journal.h>
#include <wincpp/text.h>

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
