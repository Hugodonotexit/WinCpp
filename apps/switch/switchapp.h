// The window switcher as a part of a program: its start, which wincpp-switch.exe calls, and so does the exe that runs the
// programs waiting in the background as one process (wincpp/together.h).
#pragma once
#include <windows.h>

namespace wincpp::switcher {

/// What wWinMain was: reads the options, makes the window, waits in together::loop().
int start(HINSTANCE instance, const wchar_t* arguments);

} // namespace wincpp::switcher
