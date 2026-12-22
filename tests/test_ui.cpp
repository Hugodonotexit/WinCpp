#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <vector>

#include <wincpp/ui/look.h>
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
    CHECK(all_styles().size() == 14);
    CHECK(parse_style("Ubuntu-26.10") == Style::ubuntu);
    CHECK(parse_style("MacOS") == Style::macos);
    CHECK(parse_style("XP-Luna") == Style::xp_luna);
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
    CHECK(font_face(Style::xp_luna) == L"Tahoma");
    CHECK(is_xp_luna(Style::xp_luna));
    CHECK(is_light(Style::xp_luna));
    CHECK(palette_of(Style::xp_luna).accent == rgb(49, 106, 197));
    // the Windows 11 look: small corners, and the style a PC gets when its settings file names none
    CHECK(is_fluent(Style::win11_dark));
    CHECK(is_fluent(Style::win11_light));
    CHECK_FALSE(is_fluent(Style::normal));
    CHECK_FALSE(is_light(Style::ubuntu));
    CHECK(is_macos(Style::macos));
    CHECK(is_light(Style::macos));
    CHECK(palette_of(Style::macos).accent == rgb(0, 122, 255));
    CHECK(control_radius(Style::macos) == 10);
    CHECK(palette_of(Style::ubuntu).accent == rgb(233, 84, 32));
    CHECK(control_radius(Style::win11_dark) == 4);
    CHECK(control_radius(Style::terminal) == 0);
    CHECK(card_radius(Style::win98) == 0);
    CHECK(default_style(true) == Style::win11_light);
    CHECK(default_style(false) == Style::win11_dark);
    // Windows' accent: eight tones of four bytes, lightest first
    std::vector<std::uint8_t> tones;
    for (std::uint8_t i = 0; i < 8; ++i) {
        tones.insert(tones.end(), {static_cast<std::uint8_t>(i * 10), static_cast<std::uint8_t>(i * 10 + 1), static_cast<std::uint8_t>(i * 10 + 2), std::uint8_t{255}});
    }
    CHECK(accent_from(tones, false) == rgb(10, 11, 12));
    CHECK(accent_from(tones, true) == rgb(40, 41, 42));
    tones.pop_back();
    CHECK_FALSE(accent_from(tones, true).has_value());
    CHECK_FALSE(accent_from({}, false).has_value());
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
    {
        const std::vector<int> buttons = {100, 80, 60, 90};
        CHECK(fitting(buttons, 400, 8, 36) == 4);  // 330 and three gaps: all of them, and no button for the rest
        CHECK(fitting(buttons, 354, 8, 36) == 4);
        CHECK(fitting(buttons, 353, 8, 36) == 3);  // one too wide: the first three and the button for the rest
        CHECK(fitting(buttons, 300, 8, 36) == 3);
        CHECK(fitting(buttons, 299, 8, 36) == 2);
        CHECK(fitting(buttons, 140, 8, 36) == 0);  // the first with the button for the rest needs 144
        CHECK(fitting(buttons, -5, 8, 36) == 0);
        CHECK(fitting({}, 100, 8, 36) == 0);
    }
    {
        CHECK(scroll_knob(0, 300, 400, 200, 20).length == 0); // all in view: no knob
        const Knob top = scroll_knob(0, 1000, 250, 200, 20);
        CHECK(top.start == 0);
        CHECK(top.length == 50); // a quarter is in view
        const Knob end = scroll_knob(750, 1000, 250, 200, 20);
        CHECK(end.start == 150);
        CHECK(scroll_knob(9999, 1000, 250, 200, 20).start == 150); // past the end is the end
        CHECK(scroll_knob(375, 1000, 250, 200, 20).start == 75);
        CHECK(scroll_knob(0, 100000, 250, 200, 20).length == 20); // never shorter than can be caught
        CHECK(scroll_of_knob(150, 1000, 250, 200, 20) == 750);
        CHECK(scroll_of_knob(75, 1000, 250, 200, 20) == 375);
        CHECK(scroll_of_knob(-40, 1000, 250, 200, 20) == 0);
        CHECK(scroll_of_knob(900, 1000, 250, 200, 20) == 750);
        CHECK(scroll_of_knob(10, 300, 400, 200, 20) == 0);
    }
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

TEST_CASE("glass and the dock follow the style unless the user says otherwise", "[ui]") {
    const Look plain;
    CHECK(plain == parse_look(std::nullopt, std::nullopt, std::nullopt));
    CHECK(glass_on(plain, Style::oxid));
    CHECK(!glass_on(plain, Style::normal));
    CHECK(dock_on(plain, Style::oxid));
    CHECK(dock_on(plain, Style::dock));
    CHECK(dock_on(plain, Style::macos));
    CHECK(glass_on(plain, Style::macos));
    CHECK(!dock_on(plain, Style::win11_dark));

    const Look forced = parse_look(" on\r\n", "off", "30");
    CHECK(forced.glass == Choice::on);
    CHECK(forced.dock == Choice::off);
    CHECK(forced.tint == 30);
    CHECK(glass_on(forced, Style::normal));
    CHECK(!dock_on(forced, Style::oxid));
    // a terminal and Windows 98 stay solid whatever the file says
    CHECK(!glass_on(forced, Style::terminal));
    CHECK(!glass_on(forced, Style::win98));
    CHECK(!glass_on(parse_look("off", {}, {}), Style::oxid));

    // senseless values are the defaults, a tint out of range is brought into it
    CHECK(parse_look("yes", "ON", "many") == plain);
    CHECK(parse_look({}, {}, "0").tint == kMinTint);
    CHECK(parse_look({}, {}, "500").tint == kMaxTint);
    CHECK(parse_look({}, {}, "-7").tint == kMinTint);
    CHECK(parse_look({}, {}, "40%").tint == kDefaultTint);
    CHECK(parse_look({}, {}, "").tint == kDefaultTint);
    for (const Choice choice : {Choice::by_style, Choice::on, Choice::off}) {
        CHECK(parse_choice(choice_name(choice)) == choice);
    }
}

TEST_CASE("a painted picture becomes glass where nothing was painted", "[ui]") {
    const Colour back = rgb(30, 31, 32);
    // background, a white pixel, a pixel one step off the background, background
    std::array<std::uint8_t, 16> pixels{32, 31, 30, 0, 255, 255, 255, 0, 32, 31, 31, 0, 32, 31, 30, 0};
    make_glass(pixels, back);
    CHECK(pixels == std::array<std::uint8_t, 16>{0, 0, 0, 0, 255, 255, 255, 255, 32, 31, 31, 255, 0, 0, 0, 0});
    // a buffer that is no whole number of pixels: the rest is left alone, nothing is read past the end
    std::array<std::uint8_t, 6> odd{32, 31, 30, 0, 32, 31};
    make_glass(odd, back);
    CHECK(odd == std::array<std::uint8_t, 6>{0, 0, 0, 0, 32, 31});
    make_glass({}, back);

    CHECK(glass_tint(rgb(1, 2, 3), 100) == ((static_cast<std::uint32_t>(kMaxTint * 255 / 100) << 24) | 0x030201u));
    CHECK(glass_tint(rgb(1, 2, 3), 0) >> 24 == static_cast<std::uint32_t>(kMinTint * 255 / 100));
    CHECK((glass_tint(0xFFFFFFFFu, 60) & 0xFFFFFFu) == 0xFFFFFFu);
}
