// What the Boost page does to Windows. Everything here needs administrator rights and is put back by "turn off":
// a profile remembers what it stopped, the registry and task changes go through a journal, the tweak groups are
// those of wincpp-debloat. Uninstalling the task manager plays the journals back (installer/install.cpp).
#pragma once
#include <optional>
#include <string>

#include <windows.h>

#include "boost.h"

namespace wincpp::taskmgr::boost {

inline constexpr std::wstring_view kJournalPrefix = L"boost-";
inline constexpr std::wstring_view kProfileFile = L"boost-profile.txt"; // in the journal folder
inline constexpr std::wstring_view kWatchTask = LR"(\WinCpp\Memory watch)";

State state(Id id, bool elevated);
/// Starts turning a switch on or off on a thread of its own. When it has finished, `message` is posted to
/// `window` with a std::wstring* in the LPARAM that says what happened; the window deletes it.
/// A value: why it was not started.
std::optional<std::wstring> start(Id id, bool on, HWND window, UINT message);
/// wincpp-taskmgr --memwatch, started by the task of the "memory watch" switch: runs until the switch is off.
int memory_watch();

} // namespace wincpp::taskmgr::boost
