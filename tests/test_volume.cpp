#include <catch2/catch_test_macros.hpp>

#include "volumecore.h"

using namespace wincpp::volume;

TEST_CASE("a volume key goes one step of two and never past the ends", "[volume]") {
    CHECK(after({50, false}, Key::up) == Level{52, false});
    CHECK(after({50, false}, Key::down) == Level{48, false});
    CHECK(after({51, false}, Key::up) == Level{52, false}); // onto an even number
    CHECK(after({51, false}, Key::down) == Level{50, false});
    CHECK(after({100, false}, Key::up) == Level{100, false});
    CHECK(after({99, false}, Key::up) == Level{100, false});
    CHECK(after({1, false}, Key::down) == Level{0, false});
    CHECK(after({0, false}, Key::down) == Level{0, false});
    CHECK(after({140, false}, Key::up) == Level{100, false});
}

TEST_CASE("louder ends the mute, quieter keeps it, and the mute key turns it round", "[volume]") {
    CHECK(after({30, true}, Key::up) == Level{32, false});
    CHECK(after({30, true}, Key::down) == Level{28, true});
    CHECK(after({30, false}, Key::mute) == Level{30, true});
    CHECK(after({31, true}, Key::mute) == Level{31, false});
}

TEST_CASE("the bar stands in the bottom middle of the screen, also one left of the first", "[volume]") {
    const Box box = window_box({-1920, 0, 0, 1032}, 100);
    CHECK(box == Box{-1090, 960, -830, 1008});
    const Box large = window_box({0, 0, 3840, 2088}, 150);
    CHECK(large.right - large.left == 390);
    CHECK(large.left == 3840 - large.right);
}

TEST_CASE("the filled part of the bar follows the volume", "[volume]") {
    for (const int scale : {100, 125, 150, 200}) {
        const int width = 260 * scale / 100, height = 48 * scale / 100;
        const Parts none = parts(width, height, 0, scale), half = parts(width, height, 50, scale), all = parts(width, height, 100, scale);
        CHECK(none.filled.right == none.track.left);
        CHECK(all.filled == all.track);
        CHECK(half.filled.right > none.filled.right);
        CHECK(half.filled.right < all.filled.right);
        CHECK(all.icon.right <= all.track.left);
        CHECK(all.track.right <= all.number.left);
        CHECK(all.number.right <= width);
    }
}

TEST_CASE("a brightness shows only when a key changed it and nobody else shows it", "[volume]") {
    Moment m;
    m.now = 100'000;
    CHECK(show_brightness(m));
    m.power = 98'000; // the charger was just pulled out
    CHECK_FALSE(show_brightness(m));
    m.power = 97'000;
    CHECK(show_brightness(m));
    m.first = true;
    CHECK_FALSE(show_brightness(m));
    m.first = false;
    m.explorer = true;
    CHECK_FALSE(show_brightness(m));
    m.explorer = false;
    m.own_slider = true;
    CHECK_FALSE(show_brightness(m));
}
