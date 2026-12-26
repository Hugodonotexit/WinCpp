// What Windows' package services do for the Apps pages: the user's Store apps, and winget, Microsoft's package tool.
// Each waits for Windows, some for minutes: never on the window's thread.
#pragma once
#include <filesystem>
#include <string>
#include <vector>

#include <wincpp/result.h>

#include "setapps.h"

namespace wincpp::settings {

/// The Store apps of this user that show in the Start menu and may be removed.
std::vector<StoreApp> store_apps();
/// Removes one for this user, with what it has saved.
Result<void> remove_store_app(const std::wstring& package);

/// Where winget is; empty when this PC does not have it.
std::filesystem::path winget();
/// `arguments` from search_arguments(). No package found is an empty list.
Result<std::vector<Package>> search_packages(const std::wstring& arguments);
/// `arguments` from install_arguments(). The value is winget's exit code. It goes on when this program ends.
Result<unsigned long> install_package(const std::wstring& arguments);

} // namespace wincpp::settings
