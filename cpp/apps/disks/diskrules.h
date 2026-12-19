// The disk tool's rules that touch no disk: which volumes may be destroyed, what a typed size or letter means, and
// the exact Storage commands that are run. Only numbers and a checked letter ever go into a command.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace wincpp::disks {

/// "d", " D: " -> "D:\". A and B are left alone; anything else is nothing.
std::optional<std::wstring> mount_point(std::wstring_view typed);

/// The letter of a volume that may be formatted, deleted or resized: mounted as exactly "D:\", and neither the
/// system drive (`system`, "C:") nor the drive holding this program (`exe`, its full path).
std::optional<wchar_t> destructible(std::wstring_view mount, std::wstring_view system, std::wstring_view exe);

/// "12,5" or "12.5" gigabytes -> bytes. Digits and one separator only, from 0.01 up to ten million.
std::optional<std::uint64_t> gigabytes(std::wstring_view typed);

/// Does the typed text confirm the letter (any case, spaces around it allowed)?
bool confirms(std::wstring_view typed, wchar_t letter) noexcept;

std::wstring remove_command(wchar_t letter);
std::wstring resize_command(wchar_t letter, std::uint64_t bytes);
/// A new NTFS volume in free space of the disk; no size = all of the free space.
std::wstring create_command(unsigned disk, std::optional<std::uint64_t> bytes);
/// The arguments for powershell.exe that run one of the commands above; the exit code is 1 when it failed.
std::wstring powershell_arguments(std::wstring_view command);
/// What a failed command printed, as one line to show: Windows' own reason. Empty when it printed nothing.
std::wstring failure_reason(std::wstring_view printed);

} // namespace wincpp::disks
