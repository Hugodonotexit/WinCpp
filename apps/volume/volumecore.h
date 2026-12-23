// What the volume bar decides without Windows: the next volume for a key, where the bar stands on the screen and
// what is drawn where in it, and whether a new brightness is one the person at the keys asked for.
#pragma once
#include <cstdint>

namespace wincpp::volume {

enum class Key { up, down, mute };

struct Level {
    int percent = 0; // 0..100
    bool muted = false;
    bool operator==(const Level&) const = default;
};
/// A step is 2, as in Windows, and lands on an even number. Louder also ends the mute; quieter leaves it.
Level after(Level now, Key key) noexcept;

struct Box {
    int left = 0, top = 0, right = 0, bottom = 0;
    bool operator==(const Box&) const = default;
};
/// The bar's parts, inside a window whose upper left corner is 0, 0.
struct Parts {
    Box icon, track, filled, number;
};
/// Bottom middle of the screen's working area, so above the taskbar. `scale` is 150 at 144 dpi.
Box window_box(Box area, int scale) noexcept;
Parts parts(int width, int height, int percent, int scale) noexcept;

/// What was going on when Windows told of a new brightness. Times are GetTickCount64's.
struct Moment {
    std::uint64_t now = 0;
    std::uint64_t power = 0;     // the last change of the power source or of the display (dimmed, on, off); 0: none
    bool first = false;          // the one Windows sends as soon as it is asked: how it is, not a change
    bool explorer = false;       // Explorer is the shell and shows its own
    bool own_slider = false;     // the quick panel or the settings are in front: their slider shows it already
};
bool show_brightness(const Moment& moment) noexcept;

} // namespace wincpp::volume
