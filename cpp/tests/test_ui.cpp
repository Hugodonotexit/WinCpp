#include <catch2/catch_test_macros.hpp>

#include <wincpp/ui/place.h>
#include <wincpp/ui/style.h>

using namespace wincpp::ui;

TEST_CASE("a style is found by its name, anything else is the normal one", "[ui]") {
    for (const Style style : all_styles()) {
        CHECK(parse_style(style_name(style)) == style);
    }
    CHECK(parse_style("  Win11-Dark\r\n") == Style::win11_dark);
    CHECK(parse_style("TERMINAL") == Style::terminal);
    CHECK(parse_style("") == Style::normal);
    CHECK(parse_style("no such style") == Style::normal);
    CHECK(parse_style("win11") == Style::normal);
    CHECK(all_styles().size() == 11);
}

TEST_CASE("every style's text reads on its background", "[ui]") {
    for (const Style style : all_styles()) {
        const Palette& p = palette_of(style);
        INFO(style_name(style));
        // a light style has a light background, and the text is the opposite of it
        CHECK((ink_on(p.bg) == 0u) == is_light(style));
        CHECK(ink_on(p.text) != ink_on(p.bg));
        CHECK(p.bg != p.hover);
        CHECK(p.bg != p.line);
    }
    CHECK(is_square(Style::terminal));
    CHECK_FALSE(is_square(Style::normal));
    CHECK(font_face(Style::win98) == L"Tahoma");
}

TEST_CASE("colours mix channel by channel", "[ui]") {
    CHECK(mix(rgb(0, 0, 0), rgb(255, 255, 255), 0.0f) == rgb(0, 0, 0));
    CHECK(mix(rgb(0, 0, 0), rgb(255, 255, 255), 1.0f) == rgb(255, 255, 255));
    CHECK(mix(rgb(0, 100, 200), rgb(100, 200, 0), 0.5f) == rgb(50, 150, 100));
    CHECK(mix(rgb(10, 20, 30), rgb(200, 200, 200), -1.0f) == rgb(10, 20, 30)); // out of range is the nearer end
    CHECK(mix(rgb(10, 20, 30), rgb(200, 200, 200), 7.0f) == rgb(200, 200, 200));
    CHECK(rgb(1, 2, 3) == 0x030201u);
    CHECK(ink_on(rgb(255, 255, 255)) == 0u);
    CHECK(ink_on(rgb(0, 0, 128)) == 0xFFFFFFu);
}

TEST_CASE("a window is centred and never larger than the screen allows", "[ui]") {
    const Area screen{0, 0, 1920, 1040};
    const Place p = fit(screen, 560, 500);
    CHECK(p.w == 560);
    CHECK(p.h == 500);
    CHECK(p.x == (1920 - 560) / 2);
    CHECK(p.y == (1040 - 500) / 2);

    // a second monitor to the left of the first
    const Place left = fit({-1280, 0, 1280, 760}, 400, 300);
    CHECK(left.x == -1280 + (1280 - 400) / 2);

    // asked for more than fits: as large as the margin allows, still inside
    const Place big = fit({0, 0, 1280, 760}, 4000, 3000);
    CHECK(big.x >= 0);
    CHECK(big.y >= 0);
    CHECK(big.x + big.w <= 1280);
    CHECK(big.y + big.h <= 760);
    CHECK(big.w >= 1280 / 2);

    // nonsense sizes and areas do not give nonsense windows
    CHECK(fit(screen, 0, -5).w == 1);
    CHECK(fit(screen, 0, -5).h == 1);
    CHECK(fit({0, 0, 0, 0}, 300, 200).w == 300);
    const Place tiny = fit({0, 0, 40, 30}, 300, 200);
    CHECK(tiny.w >= 1);
    CHECK(tiny.w <= 40);
}
