#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include <wincpp/barwidgets.h>

using namespace wincpp;

TEST_CASE("widget texts go to the bar and come back the same", "[barwidgets]") {
    const std::vector<std::string> texts{"CPU 12%", "", "two\nlines", "   ", std::string(100, 'x'), "\xC3\xA9t\xC3\xA9"};
    const std::string file = barwidgets::format(texts);
    CHECK(file.starts_with("wincpp-bar-widgets 1\n"));
    const auto back = barwidgets::parse(file);
    REQUIRE(back);
    CHECK(*back == std::vector<std::string>{"CPU 12%", "two lines", std::string(60, 'x'), "\xC3\xA9t\xC3\xA9"});
    CHECK(barwidgets::parse(barwidgets::format({})).value().empty());
    // more than the bar shows: the first ones stay
    const std::vector<std::string> many(20, "w");
    CHECK(barwidgets::parse(barwidgets::format(many)).value().size() == barwidgets::kMaxWidgets);
    // a long text is not cut inside a character
    const std::string accents = std::string(59, 'a') + "\xC3\xA9";
    CHECK(barwidgets::parse(barwidgets::format(std::vector<std::string>{accents})).value().front() == std::string(59, 'a'));
}

TEST_CASE("a widgets file of another version or with bad lines is not trusted", "[barwidgets]") {
    CHECK(!barwidgets::parse(""));
    // a line of spaces is no widget, when read as when written (found by the fuzzer)
    CHECK(barwidgets::parse(std::string(barwidgets::kHead) + "a\n   \nb\n").value() == std::vector<std::string>{"a", "b"});
    CHECK(!barwidgets::parse("wincpp-bar-widgets 2\nCPU\n"));
    CHECK(!barwidgets::parse("CPU\n"));
    const auto back = barwidgets::parse("wincpp-bar-widgets 1\nok\r\n" + std::string(61, 'x') + "\nbad\x01line\n\nlast");
    REQUIRE(back);
    CHECK(*back == std::vector<std::string>{"ok", "last"});
    std::string flood = "wincpp-bar-widgets 1\n";
    for (int i = 0; i < 1000; ++i) {
        flood += "w\n";
    }
    CHECK(barwidgets::parse(flood).value().size() == barwidgets::kMaxWidgets);
}
