// The user's calendar as Windows keeps it: the appointments of the accounts added to Windows. Read only.
#pragma once
#include <vector>

#include <windows.h>

#include "panelcore.h"

namespace wincpp::panel::events {

/// Reads the events that touch `month`, off the window's thread, and posts `message` to `window` when they are
/// there, with the month in wparam (year * 16 + month). A calendar that cannot be read gives none.
void ask(HWND window, UINT message, Month month);
/// What the last finished reading of `month` found; nothing when the last one was of another month.
std::vector<Event> take(Month month);

[[nodiscard]] constexpr WPARAM ticket(Month month) noexcept {
    return static_cast<WPARAM>(month.year) * 16 + static_cast<WPARAM>(month.month);
}

} // namespace wincpp::panel::events
