#include "switchcore.h"

#include <algorithm>

namespace wincpp::switcher {

Grid lay_out(std::size_t count, std::size_t selected, const Box& screen, const Sizes& sizes) noexcept {
    Grid out;
    out.count = count;
    out.sizes = sizes;
    if (count == 0 || sizes.cell_w <= 0 || sizes.cell_h <= 0) {
        return out;
    }
    const auto fitting = [&](int room, int cell) {
        const int n = (room - 2 * sizes.pad + sizes.gap) / (cell + sizes.gap);
        return static_cast<std::size_t>(std::max(n, 1));
    };
    const std::size_t across = fitting(screen.width() / 10 * 9, sizes.cell_w), down = fitting(screen.height() / 10 * 8, sizes.cell_h);
    const std::size_t all_rows = (count + across - 1) / across;
    out.columns = (count + all_rows - 1) / all_rows;
    out.rows = std::min(all_rows, down);
    const std::size_t row = std::min(selected, count - 1) / out.columns;
    out.first_row = row < out.rows ? 0 : row - out.rows + 1;
    const int width = 2 * sizes.pad + static_cast<int>(out.columns) * (sizes.cell_w + sizes.gap) - sizes.gap;
    const int height = 2 * sizes.pad + static_cast<int>(out.rows) * (sizes.cell_h + sizes.gap) - sizes.gap;
    out.box.left = screen.left + (screen.width() - width) / 2;
    out.box.top = screen.top + (screen.height() - height) / 2;
    out.box.right = out.box.left + width;
    out.box.bottom = out.box.top + height;
    return out;
}

std::optional<Box> cell(const Grid& grid, std::size_t index) noexcept {
    if (index >= grid.count || grid.columns == 0) {
        return std::nullopt;
    }
    const std::size_t row = index / grid.columns, column = index % grid.columns;
    if (row < grid.first_row || row >= grid.first_row + grid.rows) {
        return std::nullopt;
    }
    Box out;
    out.left = grid.sizes.pad + static_cast<int>(column) * (grid.sizes.cell_w + grid.sizes.gap);
    out.top = grid.sizes.pad + static_cast<int>(row - grid.first_row) * (grid.sizes.cell_h + grid.sizes.gap);
    out.right = out.left + grid.sizes.cell_w;
    out.bottom = out.top + grid.sizes.cell_h;
    return out;
}

std::optional<std::size_t> at(const Grid& grid, int x, int y) noexcept {
    for (std::size_t i = grid.first_row * grid.columns; i < grid.count && i < (grid.first_row + grid.rows) * grid.columns; ++i) {
        if (const auto box = cell(grid, i); box && x >= box->left && x < box->right && y >= box->top && y < box->bottom) {
            return i;
        }
    }
    return std::nullopt;
}

std::size_t step(std::size_t selected, std::size_t count, std::size_t columns, Move move) noexcept {
    if (count == 0) {
        return 0;
    }
    selected = std::min(selected, count - 1);
    switch (move) {
    case Move::next:
        return (selected + 1) % count;
    case Move::previous:
        return (selected + count - 1) % count;
    case Move::up:
        return columns != 0 && selected >= columns ? selected - columns : selected;
    case Move::down:
        return columns != 0 && selected + columns < count ? selected + columns : selected;
    }
    return selected;
}

std::size_t first_pick(std::size_t count, bool front_is_listed, bool backwards) noexcept {
    if (count == 0) {
        return 0;
    }
    if (backwards) {
        return count - 1;
    }
    return front_is_listed && count > 1 ? 1 : 0;
}

Box fit(int width, int height, const Box& room) noexcept {
    if (width <= 0 || height <= 0 || room.width() <= 0 || room.height() <= 0) {
        return {room.left, room.top, room.left, room.top};
    }
    int w = std::min(width, room.width());
    int h = static_cast<int>(static_cast<long long>(w) * height / width);
    if (h > room.height()) {
        h = room.height();
        w = static_cast<int>(static_cast<long long>(h) * width / height);
    }
    w = std::max(w, 1);
    h = std::max(h, 1);
    const int left = room.left + (room.width() - w) / 2, top = room.top + (room.height() - h) / 2;
    return {left, top, left + w, top + h};
}

} // namespace wincpp::switcher
