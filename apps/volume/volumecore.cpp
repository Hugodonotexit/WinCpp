#include "volumecore.h"

#include <algorithm>

namespace wincpp::volume {

namespace {

constexpr int kStep = 2, kWidth = 260, kHeight = 48, kAbove = 24;
constexpr std::uint64_t kSettle = 3000; // a laptop changes its brightness by itself right after such a change

} // namespace

Level after(Level now, Key key) noexcept {
    const int percent = std::clamp(now.percent, 0, 100);
    switch (key) {
    case Key::up:
        return {std::min(percent - percent % kStep + kStep, 100), false};
    case Key::down:
        return {std::max((percent + kStep - 1) / kStep * kStep - kStep, 0), now.muted};
    case Key::mute:
        break;
    }
    return {percent, !now.muted};
}

Box window_box(Box area, int scale) noexcept {
    const int width = std::min(kWidth * scale / 100, area.right - area.left), height = kHeight * scale / 100;
    const int left = area.left + (area.right - area.left - width) / 2;
    const int bottom = area.bottom - kAbove * scale / 100;
    return {left, bottom - height, left + width, bottom};
}

Parts parts(int width, int height, int percent, int scale) noexcept {
    const auto px = [scale](int v) { return v * scale / 100; };
    const int middle = height / 2, thick = std::max(px(4), 2);
    Parts out;
    out.icon = {px(8), 0, px(44), height};
    out.number = {width - px(50), 0, width - px(10), height};
    out.track = {px(50), middle - thick / 2, out.number.left - px(6), middle - thick / 2 + thick};
    out.filled = out.track;
    out.filled.right = out.track.left + (out.track.right - out.track.left) * std::clamp(percent, 0, 100) / 100;
    return out;
}

bool show_brightness(const Moment& m) noexcept {
    return !m.first && !m.explorer && !m.own_slider && (m.power == 0 || m.now - m.power >= kSettle);
}

} // namespace wincpp::volume
