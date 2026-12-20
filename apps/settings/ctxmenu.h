// The extensions in Explorer's right-click menu and the user's list of blocked ones. Only the user's own list
// (HKCU) is written, so switching a row back on undoes the change completely.
#pragma once
#include <vector>

#include "setmenu.h"

namespace wincpp::settings {

/// Every handler once, by name. Those blocked for all users are left out: they cannot be switched on from here.
std::vector<MenuEntry> menu_entries();
/// The value is the Windows error code, 0 on success. Explorer reads the list when it starts.
unsigned long set_menu_entry(const std::wstring& clsid, bool on);

} // namespace wincpp::settings
