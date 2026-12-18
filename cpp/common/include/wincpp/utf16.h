// UTF-8 <-> UTF-16. Windows APIs get std::wstring; files and pipes hold UTF-8.
#pragma once
#include <string>
#include <string_view>

namespace wincpp {

/// Invalid UTF-8 becomes U+FFFD.
std::wstring to_wide(std::string_view utf8);
/// A lone surrogate becomes U+FFFD.
std::string to_utf8(std::wstring_view wide);
/// Ordinal comparison that ignores case, as the registry and NTFS compare names.
bool iequals(std::wstring_view a, std::wstring_view b) noexcept;

} // namespace wincpp
