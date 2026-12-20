// What the task manager asks of Windows and does to processes.
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "procs.h"

namespace wincpp::taskmgr {

/// Every process now; empty when Windows refuses the query.
std::vector<Sample> snapshot();
/// 100 ns since the system started, for the time between two snapshots.
std::uint64_t now_ticks() noexcept;
unsigned core_count() noexcept;
/// Used physical memory in percent.
unsigned memory_percent() noexcept;
/// The decimal separator of the user's regional settings.
wchar_t decimal_point() noexcept;

/// The full path of a process's exe; nothing for a protected process.
std::optional<std::wstring> exe_path(std::uint32_t pid);
/// Top-level windows that have stopped answering: the pid and the title of each.
std::vector<std::pair<std::uint32_t, std::wstring>> hung_windows();

/// The account a process runs as ("PC\\name"); nothing for a process Windows does not let us look into.
std::optional<std::wstring> process_user(std::uint32_t pid);

/// The file of the App history page; nothing when the user's data folder is not known.
std::optional<std::filesystem::path> history_path();
/// Adds text to the end of a file, creating it (and its folder) when it is not there.
bool append_text(const std::filesystem::path& file, std::string_view text) noexcept;
/// Seconds since 1970 UTC.
std::int64_t unix_now() noexcept;
/// The user's short local date and time for such a moment.
std::wstring local_time_text(std::int64_t unix_seconds);

/// Ends the process. The value is the Windows error code, 0 on success.
unsigned long end_process(std::uint32_t pid) noexcept;
/// The priority class of a process now; nothing when Windows does not let us ask.
std::optional<unsigned long> priority_of(std::uint32_t pid) noexcept;
/// `priority_class` is one of Windows' *_PRIORITY_CLASS values.
unsigned long set_priority(std::uint32_t pid, unsigned long priority_class) noexcept;

} // namespace wincpp::taskmgr
