// The registry as the editor sees it: keys by their full path ("HKEY_CURRENT_USER\Software\X"), all five roots.
// The functions return Win32 error codes (0 = done), which the window shows as they are.
#pragma once
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>

#include <wil/resource.h>

#include "values.h"

namespace wincpp::regedit {

struct Value {
    std::wstring name;
    DWORD type = REG_NONE;
    Bytes data;
};

std::span<const std::wstring_view> roots() noexcept;

LSTATUS open(std::wstring_view path, REGSAM access, wil::unique_hkey& key);
/// Sorted without regard to case. Empty when the key cannot be read.
std::vector<std::wstring> subkeys(std::wstring_view path);
std::vector<Value> values(std::wstring_view path);

LSTATUS set_value(std::wstring_view path, std::wstring_view name, DWORD type, const Bytes& data);
LSTATUS delete_value(std::wstring_view path, std::wstring_view name);
/// Writes the new name first; the old one goes only after that worked.
LSTATUS rename_value(std::wstring_view path, const Value& value, std::wstring_view new_name);
LSTATUS delete_key(std::wstring_view path);
LSTATUS rename_key(std::wstring_view path, std::wstring_view new_name);
/// `created` is false when the key was already there.
LSTATUS create_key(std::wstring_view parent, std::wstring_view name, bool& created);

/// Through reg.exe, which writes and reads the .reg format exactly as Windows' own editor does.
bool export_key(std::wstring_view path, const std::filesystem::path& file);
bool import_file(const std::filesystem::path& file);
/// Exports the key to a new file under %LOCALAPPDATA%\WinCpp\regedit-backups. False = no backup, so do not delete.
bool backup(std::wstring_view path);

/// Who may do what with the key, one account per line.
LSTATUS list_permissions(std::wstring_view path, std::wstring& out);
enum class Grant { read, full, remove };
LSTATUS change_permissions(std::wstring_view path, std::wstring_view account, Grant grant);

} // namespace wincpp::regedit
