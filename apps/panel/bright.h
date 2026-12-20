// The brightness of the screens: monitors that take commands over their cable (DDC/CI), or a laptop's own panel
// through Windows' WMI classes. Both wait for the hardware, so all of it runs on a thread of its own.
#pragma once
#include <windows.h>

namespace wincpp::panel::bright {

/// Starts the thread. `window` gets `message` (posted) once: wParam the brightness in percent, lParam 1; or
/// lParam 0 when no screen here can be dimmed.
void start(HWND window, UINT message);
/// Sets every screen that can be dimmed. Of several calls while the hardware is busy only the newest is carried out.
void set(int percent);
/// Ends the thread after what it is doing.
void stop();

} // namespace wincpp::panel::bright
