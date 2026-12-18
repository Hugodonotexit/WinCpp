// Where a program puts the window it opens: in the middle of the monitor the user is on, never hanging off it.
#pragma once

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

} // namespace wincpp::ui
