#include "setmenu.h"

#include <algorithm>
#include <cwctype>

namespace wincpp::settings {

namespace {

std::wstring_view trimmed(std::wstring_view text) {
    while (!text.empty() && std::iswspace(text.front()) != 0) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::iswspace(text.back()) != 0) {
        text.remove_suffix(1);
    }
    return text;
}

/// "{8-4-4-4-12}" in hex digits: nothing else may become the name of a registry value.
bool is_clsid(std::wstring_view text) {
    if (text.size() != 38 || text.front() != L'{' || text.back() != L'}') {
        return false;
    }
    for (std::size_t i = 1; i < 37; ++i) {
        const bool dash = i == 9 || i == 14 || i == 19 || i == 24;
        if (dash ? text[i] != L'-' : std::iswxdigit(text[i]) == 0 || text[i] > 127) {
            return false;
        }
    }
    return true;
}

std::wstring folded(std::wstring text, bool upper) {
    std::transform(text.begin(), text.end(), text.begin(), [upper](wchar_t c) { return static_cast<wchar_t>(upper ? std::towupper(c) : std::towlower(c)); });
    return text;
}

} // namespace

std::optional<std::wstring> clsid_of(std::wstring_view key, std::optional<std::wstring_view> value) {
    for (const std::wstring_view candidate : {trimmed(value.value_or(L"")), trimmed(key)}) {
        if (is_clsid(candidate)) {
            return folded(std::wstring(candidate), true);
        }
    }
    return std::nullopt;
}

void sort_entries(std::vector<MenuEntry>& entries) {
    std::stable_sort(entries.begin(), entries.end(), [](const MenuEntry& a, const MenuEntry& b) { return folded(a.name, false) < folded(b.name, false); });
}

} // namespace wincpp::settings
