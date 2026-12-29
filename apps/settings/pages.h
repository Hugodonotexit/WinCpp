// The rows that come from Windows' many smaller places: the table of quick.cpp, tools that open, the pages Notifications, Printers and devices,
// Default apps, Accounts, Gaming, Accessibility, Privacy and Recovery, and what they add to the older pages. The window
// (main.cpp) puts these rows under its own and hands clicks on them back.
#pragma once
#include <string>
#include <vector>

#include <windows.h>

#include "setmodel.h"

namespace wincpp::settings {

/// Every row made here has an id from this one on.
inline constexpr unsigned kMoreFirst = 100000;
/// Posted to the window when something read or done off its thread is ready: hand it to more_done() and show the page again.
inline constexpr UINT kMoreDone = WM_APP + 40;
/// Posted by the thread that talks to the screens: their brightness.
inline constexpr UINT kMoreBright = WM_APP + 41;

/// The rows for `page`, in groups with their headers. `point` is the user's decimal mark.
std::vector<Row> more_rows(Page page, wchar_t point);
/// The page was opened: starts reading what takes longer.
void more_opened(HWND main, Page page);
/// A page to open instead, when the row leads to one.
std::optional<Page> more_link(unsigned id) noexcept;
/// Shows its own lists, questions and errors.
void more_clicked(HWND main, Page page, unsigned id, POINT at);
/// Asks about an extension of the store and installs it, as a click on the Extensions page does.
void more_install(HWND main, const std::string& id);
void more_slid(Page page, unsigned id, float level);
/// For kMoreDone and kMoreBright.
void more_done(HWND main, UINT message, WPARAM wp, LPARAM lp);
/// Whether a worker still runs that cannot be stopped.
bool more_busy() noexcept;
/// Ends the workers that can be stopped. The window is closing.
void more_end();
/// What the search box finds of all this. `place` is left empty: the window names the page.
std::vector<Setting> more_settings();

} // namespace wincpp::settings
