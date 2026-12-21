// What the window switcher decides without Windows: how the windows' cells lie on the screen, which one a key or
// the pointer picks, and how a window's picture fits its cell.
#pragma once
#include <cstddef>
#include <optional>

namespace wincpp::switcher {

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

/// In pixels: a cell, the room between two cells, and the rim around all of them.
struct Sizes {
    int cell_w = 0, cell_h = 0, gap = 0, pad = 0;
};

/// The card with one cell a window, rows of `columns`. Where the windows need more rows than the screen has room
/// for, `rows` of them show, from `first_row` on.
struct Grid {
    Box box; // on the screen
    std::size_t count = 0, columns = 0, rows = 0, first_row = 0;
    Sizes sizes;
};
/// Centred on `screen`, no wider than nine tenths of it and no higher than eight tenths; the rows are filled
/// evenly (7 windows where 5 fit in a row: 4 and 3). The row of `selected` is among those shown.
Grid lay_out(std::size_t count, std::size_t selected, const Box& screen, const Sizes& sizes) noexcept;
/// The cell of window `index`, from the card's own corner; nothing for a window in a row that does not show.
std::optional<Box> cell(const Grid& grid, std::size_t index) noexcept;
/// The window whose cell is at a point of the card.
std::optional<std::size_t> at(const Grid& grid, int x, int y) noexcept;

enum class Move { next, previous, up, down };
/// Next and previous go round; up and down stay where there is no cell to go to.
std::size_t step(std::size_t selected, std::size_t count, std::size_t columns, Move move) noexcept;
/// The window marked when the card opens: the one behind the front window, or with Shift the last. Where the front
/// window is not in the list (the desktop had the keyboard), the first.
std::size_t first_pick(std::size_t count, bool front_is_listed, bool backwards) noexcept;

/// The largest box of the shape `width` to `height` inside `room`, centred, and never larger than the picture.
Box fit(int width, int height, const Box& room) noexcept;

} // namespace wincpp::switcher
