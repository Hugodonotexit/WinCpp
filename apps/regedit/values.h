// The registry editor's rules that need no registry: how a value reads and is typed back, the search order,
// which keys may never be deleted. Pure functions with tests.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wincpp::regedit {

using Bytes = std::vector<std::uint8_t>;

/// "REG_SZ", "REG_DWORD", ...; "?" for a type Windows does not name.
std::wstring_view type_name(std::uint32_t type) noexcept;

/// Data as the text the edit box takes back (see parse()): strings as they are, a multi-string with | between its
/// lines, numbers as 0x.., anything else as hex pairs.
std::wstring show(std::uint32_t type, const Bytes& data);
/// The typed text back to bytes. Numbers: decimal or 0x..; binary: hex pairs; multi-string: lines split by |.
std::optional<Bytes> parse(std::uint32_t type, std::wstring_view typed);
/// What a new value of this type starts as.
Bytes empty_value(std::uint32_t type);

/// How many levels below its root a key is: "HKEY_CURRENT_USER\Software\X" is 2.
std::size_t depth(std::wstring_view path) noexcept;
/// Roots and their first level (SOFTWARE, SYSTEM, ...) are never deleted or renamed.
bool may_remove(std::wstring_view path) noexcept;
/// The last part of a path.
std::wstring_view leaf(std::wstring_view path) noexcept;
/// A name a new key or a renamed one may take.
bool valid_key_name(std::wstring_view name) noexcept;

/// The path as the security functions spell it: "MACHINE\SOFTWARE\X" for "HKEY_LOCAL_MACHINE\SOFTWARE\X".
std::wstring security_object(std::wstring_view path);

std::wstring lower(std::wstring_view text);

/// (key path, value name if the match is a value).
using Hit = std::pair<std::wstring, std::optional<std::wstring>>;

/// Depth-first search through key names, value names and data. It keeps its place, so "find next" goes on.
class Search {
public:
    using Subkeys = std::function<std::vector<std::wstring>(const std::wstring&)>;
    /// (name, shown data) of one key's values.
    using Values = std::function<std::vector<std::pair<std::wstring, std::wstring>>(const std::wstring&)>;

    /// `stack`: the keys to walk, the first one to visit last.
    Search(std::wstring_view needle, std::vector<std::wstring> stack);

    /// The next match. No value at the end of the registry or when `stop` was set.
    std::optional<Hit> step(const Subkeys& subkeys, const Values& values, const std::atomic<bool>& stop);

private:
    std::vector<std::wstring> stack_; // keys still to visit, next one last
    std::vector<Hit> found_; // matching values of the last visited key not handed out yet, next one last
    std::wstring needle_;
};

} // namespace wincpp::regedit
