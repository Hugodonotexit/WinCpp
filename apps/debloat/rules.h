// What debloat changes: the groups and their lists. Pure data and rules with tests; nothing here calls Windows.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/text.h>

namespace wincpp::debloat {

enum class Group { base, updaters, defender, ntfs, dns, background, vbs, search };

/// "updaters", "defender", "ntfs", "dns", "background", "vbs", "search". The base group has no name on the command line.
std::optional<Group> parse_group(std::wstring_view name) noexcept;
/// The group's journal file name. All start with kJournalPrefix: the installer undoes them when debloat is uninstalled.
std::wstring journal_name(Group group);
inline constexpr std::wstring_view kJournalPrefix = L"tweaks-";

struct ServiceItem {
    std::wstring_view name;
    Text why;
};
struct RegItem {
    std::wstring_view key, value;
    std::uint32_t data;
    Text why;
};
/// Services the group disables, and DWORD values it sets.
std::span<const ServiceItem> services(Group group) noexcept;
std::span<const RegItem> registry(Group group) noexcept;

/// A scheduled task of a third-party updater (browsers excluded: a browser must patch itself quickly).
bool is_updater_task(std::wstring_view task_path);
inline constexpr std::wstring_view kWingetTask = LR"(\WinCpp\Update apps)";

/// Compilers whose reads Defender does not need to scan again and again.
std::span<const std::wstring_view> defender_processes() noexcept;
/// The "path" entries of Steam's libraryfolders.vdf (backslashes are escaped there).
std::vector<std::wstring> parse_vdf_paths(std::string_view vdf);

inline constexpr std::string_view kHostsBegin = "# >>> WinCpp DNS block >>>";
inline constexpr std::string_view kHostsEnd = "# <<< WinCpp DNS block <<<";
/// One "0.0.0.0 domain" line per blocked ad or tracker domain.
std::string hosts_body();
std::size_t hosts_count() noexcept;

} // namespace wincpp::debloat
