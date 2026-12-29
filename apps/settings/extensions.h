// The Extensions page: what others made for WinCpp, and getting more of it from GitHub. pages.cpp shows these rows and
// hands clicks on them back.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include <windows.h>

#include "setmodel.h"

namespace wincpp::settings {

/// How many ids the rows may take from `first` on.
inline constexpr unsigned kExtensionIds = 5000;
/// Runs its argument off the window's thread; what that gives back runs on the window's thread.
using Later = std::function<void(HWND, std::function<std::function<void(HWND)>()>)>;

std::vector<Row> extension_rows(unsigned first);
/// `index`: the row's id without `first`.
void extension_clicked(HWND main, unsigned index, const Later& later);
/// Fetches what `typed` names (ext::prepare), then asks and installs.
void extension_get(HWND main, std::wstring typed, const Later& later);
/// The name of the extension's look in use; empty for a style of our own.
std::wstring extension_look();

} // namespace wincpp::settings
