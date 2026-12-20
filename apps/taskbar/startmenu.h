// The Start menu of the taskbar: the programs of the Start-menu folders with a box to find one, and the ways to
// lock, sleep, restart and shut down.
#pragma once
#include <string>
#include <vector>

#include <windows.h>

namespace wincpp::taskbar::start {

/// A program pinned to the bar: the Windows 11 look shows them as a grid over the list.
struct Pinned {
    std::wstring path, name;
};
void set_pins(std::vector<Pinned> pins);

/// Opens the menu at the bar's left end, or closes it when it is open.
void toggle(HWND bar);

} // namespace wincpp::taskbar::start
