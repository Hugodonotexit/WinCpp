// Where a program puts the window it opens: in the middle of the monitor the user is on, never hanging off it.
#pragma once
#include <cstddef>
#include <span>

namespace wincpp::ui {

struct Place {
    int x, y, w, h;
};
struct Area {
    int left, top, w, h;
};

/// `w` x `h` centred on the work area with a margin from every edge; asked for more than fits, the window is made
/// as large as the margin allows.
Place fit(Area work, int w, int h) noexcept;
/// fit() on the work area of the monitor under the pointer.
Place centered(int w, int h) noexcept;

/// How many of a row of buttons, from the first, fit into `available` with `gap` between them. When not all
/// fit, room for one more button of `more` (the one that opens the rest) is kept at the end.
std::size_t fitting(std::span<const int> widths, int available, int gap, int more) noexcept;

/// The knob of a scroll bar a program draws itself: where it starts and how long it is, in a track `track` long,
/// for `content` seen through `view` of it from `scroll` on. No knob (length 0) when all of it is in view.
struct Knob {
    int start = 0, length = 0;
};
Knob scroll_knob(int scroll, int content, int view, int track, int least) noexcept;
/// The scroll position that puts the knob's start at `start`: what a drag of the knob asks for.
int scroll_of_knob(int start, int content, int view, int track, int least) noexcept;

} // namespace wincpp::ui
