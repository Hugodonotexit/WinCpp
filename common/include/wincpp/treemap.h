// Squarified treemap layout. Pure geometry.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace wincpp {

struct TreemapItem {
    std::uint32_t id = 0;
    std::uint64_t size = 0;
};
struct TreemapCell {
    std::uint32_t id = 0;
    double left = 0, top = 0, right = 0, bottom = 0;
};

/// Lays `items` (biggest first) out in the rectangle; cell areas keep the size ratios.
std::vector<TreemapCell> squarify(std::span<const TreemapItem> items, double x, double y, double w, double h);

} // namespace wincpp
