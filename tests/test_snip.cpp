#include <catch2/catch_test_macros.hpp>

#include "snipcore.h"

using namespace wincpp::snip;

TEST_CASE("a drag in any direction gives the same rectangle, cut to the picture", "[snip]") {
    const Box all{0, 0, 1000, 500};
    CHECK(box_of({10, 20}, {109, 69}, all) == Box{10, 20, 110, 70});
    CHECK(box_of({109, 69}, {10, 20}, all) == Box{10, 20, 110, 70});
    CHECK(box_of({109, 20}, {10, 69}, all) == Box{10, 20, 110, 70});
    CHECK(box_of({5, 5}, {5, 5}, all) == Box{5, 5, 6, 6}); // the pixel under the pointer
    CHECK(box_of({900, 400}, {2000, 2000}, all) == Box{900, 400, 1000, 500});
    CHECK(box_of({-50, -50}, {20, 30}, all) == Box{0, 0, 21, 31});
    CHECK(box_of({-50, -50}, {-20, -30}, all).width() == 0); // wholly outside: nothing
    const Box moved{-1920, 0, 0, 1080}; // a screen to the left of the main one
    CHECK(box_of({-100, 10}, {-5000, 50}, moved) == Box{-1920, 10, -99, 51});
}

TEST_CASE("a click is not a picture", "[snip]") {
    CHECK(!worth_taking({5, 5, 6, 6}, 4));
    CHECK(!worth_taking({5, 5, 105, 8}, 4)); // a line
    CHECK(worth_taking({5, 5, 9, 9}, 4));
    CHECK(!worth_taking({}, 1));
    CHECK(!worth_taking({9, 9, 5, 5}, 1));
}

TEST_CASE("what changed between two selections is one box around both", "[snip]") {
    CHECK(around({10, 10, 20, 20}, {15, 5, 40, 12}) == Box{10, 5, 40, 20});
    CHECK(around({}, {15, 5, 40, 12}) == Box{15, 5, 40, 12});
    CHECK(around({10, 10, 20, 20}, {30, 30, 30, 50}) == Box{10, 10, 20, 20}); // no width: it does not count
    CHECK(around({}, {}) == Box{});
}

TEST_CASE("the size is written under the selection, or where there is room", "[snip]") {
    const Box screen{0, 0, 1000, 500};
    CHECK(label_spot({100, 100, 300, 200}, screen, 80, 24, 6).x == 100);
    CHECK(label_spot({100, 100, 300, 200}, screen, 80, 24, 6).y == 206);
    // at the bottom edge: above
    CHECK(label_spot({100, 300, 300, 490}, screen, 80, 24, 6).y == 270);
    // the whole height: inside the corner
    const Point inside = label_spot({100, 0, 300, 500}, screen, 80, 24, 6);
    CHECK(inside.x == 106);
    CHECK(inside.y == 6);
    // at the right edge it is pushed back in
    CHECK(label_spot({960, 100, 1000, 200}, screen, 80, 24, 6).x == 920);
    // on a screen that does not start at 0
    const Box left_screen{-1920, 0, 0, 1080};
    const Point there = label_spot({-1900, 1000, -1800, 1080}, left_screen, 80, 24, 6);
    CHECK(there.x == -1900);
    CHECK(there.y == 970);
}

TEST_CASE("the size and the file name of a picture", "[snip]") {
    CHECK(size_text({10, 20, 650, 500}) == L"640 \x00D7 480");
    CHECK(size_text({10, 20, 5, 5}) == L"0 \x00D7 0");
    const Moment when{2026, 12, 21, 9, 5, 7};
    CHECK(file_name(L"Screenshot", when, 0) == L"Screenshot 2026-12-21 090507.png");
    CHECK(file_name(L"Screenshot", when, 1) == L"Screenshot 2026-12-21 090507 (2).png");
    CHECK(file_name(L"Capture d'\x00E9" L"cran", when, 2) == L"Capture d'\x00E9" L"cran 2026-12-21 090507 (3).png");
    CHECK(file_name(L"a/b:c*?\"<>|\\d", when, 0) == L"abcd 2026-12-21 090507.png"); // nothing a file name cannot hold
    CHECK(file_name(L"", when, 0) == L"2026-12-21 090507.png");
}
