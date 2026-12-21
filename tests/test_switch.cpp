#include <catch2/catch_test_macros.hpp>

#include "switchcore.h"

using namespace wincpp::switcher;

namespace {

constexpr Sizes kSizes{200, 150, 10, 20};
constexpr Box kScreen{0, 0, 1920, 1080}; // nine tenths are 1728: 8 cells of 200 with their gaps fit

} // namespace

TEST_CASE("the switcher's card is as wide as its windows need and stands in the middle", "[switch]") {
    const Grid three = lay_out(3, 0, kScreen, kSizes);
    CHECK(three.columns == 3);
    CHECK(three.rows == 1);
    CHECK(three.box.width() == 2 * 20 + 3 * 200 + 2 * 10);
    CHECK(three.box.height() == 2 * 20 + 150);
    CHECK(three.box.left - kScreen.left == kScreen.right - three.box.right);
    CHECK(three.box.top - kScreen.top == kScreen.bottom - three.box.bottom);
    CHECK(cell(three, 0) == Box{20, 20, 220, 170});
    CHECK(cell(three, 2) == Box{440, 20, 640, 170});
    CHECK(!cell(three, 3));
    // a screen that does not begin at 0, 0
    const Grid second = lay_out(1, 0, {1920, -200, 3840, 880}, kSizes);
    CHECK(second.box.left == 1920 + (1920 - 240) / 2);
    CHECK(second.box.top == -200 + (1080 - 190) / 2);
    CHECK(lay_out(0, 0, kScreen, kSizes).box == Box{});
    CHECK(lay_out(3, 0, kScreen, {}).columns == 0);
}

TEST_CASE("more windows than fit in a row fill the rows evenly", "[switch]") {
    const Grid nine = lay_out(9, 0, kScreen, kSizes); // 8 fit: 5 and 4, not 8 and 1
    CHECK(nine.columns == 5);
    CHECK(nine.rows == 2);
    CHECK(cell(nine, 5) == Box{20, 180, 220, 330});
    const Grid sixteen = lay_out(16, 0, kScreen, kSizes);
    CHECK(sixteen.columns == 8);
    CHECK(sixteen.rows == 2);
    // a narrow screen still shows one column
    const Grid narrow = lay_out(4, 0, {0, 0, 200, 2000}, kSizes);
    CHECK(narrow.columns == 1);
    CHECK(narrow.rows == 4);
}

TEST_CASE("rows that do not fit scroll with the marked window", "[switch]") {
    // eight tenths of 1080 are 864: 5 rows of 150 with their gaps fit; 60 windows in rows of 8 need 8
    const Grid top = lay_out(60, 0, kScreen, kSizes);
    CHECK(top.columns == 8);
    CHECK(top.rows == 5);
    CHECK(top.first_row == 0);
    CHECK(cell(top, 39));
    CHECK(!cell(top, 40));
    const Grid lower = lay_out(60, 47, kScreen, kSizes); // row 5: the sixth
    CHECK(lower.first_row == 1);
    CHECK(!cell(lower, 7));
    CHECK(cell(lower, 8) == Box{20, 20, 220, 170});
    CHECK(cell(lower, 47));
    CHECK(lay_out(60, 59, kScreen, kSizes).first_row == 3);
    CHECK(lay_out(60, 1000, kScreen, kSizes).first_row == 3); // a mark past the end counts as the last
    CHECK(lower.box == top.box);
}

TEST_CASE("the cell under the pointer", "[switch]") {
    const Grid nine = lay_out(9, 0, kScreen, kSizes);
    CHECK(at(nine, 20, 20) == 0);
    CHECK(at(nine, 219, 169) == 0);
    CHECK(!at(nine, 220, 100)); // the gap between two cells
    CHECK(at(nine, 230, 100) == 1);
    CHECK(at(nine, 30, 190) == 5);
    CHECK(!at(nine, 5, 5));       // the rim
    CHECK(!at(nine, 900, 190));   // the empty rest of the last row
    const Grid lower = lay_out(60, 47, kScreen, kSizes);
    CHECK(at(lower, 30, 30) == 8); // the first row that shows
}

TEST_CASE("keys go from window to window", "[switch]") {
    CHECK(step(0, 5, 3, Move::next) == 1);
    CHECK(step(4, 5, 3, Move::next) == 0); // round
    CHECK(step(0, 5, 3, Move::previous) == 4);
    CHECK(step(1, 5, 3, Move::down) == 4);
    CHECK(step(2, 5, 3, Move::down) == 2); // nothing under it
    CHECK(step(4, 5, 3, Move::up) == 1);
    CHECK(step(1, 5, 3, Move::up) == 1);
    CHECK(step(0, 1, 1, Move::next) == 0);
    CHECK(step(0, 0, 0, Move::next) == 0);
    CHECK(step(9, 5, 3, Move::previous) == 3); // a mark past the end counts as the last
}

TEST_CASE("the window marked when the card opens", "[switch]") {
    CHECK(first_pick(4, true, false) == 1);  // the one behind the front window
    CHECK(first_pick(4, true, true) == 3);   // Shift: the last
    CHECK(first_pick(4, false, false) == 0); // the desktop had the keyboard: the topmost window
    CHECK(first_pick(1, true, false) == 0);
    CHECK(first_pick(0, true, false) == 0);
}

TEST_CASE("a window's picture keeps its shape in the cell", "[switch]") {
    const Box room{10, 20, 210, 120}; // 200 by 100
    CHECK(fit(1920, 1080, room) == Box{21, 20, 198, 120}); // as high as the room, centred across
    CHECK(fit(400, 100, room) == Box{10, 45, 210, 95});     // as wide as the room, centred down
    CHECK(fit(100, 50, room) == Box{60, 45, 160, 95});      // smaller than the room: not enlarged
    CHECK(fit(0, 50, room).width() == 0);
    CHECK(fit(100, 50, {0, 0, 0, 0}).width() == 0);
    CHECK(fit(100000, 1, room).height() == 1); // never nothing
}
