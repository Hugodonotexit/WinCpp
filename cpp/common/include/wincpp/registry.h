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

/// The names of a key's values and of its subkeys; both empty when the key does not exist.
Result<std::vector<std::wstring>> reg_value_names(std::wstring_view key);
Result<std::vector<std::wstring>> reg_subkeys(std::wstring_view key);

/// "HKCU\X" as "HKU\<sid>\X"; any other key, and any key with an empty SID, as it is.
std::wstring user_key(std::wstring_view key, std::wstring_view sid);
/// The SID of the user whose desktop this is, when that is not the user this process runs as: the case of an
/// elevation with another account's password, where HKCU would be the administrator's. Empty otherwise, and when it
/// cannot be told (no desktop shell runs).
std::wstring desktop_user_sid();
/// The SID of the user this process runs as; empty when Windows does not tell.
std::wstring current_user_sid();

Result<bool> reg_key_exists(std::wstring_view key);
/// Deletes a key that has no values and no subkeys; leaves any other alone.
Result<void> reg_delete_key_if_empty(std::wstring_view key);
/// Deletes a key with everything under it.
Result<void> reg_delete_tree(std::wstring_view key);

} // namespace wincpp
