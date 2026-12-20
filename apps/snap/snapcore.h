// What window snapping decides without Windows: the layouts on offer, where their zones lie on a screen, how the
// picker at the top of the screen is laid out and which of its zones the pointer is over.
#pragma once
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace wincpp::snap {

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
    [[nodiscard]] constexpr bool holds(Point p) const noexcept {
        return p.x >= left && p.x < right && p.y >= top && p.y < bottom;
    }
    bool operator==(const Box&) const = default;
};

/// A part of the screen in twelfths of its width and height.
struct Zone {
    int x = 0, y = 0, w = 0, h = 0;
    bool operator==(const Zone&) const = default;
};
inline constexpr int kParts = 12;

/// The ways to share a screen, each a list of zones that together cover it.
std::span<const std::span<const Zone>> layouts() noexcept;

/// The zone on a screen's working area. Zones that touch share their edge exactly, and the outer ones reach the
/// area's edges. `upright`: a screen that is taller than wide has the columns as rows.
Box zone_box(Zone zone, Box area, bool upright) noexcept;
[[nodiscard]] constexpr bool upright(Box area) noexcept {
    return area.height() > area.width();
}

/// A window's edges are wider than what is seen of them: `window` is its rectangle, `seen` the part that shows.
/// The rectangle to give the window so that what shows of it fills `target`.
Box with_borders(Box target, Box window, Box seen) noexcept;

/// The picker comes when a window is dragged to within `reach` of the top of the screen.
bool picker_wanted(Point pointer, Box area, int reach) noexcept;

struct Tile {
    Box box;                // of the layout's small picture
    std::vector<Box> zones; // inside it, one per zone of the layout
};
struct Picker {
    Box box; // the whole card
    std::vector<Tile> tiles;
};
/// The card at the top middle of `area`. `unit_percent` is the scale of the screen (150 at 144 dpi); at 100 the
/// tiles are 96 by 60 with 12 between and around, and their zones have 3 between.
Picker picker_for(Box area, int unit_percent, bool upright);

struct Hit {
    std::size_t layout = 0, zone = 0;
    bool operator==(const Hit&) const = default;
};
/// The zone under the pointer. A point between two zones of a tile counts for the nearest one, so that a slow
/// drag across a tile never loses the choice.
std::optional<Hit> hit(const Picker& picker, Point pointer) noexcept;

} // namespace wincpp::snap
