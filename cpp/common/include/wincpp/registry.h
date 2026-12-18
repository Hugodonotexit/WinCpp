// Registry values without reg.exe. A key is written as "HKLM\SOFTWARE\..." (HKLM, HKCU, HKCR, HKU or the long names);
// always the 64-bit view. A value name of "" is the key's default value.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp {

/// A value exactly as the registry stores it, so that any type can be put back byte for byte.
struct RegValue {
    std::uint32_t type = 0;
    std::vector<std::uint8_t> data;
    bool operator==(const RegValue&) const = default;
};

RegValue reg_sz(std::wstring_view text);
RegValue reg_dword(std::uint32_t value);
std::optional<std::wstring> reg_as_string(const RegValue& value);
std::optional<std::uint32_t> reg_as_dword(const RegValue& value);

/// No value when the key or the value does not exist.
Result<std::optional<RegValue>> reg_read(std::wstring_view key, std::wstring_view name);
/// Creates the key when needed.
Result<void> reg_write(std::wstring_view key, std::wstring_view name, const RegValue& value);
/// A value that is not there is already deleted.
Result<void> reg_delete_value(std::wstring_view key, std::wstring_view name);

Result<bool> reg_key_exists(std::wstring_view key);
/// Deletes a key that has no values and no subkeys; leaves any other alone.
Result<void> reg_delete_key_if_empty(std::wstring_view key);
/// Deletes a key with everything under it.
Result<void> reg_delete_tree(std::wstring_view key);

} // namespace wincpp
