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
/// When the menu was last shut (GetTickCount64); 0: never.
ULONGLONG closed_at() noexcept;

/// Reads the list of Store apps on a thread of its own, so that the first opening does not wait for it. `bar` gets
/// apps_message() (posted) whenever a reading is done, and answers it with apps_came().
void warm(HWND bar);
UINT apps_message() noexcept;
/// A reading of the Store apps is done: an open menu lists what is new.
void apps_came();

} // namespace wincpp::taskbar::start
