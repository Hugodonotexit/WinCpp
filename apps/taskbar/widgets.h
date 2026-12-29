// The texts extensions put on the bar. Each widget is a program of its own that writes lines; the bar shows the last
// one. The programs end with the taskbar, also when it is ended by force.
#pragma once
#include <string>
#include <vector>

#include <windows.h>

namespace wincpp::taskbar::widgets {

struct Shown {
    std::wstring text, name;
};

/// Starts the widgets of the extensions that are on, and ends those that are not any more. `bar` gets `message`
/// when a text changed. To be called again when the settings changed: what stays the same goes on running.
void load(HWND bar, UINT message);
/// Those that have a text.
const std::vector<Shown>& shown();
/// Reads the texts the programs wrote; for `message`. True when they changed.
bool take();
/// A click on the one at this place of shown().
void click(std::size_t at);
void end();

} // namespace wincpp::taskbar::widgets
