// Windows Update through the Windows Update Agent (its documented COM interfaces): look for updates, download and
// install them. Both take minutes and must run on a worker thread. Installing needs administrator rights.
#pragma once
#include <string>
#include <vector>

#include "setsecurity.h"

namespace wincpp::settings {

struct UpdateCheck {
    bool ok = false;
    bool denied = false;       // administrator rights are needed
    std::wstring error;        // Windows' code when it failed otherwise
    std::vector<Update> found; // not installed, not hidden; drivers and firmware too
};
UpdateCheck check_updates();

enum class Installed { done, restart_needed, nothing_to_do, failed };
struct InstallRun {
    Installed outcome = Installed::failed;
    bool denied = false;
    std::wstring error;
    std::vector<std::wstring> ids; // what was installed
};
/// Searches again, then downloads and installs what `wanted` takes (see setsecurity.h). Licence terms of the
/// updates are accepted, as Windows Update does when it installs by itself.
InstallRun install_updates(bool picked, const std::vector<std::wstring>& picks);

/// What Windows Update did, newest first; from its own record, without asking the internet.
struct PastUpdate {
    std::wstring title, date;
    bool ok = false;
};
std::vector<PastUpdate> past_updates(long most);

} // namespace wincpp::settings
