#include <catch2/catch_test_macros.hpp>

#include "doc.h"
#include "helpers.h"

using namespace wincpp;
using namespace wincpp::notepad;

TEST_CASE("every encoding survives a round trip", "[notepad]") {
    const std::wstring text = L"a\r\n\u0431 \U0001F600"; // Latin, Cyrillic and a character outside the first plane
    for (const Encoding e : {Encoding::utf8, Encoding::utf8_bom, Encoding::utf16_le, Encoding::utf16_be}) {
        const auto bytes = encode(text, e);
        REQUIRE(bytes);
        CHECK(decode(*bytes) == Decoded{text, e});
    }
    CHECK(decode("") == Decoded{L"", Encoding::utf8});
    CHECK(encode(L"", Encoding::ansi) == std::string());
    CHECK(*encode(L"A", Encoding::utf16_be) == std::string("\xFE\xFF\x00\x41", 4));
    CHECK(*encode(L"A", Encoding::utf16_le) == std::string("\xFF\xFE\x41\x00", 4));
}

TEST_CASE("what is not text is not opened as text", "[notepad]") {
    CHECK_FALSE(decode(std::string("MZ\0\0", 4))); // a program
    CHECK_FALSE(decode(std::string("\xFF\xFE\x41", 3))); // half a UTF-16 character
    CHECK_FALSE(decode(std::string("\xFF\xFE\x00\xD8", 4))); // a surrogate without its pair
    CHECK_FALSE(decode(std::string("\xFF\xFE\x00\xDC\x00\xD8", 6))); // the pair the wrong way round
    CHECK_FALSE(decode("\xEF\xBB\xBF\xFF")); // a UTF-8 mark and then no UTF-8
}

TEST_CASE("bytes that are not UTF-8 are read in the ANSI code page", "[notepad]") {
    if (GetACP() == CP_UTF8) {
        SUCCEED("the system code page is UTF-8: there is no ANSI to fall back to");
        return;
    }
    const auto d = decode("caf\xE9"); // a lone 0xE9 is not UTF-8
    REQUIRE(d);
    CHECK(d->encoding == Encoding::ansi);
    CHECK(d->text.size() == 4);
    CHECK(encode(d->text, Encoding::ansi) == std::string("caf\xE9"));
    // a character no ANSI code page holds: the caller must offer UTF-8
    CHECK_FALSE(encode(L"\U0001F600", Encoding::ansi));
}

TEST_CASE("line ends are told apart and written as the file had them", "[notepad]") {
    CHECK(uses_lf(L"a\nb"));
    CHECK_FALSE(uses_lf(L"a\r\nb"));
    CHECK_FALSE(uses_lf(L"one line"));
    CHECK_FALSE(uses_lf(L"a\r\nb\nc")); // mixed counts as Windows
    CHECK(with_line_ends(L"a\rb\r\nc\nd\r", false) == L"a\nb\nc\nd\n"); // a rich edit hands out bare \r
    CHECK(with_line_ends(L"a\rb\r\nc\nd", true) == L"a\r\nb\r\nc\r\nd");
    CHECK(with_line_ends(L"\r\r\n\n", true) == L"\r\n\r\n\r\n");
    CHECK(with_line_ends(L"", true).empty());
}

TEST_CASE("replace finds every match in any case", "[notepad]") {
    const auto ru = replace_all(L"\u0414\u0430 \u0434\u0430 \u0434\u0410!", L"\u0434\u0430", L"\u043D\u0435\u0442");
    CHECK(ru.text == L"\u043D\u0435\u0442 \u043D\u0435\u0442 \u043D\u0435\u0442!");
    CHECK(ru.count == 3);
    const auto overlap = replace_all(L"aaa", L"aa", L"b");
    CHECK(overlap.text == L"ba");
    CHECK(overlap.count == 1);
    const auto none = replace_all(L"abc", L"", L"x");
    CHECK(none.text == L"abc");
    CHECK(none.count == 0);
    CHECK(replace_all(L"ab", L"abc", L"x").text == L"ab"); // a needle longer than the text
    CHECK(replace_all(L"Ab", L"aB", L"").text.empty());
}

TEST_CASE("paths compare without case, slash direction, prefix and trailing slash", "[notepad]") {
    CHECK(path_key(LR"(C:\Users\Bob\Notes.TXT)") == path_key(L"c:/users/bob/notes.txt"));
    CHECK(path_key(LR"(\\?\C:\a\b.txt)") == path_key(LR"(c:\A\B.txt)"));
    CHECK(path_key(LR"(\\?\UNC\srv\share\f.txt)") == path_key(LR"(\\SRV\Share\F.txt)"));
    CHECK(path_key(LR"(C:\a\)") == path_key(LR"(C:\a)"));
    CHECK(path_key(LR"(C:\a\b.txt)") != path_key(LR"(C:\a\bb.txt)"));
    CHECK(path_key(L"").empty());
}

TEST_CASE("one file has one key however it is spelled", "[notepad][system]") {
    const test::TempDir dir;
    const auto file = dir.path / L"Notes.txt";
    test::write_text(file, "x");
    std::wstring upper = file.native();
    CharUpperBuffW(upper.data(), static_cast<DWORD>(upper.size()));
    CHECK(file_key(file) == file_key(upper));
    CHECK(file_key(file) == file_key(dir.path / L"." / L"Notes.txt"));
    CHECK(file_key(file) == file_key(dir.path / L"sub" / L".." / L"Notes.txt"));
    CHECK(file_key(file) != file_key(dir.path / L"Notes.md"));
    CHECK(file_key(dir.path / L"not there.txt") == file_key(dir.path / L"NOT THERE.TXT")); // a file that does not exist yet
}
