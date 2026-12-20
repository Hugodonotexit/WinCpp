// What the screenshot tool decides without Windows: the rectangle a drag means, where its size is written, and
// the name of the file.
#pragma once
#include <string>
#include <string_view>

namespace wincpp::snip {

struct Point {
    int x = 0, y = 0;
};
/// Left and top are inside, right and bottom are not.
struct Box {
    int left = 0, top = 0, right = 0, bottom = 0;
    [[nodiscard]] constexpr int width() const noexcept {
        return right - left;
    }
    [[nodiscard]] constexpr int height() const noexcept {
        return bottom - top;
    }
    bool operator==(const Box&) const = default;
};

/// The rectangle between where the button went down and where the pointer is, whichever way it was dragged, cut
/// to `within`. The pixel under each of the two points belongs to it.
Box box_of(Point from, Point to, Box within) noexcept;
/// A press and release on one spot is not a picture: both sides must be at least `least` long.
bool worth_taking(Box box, int least) noexcept;
/// The smallest box around both; an empty one (no width or height) does not count.
Box around(Box a, Box b) noexcept;

/// Where the label with the size goes: under the selection's left end, above it when there is no room under, and
/// inside its top-left corner when there is none above either. Always wholly inside `screen` when it fits there.
Point label_spot(Box selection, Box screen, int label_width, int label_height, int gap) noexcept;

/// "640 × 480"
std::wstring size_text(Box box);

struct Moment {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
};
/// "<title> 2026-12-21 153012.png"; `again` above 0 for the second and later picture of one second: "… (2).png".
/// Signs that a file name cannot hold are left out of the title.
std::wstring file_name(std::wstring_view title, Moment when, unsigned again);

} // namespace wincpp::snip
