#include "ctxmenu.h"

#include <algorithm>

#include <windows.h>

#include <wincpp/registry.h>

namespace wincpp::settings {

namespace {

std::optional<std::wstring> text_value(const std::wstring& key, const std::wstring& name) {
    const auto read = reg_read(key, name);
    return read && read.value() ? reg_as_string(*read.value()) : std::nullopt;
}

bool blocked(const wchar_t* root, const std::wstring& clsid) {
    const auto read = reg_read(std::wstring(root) + L"\\" + kBlockedKey, clsid);
    return read && read.value().has_value();
}

} // namespace

std::vector<MenuEntry> menu_entries() {
    static constexpr const wchar_t* kRoots[] = {L"*", L"AllFilesystemObjects", L"Directory", L"Directory\\Background", L"Folder", L"Drive"};
    std::vector<MenuEntry> out;
    for (const wchar_t* root : kRoots) {
        const std::wstring base = std::wstring(L"HKCR\\") + root + L"\\shellex\\ContextMenuHandlers";
        const auto keys = reg_subkeys(base);
        if (!keys) {
            continue;
        }
        for (const std::wstring& key : keys.value()) {
            const auto value = text_value(base + L"\\" + key, L"");
            const auto clsid = clsid_of(key, value ? std::optional<std::wstring_view>(*value) : std::nullopt);
            if (!clsid || blocked(L"HKLM", *clsid) || std::any_of(out.begin(), out.end(), [&clsid](const MenuEntry& e) { return e.clsid == *clsid; })) {
                continue;
            }
            // the key's name says more than the class name ("7-Zip", not "7-Zip Shell Extension"); a bare class id needs the class name
            std::wstring name = key;
            if (key.starts_with(L'{')) {
                if (const auto class_name = text_value(L"HKCR\\CLSID\\" + *clsid, L""); class_name && !class_name->empty()) {
                    name = *class_name;
                }
            }
            out.push_back({std::move(name), *clsid, !blocked(L"HKCU", *clsid)});
        }
    }
    sort_entries(out);
    return out;
}

unsigned long set_menu_entry(const std::wstring& clsid, bool on) {
    if (!clsid_of(clsid, std::nullopt)) {
        return ERROR_INVALID_PARAMETER; // only a class id becomes a value's name
    }
    if (on) {
        const LSTATUS code = RegDeleteKeyValueW(HKEY_CURRENT_USER, kBlockedKey, clsid.c_str());
        return code == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : static_cast<unsigned long>(code);
    }
    return static_cast<unsigned long>(RegSetKeyValueW(HKEY_CURRENT_USER, kBlockedKey, clsid.c_str(), REG_SZ, kBlockedMark, sizeof(kBlockedMark)));
}

} // namespace wincpp::settings
