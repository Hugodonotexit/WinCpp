// What the task manager asks of Windows and does to processes.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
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
/// Ends the process. The value is the Windows error code, 0 on success.
unsigned long end_process(std::uint32_t pid) noexcept;
/// `priority_class` is one of Windows' *_PRIORITY_CLASS values.
unsigned long set_priority(std::uint32_t pid, unsigned long priority_class) noexcept;

} // namespace wincpp::taskmgr
