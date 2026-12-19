// The right-click menu page without Windows: the COM extensions programs add to Explorer's menu. Windows skips
// one whose class id is listed under "Shell Extensions\\Blocked".
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::settings {

/// The data of the values this program writes into the user's Blocked list, so that uninstalling WinCpp removes
/// exactly those and leaves the user's own blocks alone (see installer/install.cpp).
inline constexpr wchar_t kBlockedMark[] = L"WinCpp";
inline constexpr wchar_t kBlockedKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Blocked";

/// A handler's class id, in capitals: the key's default value when that is one, else the key's own name.
std::optional<std::wstring> clsid_of(std::wstring_view key, std::optional<std::wstring_view> value);

struct MenuEntry {
    std::wstring name, clsid;
    bool on = true;
};
/// By name without regard to case.
void sort_entries(std::vector<MenuEntry>& entries);

} // namespace wincpp::settings
