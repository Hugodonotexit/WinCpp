#include <wincpp/registry.h>

#include <cstring>

#include <windows.h>

#include <sddl.h>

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

/// A token's user; `storage` keeps the SID alive.
PSID user_of(HANDLE token, std::vector<std::uint8_t>& storage) {
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    storage.resize(size);
    if (size < sizeof(TOKEN_USER) || !GetTokenInformation(token, TokenUser, storage.data(), size, &size)) {
        return nullptr;
    }
    return reinterpret_cast<const TOKEN_USER*>(storage.data())->User.Sid;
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

namespace wincpp {

namespace {

/// The names of a key's values (`values`) or subkeys. A key that changes while it is read gives what was seen.
Result<std::vector<std::wstring>> names_of(std::wstring_view key, bool values) {
    const auto where = split(key);
    if (!where) {
        return bad_key(key);
    }
    std::vector<std::wstring> out;
    wil::unique_hkey handle;
    const LSTATUS opened = RegOpenKeyExW(where->root, where->sub.c_str(), 0, (values ? KEY_QUERY_VALUE : KEY_ENUMERATE_SUB_KEYS) | KEY_WOW64_64KEY, &handle);
    if (missing(opened)) {
        return out;
    }
    if (opened != ERROR_SUCCESS) {
        return failed(key, L"", opened);
    }
    std::wstring name(16384, L'\0'); // the longest value name Windows allows
    for (DWORD index = 0; index < 100000; ++index) {
        DWORD size = static_cast<DWORD>(name.size());
        const LSTATUS status = values ? RegEnumValueW(handle.get(), index, name.data(), &size, nullptr, nullptr, nullptr, nullptr)
                                      : RegEnumKeyExW(handle.get(), index, name.data(), &size, nullptr, nullptr, nullptr, nullptr);
        if (status != ERROR_SUCCESS) {
            break;
        }
        out.emplace_back(name.data(), size);
    }
    return out;
}

} // namespace

Result<std::vector<std::wstring>> reg_value_names(std::wstring_view key) {
    return names_of(key, true);
}

std::wstring user_key(std::wstring_view key, std::wstring_view sid) {
    const std::size_t slash = key.find(L'\\');
    const std::wstring_view head = key.substr(0, slash);
    if (sid.empty() || (!iequals(head, L"HKCU") && !iequals(head, L"HKEY_CURRENT_USER"))) {
        return std::wstring(key);
    }
    return L"HKU\\" + std::wstring(sid) + (slash == std::wstring_view::npos ? std::wstring() : std::wstring(key.substr(slash)));
}

std::wstring current_user_sid() {
    wil::unique_handle mine;
    std::vector<std::uint8_t> storage;
    wil::unique_hlocal_string text;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mine)) {
        return {};
    }
    const PSID sid = user_of(mine.get(), storage);
    return sid != nullptr && ConvertSidToStringSidW(sid, &text) ? std::wstring(text.get()) : std::wstring();
}

std::wstring desktop_user_sid() {
    DWORD shell_process = 0;
    const HWND shell = GetShellWindow(); // the desktop: it belongs to the user who signed in
    if (shell == nullptr || GetWindowThreadProcessId(shell, &shell_process) == 0) {
        return {};
    }
    const wil::unique_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shell_process));
    wil::unique_handle theirs, mine;
    if (!process || !OpenProcessToken(process.get(), TOKEN_QUERY, &theirs) || !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mine)) {
        return {};
    }
    std::vector<std::uint8_t> their_storage, my_storage;
    const PSID their_sid = user_of(theirs.get(), their_storage), my_sid = user_of(mine.get(), my_storage);
    if (their_sid == nullptr || my_sid == nullptr || EqualSid(their_sid, my_sid)) {
        return {};
    }
    wil::unique_hlocal_string text;
    if (!ConvertSidToStringSidW(their_sid, &text)) {
        return {};
    }
    // only when that user's registry is loaded; it is while they are signed in
    const std::wstring sid = text.get();
    HKEY probe = nullptr;
    if (RegOpenKeyExW(HKEY_USERS, sid.c_str(), 0, KEY_QUERY_VALUE, &probe) != ERROR_SUCCESS) {
        return {};
    }
    RegCloseKey(probe);
    return sid;
}

Result<std::vector<std::wstring>> reg_subkeys(std::wstring_view key) {
    return names_of(key, false);
}

} // namespace wincpp
