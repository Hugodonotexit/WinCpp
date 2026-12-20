#include <catch2/catch_test_macros.hpp>

#include "snapcore.h"

using namespace wincpp::snap;

TEST_CASE("every layout covers the screen once, without a gap or an overlap", "[snap]") {
    REQUIRE(layouts().size() == 6);
    for (const std::span<const Zone> layout : layouts()) {
        int cells[kParts][kParts] = {};
        for (const Zone z : layout) {
            REQUIRE(z.w > 0);
            REQUIRE(z.h > 0);
            REQUIRE(z.x >= 0);
            REQUIRE(z.y >= 0);
            REQUIRE(z.x + z.w <= kParts);
            REQUIRE(z.y + z.h <= kParts);
            for (int y = z.y; y < z.y + z.h; ++y) {
                for (int x = z.x; x < z.x + z.w; ++x) {
                    ++cells[y][x];
                }
            }
        }
        bool once = true;
        for (const auto& row : cells) {
            for (const int cell : row) {
                once = once && cell == 1;
            }
        }
        CHECK(once);
    }
}

TEST_CASE("zones that touch share their edge, whatever the screen's size", "[snap]") {
    const Box area{0, 0, 2560, 1392};
    CHECK(zone_box({0, 0, 6, 12}, area, false) == Box{0, 0, 1280, 1392});
    CHECK(zone_box({6, 0, 6, 12}, area, false) == Box{1280, 0, 2560, 1392});
    CHECK(zone_box({6, 6, 6, 6}, area, false) == Box{1280, 696, 2560, 1392});
    // a width that does not divide by three, on a screen that does not start at 0
    const Box odd{-1921, 7, -1, 1087};
    const Box a = zone_box({0, 0, 4, 12}, odd, false), b = zone_box({4, 0, 4, 12}, odd, false), c = zone_box({8, 0, 4, 12}, odd, false);
    CHECK(a.left == odd.left);
    CHECK(a.right == b.left);
    CHECK(b.right == c.left);
    CHECK(c.right == odd.right);
    CHECK(a.top == odd.top);
    CHECK(a.bottom == odd.bottom);
}

TEST_CASE("on a screen that stands upright the columns are rows", "[snap]") {
    const Box tall{0, 0, 1440, 2560};
    CHECK(upright(tall));
    CHECK(!upright({0, 0, 2560, 1440}));
    CHECK(!upright({0, 0, 1000, 1000}));
    CHECK(zone_box({0, 0, 6, 12}, tall, true) == Box{0, 0, 1440, 1280});
    CHECK(zone_box({6, 0, 6, 12}, tall, true) == Box{0, 1280, 1440, 2560});
    CHECK(zone_box({8, 0, 4, 12}, tall, true).top == 2560 * 8 / 12);
}

TEST_CASE("a window's unseen edges are added around the zone", "[snap]") {
    // seven pixels at the left, right and bottom, none at the top: as Windows 10 and 11 draw a window
    const Box window{100, 100, 900, 700}, seen{107, 100, 893, 693};
    CHECK(with_borders({0, 0, 1280, 1392}, window, seen) == Box{-7, 0, 1287, 1399});
    CHECK(with_borders({0, 0, 1280, 1392}, window, window) == Box{0, 0, 1280, 1392});
    // nonsense from a window that is not drawn: taken as no border
    CHECK(with_borders({0, 0, 1280, 1392}, window, {0, 0, 0, 0}) == Box{0, 0, 1280, 1392});
    CHECK(with_borders({0, 0, 1280, 1392}, window, {90, 90, 910, 710}) == Box{0, 0, 1280, 1392});
}

TEST_CASE("the card comes near the top of the pointer's screen only", "[snap]") {
    const Box area{0, 40, 2560, 1440};
    CHECK(picker_wanted({1000, 60}, area, 150));
    CHECK(picker_wanted({1000, 189}, area, 150));
    CHECK(!picker_wanted({1000, 190}, area, 150));
    CHECK(picker_wanted({1000, 0}, area, 150)); // over a bar at the top: still the top
    CHECK(!picker_wanted({2560, 60}, area, 150));
    CHECK(!picker_wanted({-1, 60}, area, 150));
}

TEST_CASE("the card lies at the top middle and holds a picture of every layout", "[snap]") {
    const Box area{0, 0, 2560, 1392};
    const Picker p = picker_for(area, 100, false);
    REQUIRE(p.tiles.size() == layouts().size());
    CHECK(p.box.width() == 12 + 6 * (96 + 12));
    CHECK(p.box.height() == 60 + 24);
    CHECK(p.box.top == 12);
    CHECK(p.box.left == (2560 - p.box.width()) / 2);
    for (std::size_t i = 0; i < p.tiles.size(); ++i) {
        const Tile& tile = p.tiles[i];
        CHECK(tile.box.width() == 96);
        CHECK(tile.box.height() == 60);
        CHECK(tile.box.left >= p.box.left + 12);
        CHECK(tile.box.right <= p.box.right - 12);
        REQUIRE(tile.zones.size() == layouts()[i].size());
        for (const Box& zone : tile.zones) {
            CHECK(zone.width() > 0);
            CHECK(zone.height() > 0);
            CHECK(zone.left >= tile.box.left);
            CHECK(zone.right <= tile.box.right);
            CHECK(zone.top >= tile.box.top);
            CHECK(zone.bottom <= tile.box.bottom);
        }
    }
    // halves: three pixels between the two
    CHECK(p.tiles[0].zones[1].left - p.tiles[0].zones[0].right == 3);
    // at 150 % everything is half as large again, and an upright screen has upright pictures
    const Picker large = picker_for(area, 150, false);
    CHECK(large.tiles[0].box.width() == 144);
    CHECK(large.box.top == 18);
    const Picker tall = picker_for({0, 0, 1440, 2560}, 100, true);
    CHECK(tall.tiles[0].box.width() == 60);
    CHECK(tall.tiles[0].box.height() == 96);
    CHECK(tall.tiles[0].zones[0].bottom <= tall.tiles[0].zones[1].top); // one over the other
}

TEST_CASE("the zone under the pointer, and the nearest one in the gap between two", "[snap]") {
    const Picker p = picker_for({0, 0, 2560, 1392}, 100, false);
    const Tile& halves = p.tiles[0];
    const Box left = halves.zones[0], right = halves.zones[1];
    CHECK(hit(p, {left.left + 5, left.top + 5}) == Hit{0, 0});
    CHECK(hit(p, {right.right - 1, right.bottom - 1}) == Hit{0, 1});
    CHECK(hit(p, {left.right, left.top + 5}) == Hit{0, 0});      // first pixel of the gap
    CHECK(hit(p, {right.left - 1, left.top + 5}) == Hit{0, 1});  // last pixel of the gap
    const Tile& quarters = p.tiles[5];
    CHECK(hit(p, {quarters.zones[3].left + 2, quarters.zones[3].top + 2}) == Hit{5, 3});
    CHECK(hit(p, {quarters.zones[2].left + 2, quarters.zones[2].bottom - 1}) == Hit{5, 2});
    // between two tiles, on the card's edge and off the card: nothing
    CHECK(!hit(p, {halves.box.right + 3, halves.box.top + 5}));
    CHECK(!hit(p, {p.box.left + 2, p.box.top + 2}));
    CHECK(!hit(p, {0, 0}));
    CHECK(!hit(Picker{}, {5, 5}));
}
