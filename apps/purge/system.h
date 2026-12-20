// What purge asks of Windows: the installed and provisioned Store apps, scheduled tasks, the OneDrive and Edge uninstallers.
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp::purge {

struct App {
    std::wstring full_name; // name, version, architecture, publisher: what an installed package is removed by
    std::wstring family_name; // name and publisher: what a provisioned package is removed by
    std::wstring name;
    bool provisioned = false; // kept in the Windows image for new users
};

struct Found {
    std::vector<App> apps; // only the junk (junk.h)
    bool all_users = false; // false: not elevated, so only this user's installed apps were seen
};

/// Starts COM for this thread. Call once before the functions below.
void init();

Result<Found> find_apps();
Result<void> remove_app(const App& app);

bool task_exists(std::wstring_view path);
Result<void> delete_task(std::wstring_view path);

std::optional<std::filesystem::path> onedrive_setup();
/// The setup.exe of the newest Edge version installed.
std::optional<std::filesystem::path> edge_setup();

} // namespace wincpp::purge
