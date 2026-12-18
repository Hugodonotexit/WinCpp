#include <wincpp/registry.h>

#include <cstring>

#include <windows.h>

#include <wil/resource.h>

#include <wincpp/text.h>
#include <wincpp/utf16.h>

namespace wincpp {

namespace {

struct Split {
    HKEY root = nullptr;
    std::wstring sub;
};

std::optional<Split> split(std::wstring_view key) {
    const std::size_t slash = key.find(L'\\');
    const std::wstring_view head = key.substr(0, slash);
    Split out;
    if (iequals(head, L"HKLM") || iequals(head, L"HKEY_LOCAL_MACHINE")) {
        out.root = HKEY_LOCAL_MACHINE;
    } else if (iequals(head, L"HKCU") || iequals(head, L"HKEY_CURRENT_USER")) {
        out.root = HKEY_CURRENT_USER;
    } else if (iequals(head, L"HKCR") || iequals(head, L"HKEY_CLASSES_ROOT")) {
        out.root = HKEY_CLASSES_ROOT;
    } else if (iequals(head, L"HKU") || iequals(head, L"HKEY_USERS")) {
        out.root = HKEY_USERS;
    } else {
        return std::nullopt;
    }
    if (slash != std::wstring_view::npos) {
        out.sub = key.substr(slash + 1);
    }
    return out;
}

Error bad_key(std::wstring_view key) {
    return Error{tf<Text::reg_bad_key>(key)};
}

Error failed(std::wstring_view key, std::wstring_view name, LSTATUS status) {
    return Error{tf<Text::reg_failed>(key, name, static_cast<unsigned long>(status))};
}

bool missing(LSTATUS status) noexcept {
    return status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND;
}

} // namespace

RegValue reg_sz(std::wstring_view text) {
    RegValue value{REG_SZ, {}};
    value.data.resize((text.size() + 1) * sizeof(wchar_t)); // with the terminating zero
    std::memcpy(value.data.data(), text.data(), text.size() * sizeof(wchar_t));
    return value;
}

RegValue reg_dword(std::uint32_t number) {
    RegValue value{REG_DWORD, {}};
    value.data.resize(sizeof(number));
    std::memcpy(value.data.data(), &number, sizeof(number));
    return value;
}

std::optional<std::wstring> reg_as_string(const RegValue& value) {
    if ((value.type != REG_SZ && value.type != REG_EXPAND_SZ) || value.data.size() % sizeof(wchar_t) != 0) {
        return std::nullopt;
    }
    std::wstring text(value.data.size() / sizeof(wchar_t), L'\0');
    std::memcpy(text.data(), value.data.data(), value.data.size());
    while (!text.empty() && text.back() == L'\0') {
        text.pop_back();
    }
    return text;
}

std::optional<std::uint32_t> reg_as_dword(const RegValue& value) {
    if (value.type != REG_DWORD || value.data.size() != sizeof(std::uint32_t)) {
        return std::nullopt;
    }
    std::uint32_t number = 0;
    std::memcpy(&number, value.data.data(), sizeof(number));
    return number;
}

Result<std::optional<RegValue>> reg_read(std::wstring_view key, std::wstring_view name) {
    const auto where = split(key);
    if (!where) {
        return bad_key(key);
    }
    wil::unique_hkey handle;
    LSTATUS status = RegOpenKeyExW(where->root, where->sub.c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &handle);
    if (missing(status)) {
        return std::optional<RegValue>{};
    }
    if (status != ERROR_SUCCESS) {
        return failed(key, name, status);
    }
    const std::wstring name_z(name);
    RegValue value;
    DWORD type = 0, size = 0;
    status = RegQueryValueExW(handle.get(), name_z.c_str(), nullptr, &type, nullptr, &size);
    while (status == ERROR_SUCCESS || status == ERROR_MORE_DATA) {
        value.data.resize(size);
        status = RegQueryValueExW(handle.get(), name_z.c_str(), nullptr, &type, value.data.data(), &size);
        if (status == ERROR_SUCCESS) {
            value.type = type;
            value.data.resize(size);
            return std::optional<RegValue>(std::move(value));
        }
    }
    if (missing(status)) {
        return std::optional<RegValue>{};
    }
    return failed(key, name, status);
}

Result<void> reg_write(std::wstring_view key, std::wstring_view name, const RegValue& value) {
    const auto where = split(key);
    if (!where) {
        return bad_key(key);
    }
    wil::unique_hkey handle;
    LSTATUS status = RegCreateKeyExW(where->root, where->sub.c_str(), 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &handle, nullptr);
    if (status == ERROR_SUCCESS) {
        const std::wstring name_z(name);
        status = RegSetValueExW(handle.get(), name_z.c_str(), 0, value.type, value.data.data(), static_cast<DWORD>(value.data.size()));
    }
    if (status != ERROR_SUCCESS) {
        return failed(key, name, status);
    }
    return {};
}

Result<void> reg_delete_value(std::wstring_view key, std::wstring_view name) {
    const auto where = split(key);
    if (!where) {
        return bad_key(key);
    }
    wil::unique_hkey handle;
    LSTATUS status = RegOpenKeyExW(where->root, where->sub.c_str(), 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &handle);
    if (status == ERROR_SUCCESS) {
        const std::wstring name_z(name);
        status = RegDeleteValueW(handle.get(), name_z.c_str());
    }
    if (status != ERROR_SUCCESS && !missing(status)) {
        return failed(key, name, status);
    }
    return {};
}

Result<bool> reg_key_exists(std::wstring_view key) {
    const auto where = split(key);
    if (!where) {
        return bad_key(key);
    }
    wil::unique_hkey handle;
    const LSTATUS status = RegOpenKeyExW(where->root, where->sub.c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &handle);
    if (missing(status)) {
        return false;
    }
    if (status != ERROR_SUCCESS && status != ERROR_ACCESS_DENIED) { // a key we may not read still exists
        return failed(key, L"", status);
    }
    return true;
}

Result<void> reg_delete_key_if_empty(std::wstring_view key) {
    const auto where = split(key);
    if (!where) {
        return bad_key(key);
    }
    if (where->sub.empty()) {
        return {}; // never a root
    }
    DWORD subkeys = 0, values = 0;
    {
        wil::unique_hkey handle;
        LSTATUS status = RegOpenKeyExW(where->root, where->sub.c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &handle);
        if (missing(status)) {
            return {};
        }
        if (status == ERROR_SUCCESS) {
            status = RegQueryInfoKeyW(handle.get(), nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
        }
        if (status != ERROR_SUCCESS) {
            return failed(key, L"", status);
        }
    }
    if (subkeys != 0 || values != 0) {
        return {}; // somebody else keeps things here
    }
    const LSTATUS status = RegDeleteKeyExW(where->root, where->sub.c_str(), KEY_WOW64_64KEY, 0);
    if (status != ERROR_SUCCESS && !missing(status)) {
        return failed(key, L"", status);
    }
    return {};
}

Result<void> reg_delete_tree(std::wstring_view key) {
    const auto where = split(key);
    if (!where) {
        return bad_key(key);
    }
    if (where->sub.empty()) {
        return bad_key(key); // never a whole root
    }
    const LSTATUS status = RegDeleteTreeW(where->root, where->sub.c_str());
    if (status != ERROR_SUCCESS && !missing(status)) {
        return failed(key, L"", status);
    }
    return {};
}

} // namespace wincpp
