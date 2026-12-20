#include "snapcore.h"

#include <iterator>
#include <utility>

namespace wincpp::snap {

namespace {

constexpr Zone kHalves[] = {{0, 0, 6, 12}, {6, 0, 6, 12}};
constexpr Zone kWide[] = {{0, 0, 8, 12}, {8, 0, 4, 12}};
constexpr Zone kThirds[] = {{0, 0, 4, 12}, {4, 0, 4, 12}, {8, 0, 4, 12}};
constexpr Zone kMiddle[] = {{0, 0, 3, 12}, {3, 0, 6, 12}, {9, 0, 3, 12}};
constexpr Zone kStack[] = {{0, 0, 6, 12}, {6, 0, 6, 6}, {6, 6, 6, 6}};
constexpr Zone kQuarters[] = {{0, 0, 6, 6}, {6, 0, 6, 6}, {0, 6, 6, 6}, {6, 6, 6, 6}};
constexpr std::span<const Zone> kLayouts[] = {kHalves, kWide, kThirds, kMiddle, kStack, kQuarters};

[[nodiscard]] constexpr int part(int from, int length, int twelfths) noexcept {
    return from + static_cast<int>(static_cast<long long>(length) * twelfths / kParts);
}

} // namespace

std::span<const std::span<const Zone>> layouts() noexcept {
    return kLayouts;
}

Box zone_box(Zone zone, Box area, bool upright_screen) noexcept {
    if (upright_screen) {
        zone = {zone.y, zone.x, zone.h, zone.w};
    }
    return {part(area.left, area.width(), zone.x), part(area.top, area.height(), zone.y), part(area.left, area.width(), zone.x + zone.w),
        part(area.top, area.height(), zone.y + zone.h)};
}

Box with_borders(Box target, Box window, Box seen) noexcept {
    // an edge that reports nonsense (a window that is not drawn yet) is taken as no border
    const auto border = [](int width) noexcept { return width >= 0 && width <= 64 ? width : 0; };
    return {target.left - border(seen.left - window.left), target.top - border(seen.top - window.top), target.right + border(window.right - seen.right),
        target.bottom + border(window.bottom - seen.bottom)};
}

bool picker_wanted(Point pointer, Box area, int reach) noexcept {
    return pointer.x >= area.left && pointer.x < area.right && pointer.y < area.top + reach;
}

Picker picker_for(Box area, int unit_percent, bool upright_screen) {
    const auto len = [unit_percent](int units) noexcept { return units * unit_percent / 100; };
    // the small pictures have the screen's own lie: wide ones for a wide screen
    const int tile_w = upright_screen ? len(60) : len(96), tile_h = upright_screen ? len(96) : len(60), pad = len(12), between = len(3);
    const int count = static_cast<int>(std::size(kLayouts));
    Picker out;
    const int width = pad + count * (tile_w + pad), height = tile_h + 2 * pad;
    const int left = area.left + (area.width() - width) / 2, top = area.top + pad;
    out.box = {left, top, left + width, top + height};
    for (int i = 0; i < count; ++i) {
        Tile tile;
        const int x = left + pad + i * (tile_w + pad);
        tile.box = {x, top + pad, x + tile_w, top + pad + tile_h};
        for (const Zone zone : kLayouts[static_cast<std::size_t>(i)]) {
            Box inner = zone_box(zone, tile.box, upright_screen);
            // half the gap off each side that meets another zone
            inner.left += inner.left > tile.box.left ? between - between / 2 : 0;
            inner.top += inner.top > tile.box.top ? between - between / 2 : 0;
            inner.right -= inner.right < tile.box.right ? between / 2 : 0;
            inner.bottom -= inner.bottom < tile.box.bottom ? between / 2 : 0;
            tile.zones.push_back(inner);
        }
        out.tiles.push_back(std::move(tile));
    }
    return out;
}

std::optional<Hit> hit(const Picker& picker, Point pointer) noexcept {
    for (std::size_t i = 0; i < picker.tiles.size(); ++i) {
        const Tile& tile = picker.tiles[i];
        if (!tile.box.holds(pointer)) {
            continue;
        }
        std::optional<Hit> best;
        long long best_distance = 0;
        for (std::size_t z = 0; z < tile.zones.size(); ++z) {
            const Box& zone = tile.zones[z];
            const long long dx = pointer.x < zone.left ? zone.left - pointer.x : pointer.x >= zone.right ? pointer.x - zone.right + 1 : 0;
            const long long dy = pointer.y < zone.top ? zone.top - pointer.y : pointer.y >= zone.bottom ? pointer.y - zone.bottom + 1 : 0;
            const long long distance = dx * dx + dy * dy;
            if (!best || distance < best_distance) {
                best = Hit{i, z};
                best_distance = distance;
            }
        }
        return best;
    }
    return std::nullopt;
}

} // namespace wincpp::snap
