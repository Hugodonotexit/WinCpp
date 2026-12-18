// Microsoft Defender's scan exclusions through its WMI provider (what Add-MpPreference talks to), without PowerShell.
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp::defender {

enum class Kind { path, process };

struct Exclusions {
    std::vector<std::wstring> paths, processes;
    bool visible = true; // false: Windows does not show them to this user (not elevated, or hidden by policy)
};

/// Fails when Defender is not there (removed, or another antivirus took its place).
Result<Exclusions> exclusions();
Result<void> add(Kind kind, std::wstring_view value);
Result<void> remove(Kind kind, std::wstring_view value);

/// Whether `list` has `value` (any case).
bool contains(const std::vector<std::wstring>& list, std::wstring_view value);

} // namespace wincpp::defender
