#include <catch2/catch_test_macros.hpp>

#include <array>

#include <wincpp/text.h>
#include <wincpp/utf16.h>

using namespace wincpp;

TEST_CASE("arguments are put in by number", "[text]") {
    const std::array<std::wstring, 2> args{L"C", L"5"};
    CHECK(format_text(L"{1} then {0} and {1}", args) == L"5 then C and 5");
    // a number without an argument, and braces that are no argument, stay as written
    CHECK(format_text(L"{2} {x} { {0", args) == L"{2} {x} { {0");
    CHECK(format_text(L"", args).empty());
}

TEST_CASE("tf fills a text of the current language", "[text]") {
    set_lang(Lang::en);
    CHECK(tf<Text::mft_not_ntfs>(L'D', 1) == L"D: is not NTFS (error 1)");
    CHECK(tf<Text::io_failed>(std::wstring(L"a.txt"), 5ul) == L"a.txt: error 5");
    set_lang(Lang::ru);
    CHECK(tf<Text::io_failed>(L"a.txt", 5) == to_wide("a.txt: ошибка 5"));
    set_lang(Lang::en);
}

TEST_CASE("every language has every text", "[text]") {
    for (std::size_t lang = 0; lang < kLangCount; ++lang) {
        for (std::size_t id = 0; id < kTextCount; ++id) {
            CHECK_FALSE(kTexts[lang][id].empty());
        }
    }
}

TEST_CASE("a language is found by its code", "[text]") {
    CHECK(lang_from_code("ru") == Lang::ru);
    CHECK(lang_from_code("RU") == Lang::ru);
    CHECK(lang_from_code("ru-RU") == Lang::ru);
    CHECK(lang_from_code("en-AU") == Lang::en);
    CHECK(lang_from_code("pt-BR") == Lang::pt);
    CHECK(lang_from_code("zh-CN") == Lang::zh);
    CHECK(lang_from_code("zh-Hans-SG") == Lang::zh);
    CHECK(lang_from_code("zh-TW") == Lang::zh_TW);
    CHECK(lang_from_code("zh-HK") == Lang::zh_TW);
    CHECK(lang_from_code("zh-Hant-MO") == Lang::zh_TW);
    CHECK_FALSE(lang_from_code("xx").has_value());
    CHECK_FALSE(lang_from_code("").has_value());
}

TEST_CASE("utf-8 and utf-16 convert both ways", "[utf16]") {
    const std::string utf8 = "Файл \xF0\x9F\x93\x81.txt"; // with a character outside the BMP
    CHECK(to_utf8(to_wide(utf8)) == utf8);
    CHECK(to_wide("").empty());
    CHECK(to_wide("\xFF") == L"\xFFFD"); // invalid UTF-8
    CHECK(iequals(L"HKLM\\Software", L"hklm\\SOFTWARE"));
    CHECK_FALSE(iequals(L"abc", L"abd"));
    CHECK_FALSE(iequals(L"abc", L"ab"));
    CHECK(iequals(L"", L""));
}
