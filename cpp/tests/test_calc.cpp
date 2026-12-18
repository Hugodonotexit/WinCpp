#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

#include <wincpp/utf16.h>

#include "calc.h"

using namespace wincpp;
using namespace wincpp::calc;

namespace {

std::string shown(std::wstring_view expression) {
    const auto v = eval(expression);
    return v ? to_utf8(show(*v)) : "(none)";
}

} // namespace

TEST_CASE("letters that mean nothing are dropped from the field", "[calc]") {
    CHECK(clean(L"2+\u0430\u04313qz*(4,5)", false) == L"2+3*(4,5)"); // Cyrillic letters and stray Latin ones
    CHECK(clean(L"sqrt(9)z", false) == L"sqrt(9)");
    CHECK(clean(L"sin(90)+0xFF", true) == L"sin(90)+0xff");
    CHECK(clean(L"0xff", false) == L"0");
    CHECK(clean(L"7 mod 4", false) == L"7 mod 4");
    CHECK(clean(L"1 xor 2 and 3 or 4", false) == L"1 xor 2 and 3 or 4");
    CHECK(clean(L"", true).empty());
    // a word being typed is kept letter by letter; letters that start no word are not
    for (const wchar_t* typing : {L"s", L"sq", L"sqr", L"sqrt", L"2*co", L"1 xo", L"as"}) {
        CHECK(clean(typing, false) == typing);
    }
    CHECK(clean(L"sqz", false).empty());
    CHECK(clean(L"sinq", false) == L"sin");
    CHECK(clean(clean(L"a1b2c3 exp(pi)", true), true) == clean(L"a1b2c3 exp(pi)", true)); // cleaning twice changes nothing
}

TEST_CASE("expressions follow the usual precedence", "[calc]") {
    const std::pair<const wchar_t*, const char*> cases[] = {
        {L"1+2*3", "7"}, {L"0,1+0,2", "0.3"}, {L"-2^2", "-4"}, {L"2^3^2", "512"}, {L"sqrt(16)/2", "2"}, {L"50%*200", "100"},
        {L"(1+2)\u00D73", "9"}, {L"sin(180)", "0"}, {L"cos(60)", "0.5"}, {L"log(1000)", "3"}, {L"5!", "120"}, {L"0xff and 0x0f", "15"},
        {L"1<<4|1", "17"}, {L"6 xor 3", "5"}, {L"7 mod 4", "3"}, {L"~0", "-1"}, {L"\u221A9", "3"}, {L"2\u22125", "-3"}, {L"8\u00F72", "4"},
        {L".5+1.", "1.5"}, {L"0b101+0o17", "20"}, {L"-8>>1", "-4"}, {L"atan(1)", "45"}, {L"abs(-3)", "3"}, {L"exp(0)", "1"},
        {L"1-1", "0"}, {L"-(0)", "0"}, {L"0!", "1"}, {L"170!/169!", "170"},
    };
    for (const auto& [expression, value] : cases) {
        INFO(to_utf8(expression));
        CHECK(shown(expression) == value);
    }
}

TEST_CASE("what cannot be calculated has no value", "[calc]") {
    for (const std::wstring s : {L"", L"1/0", L"1+", L"(1", L"abc", L"tan(90)", L"1.5 and 1", L"1<<99", L"200!", L"1.2.3", L".", L"0x", L"0b2",
                                 L"()", L"sqrt(-1)", L"ln(0)", L"2^99999", L"0xffffffffffffffffff", L"1<<62<<5", L"1)"}) {
        INFO(to_utf8(s));
        CHECK_FALSE(eval(s));
    }
    CHECK_FALSE(eval(std::wstring(10'000, L'(')));
    CHECK_FALSE(eval(std::wstring(999, L'\u221A')));
    CHECK_FALSE(eval(std::wstring(999, L'-') + L"1")); // too deep, and no crash
}

TEST_CASE("a result reads back as the same number", "[calc]") {
    CHECK(show(0.1 + 0.2) == L"0.3");
    CHECK(show(-0.0) == L"0");
    CHECK(show(1e14) == L"100000000000000");
    CHECK(show(123456789.125) == L"123456789.125");
    CHECK(show(1e15) == L"(1*10^15)");
    CHECK(show(-2.5e-10) == L"(-2.5*10^-10)");
    for (const double v : {std::pow(2.0, 70.0), 1e15, -2.5e-10, 6.02214076e23, 1.0 / 3.0, 1e-9, 12345.678}) {
        const auto back = eval(show(v));
        INFO(to_utf8(show(v)));
        REQUIRE(back);
        CHECK(std::fabs(*back / v - 1.0) < 1e-9);
    }
}

TEST_CASE("whole numbers are shown in four bases", "[calc]") {
    CHECK(bases(255.0) == L"HEX  FF\r\nDEC  255\r\nOCT  377\r\nBIN  11111111");
    CHECK(bases(0.0) == L"HEX  0\r\nDEC  0\r\nOCT  0\r\nBIN  0");
    CHECK(bases(-1.0).starts_with(L"HEX  FFFFFFFFFFFFFFFF\r\nDEC  -1\r\n"));
    CHECK(bases(1.5).empty());
    CHECK(bases(1e300).empty());
}

TEST_CASE("units convert within their category", "[calc]") {
    CHECK(show(*convert(5, 100.0, 0, 1)) == L"212"); // Celsius to Fahrenheit
    CHECK(show(*convert(5, 0.0, 0, 2)) == L"273.15");
    CHECK(show(*convert(5, 32.0, 1, 0)) == L"0");
    CHECK(show(*convert(0, 1.0, 3, 2)) == L"1000"); // km to m
    CHECK(show(*convert(2, 1.0, 3, 2)) == L"1024"); // MB to KB
    CHECK(show(*convert(1, 1.0, 4, 0)) == L"453.59237"); // lb to g
    CHECK_FALSE(convert(6, 1.0, 0, 0));
    CHECK_FALSE(convert(0, 1.0, 8, 0));
    CHECK_FALSE(convert(5, 1.0, 0, 3));
    CHECK(categories().size() == 6);
    for (const Category& c : categories()) {
        CHECK(c.units.size() >= 2); // the window starts with the first two selected
    }
}

TEST_CASE("the function keys are told from the other words", "[calc]") {
    CHECK(is_function(L"sin"));
    CHECK(is_function(L"exp"));
    CHECK(is_function(L"sqrt"));
    CHECK_FALSE(is_function(L"e"));
    CHECK_FALSE(is_function(L"and"));
    CHECK_FALSE(is_function(L"7"));
}
