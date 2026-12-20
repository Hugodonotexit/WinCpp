// The Services and Startup pages without Windows: what a row shows, and the "approved" value by which Windows
// itself remembers that a startup entry is switched off.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "procs.h"

namespace wincpp::taskmgr {

struct Service {
    std::wstring name, display;
    std::uint32_t pid = 0;
    bool running = false;
};

/// Where a startup entry comes from, in the order of the page's sources.
enum class Source { run_user, run_machine, run_machine_32, folder_user, folder_machine };
inline constexpr std::size_t kSourceCount = 5;

struct StartupItem {
    std::wstring name;    // the registry value's name, or the file's name in a Startup folder
    std::wstring command; // what runs
    Source source = Source::run_user;
    bool enabled = true;
};

/// Entries for all users are changed in HKLM, which needs administrator rights.
bool needs_admin(Source source) noexcept;
/// The subkey of ...\Explorer\StartupApproved that holds the switch of this source's entries.
std::wstring_view approved_key(Source source) noexcept;

/// The first byte of an entry's StartupApproved value says whether it runs: odd = switched off. No value = it runs.
bool approval_enabled(std::optional<std::uint8_t> first_byte) noexcept;
/// The value Windows writes: the flag (2 on, 3 off), and the time it was switched off.
std::array<std::uint8_t, 12> approval_value(bool enabled, std::uint64_t filetime) noexcept;

/// The words the rows need, in the user's language.
struct Words {
    std::wstring running, stopped, enabled, disabled;
    std::array<std::wstring, kSourceCount> sources;
};

std::vector<Row> service_rows(std::span<const Service> services, const Words& words);
std::vector<Row> startup_rows(std::span<const StartupItem> items, const Words& words);
/// The key of a startup row, and the item it stands for.
std::wstring startup_key(const StartupItem& item);

} // namespace wincpp::taskmgr
