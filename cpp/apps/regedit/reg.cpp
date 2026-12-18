#include "reg.h"

#include <algorithm>

#include <aclapi.h>

#include <wincpp/processes.h>
#include <wincpp/text.h>

namespace wincpp::regedit {

namespace {

constexpr std::wstring_view kRoots[] = {L"HKEY_CLASSES_ROOT", L"HKEY_CURRENT_USER", L"HKEY_LOCAL_MACHINE", L"HKEY_USERS", L"HKEY_CURRENT_CONFIG"};
const HKEY kRootKeys[] = {HKEY_CLASSES_ROOT, HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE, HKEY_USERS, HKEY_CURRENT_CONFIG};

struct Split {
    HKEY root = nullptr;
    std::wstring sub;
};

Split split(std::wstring_view path) {
    const std::size_t slash = path.find(L'\\');
    const std::wstring_view root = path.substr(0, slash);
    for (std::size_t i = 0; i < std::size(kRoots); ++i) {
        if (kRoots[i] == root) {
            return {kRootKeys[i], slash == std::wstring_view::npos ? std::wstring() : std::wstring(path.substr(slash + 1))};
        }
    }
    return {};
}

bool less_no_case(const std::wstring& a, const std::wstring& b) {
    return lower(a) < lower(b);
}

std::filesystem::path reg_exe() {
    wchar_t dir[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    return std::filesystem::path(std::wstring(dir, n < MAX_PATH ? n : 0)) / L"reg.exe";
}

/// reg.exe takes its arguments in quotes; a quote inside one cannot be passed safely, so such a name is refused.
bool quotable(std::wstring_view text) noexcept {
    return !text.empty() && text.find(L'"') == std::wstring_view::npos && text.back() != L'\\';
}

bool run_reg(const std::wstring& args) {
    const auto code = run_and_wait(reg_exe(), args);
    return code && code.value() == 0;
}

std::wstring account_of(PSID sid) {
    wchar_t name[256] = {}, domain[256] = {};
    DWORD name_size = static_cast<DWORD>(std::size(name)), domain_size = static_cast<DWORD>(std::size(domain));
    SID_NAME_USE use = SidTypeUnknown;
    if (!LookupAccountSidW(nullptr, sid, name, &name_size, domain, &domain_size, &use)) {
        return L"?";
    }
    return domain[0] == L'\0' ? std::wstring(name) : std::wstring(domain) + L"\\" + name;
}

struct Dacl {
    PACL acl = nullptr; // points into the descriptor
    wil::unique_hlocal descriptor;
};

LSTATUS read_dacl(std::wstring_view path, Dacl& out) {
    std::wstring object = security_object(path);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD e = GetNamedSecurityInfoW(object.data(), SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, nullptr, nullptr, &out.acl, nullptr, &descriptor);
    out.descriptor.reset(descriptor);
    return static_cast<LSTATUS>(e);
}

} // namespace

std::span<const std::wstring_view> roots() noexcept {
    return kRoots;
}

LSTATUS open(std::wstring_view path, REGSAM access, wil::unique_hkey& key) {
    const Split s = split(path);
    if (s.root == nullptr) {
        return ERROR_FILE_NOT_FOUND;
    }
    return RegOpenKeyExW(s.root, s.sub.c_str(), 0, access, &key);
}

std::vector<std::wstring> subkeys(std::wstring_view path) {
    std::vector<std::wstring> out;
    wil::unique_hkey key;
    if (open(path, KEY_ENUMERATE_SUB_KEYS, key) != ERROR_SUCCESS) {
        return out;
    }
    wchar_t name[256] = {}; // a key name is at most 255 characters
    for (DWORD i = 0;; ++i) {
        DWORD size = static_cast<DWORD>(std::size(name));
        const LSTATUS e = RegEnumKeyExW(key.get(), i, name, &size, nullptr, nullptr, nullptr, nullptr);
        if (e == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (e == ERROR_SUCCESS) {
            out.emplace_back(name, size);
        } else if (e != ERROR_MORE_DATA) {
            break;
        }
    }
    std::sort(out.begin(), out.end(), less_no_case);
    return out;
}

std::vector<Value> values(std::wstring_view path) {
    std::vector<Value> out;
    wil::unique_hkey key;
    if (open(path, KEY_QUERY_VALUE, key) != ERROR_SUCCESS) {
        return out;
    }
    std::wstring name(16384, L'\0'); // a value name is at most 16383 characters
    Bytes data(4096);
    for (DWORD i = 0;; ++i) {
        DWORD name_size = static_cast<DWORD>(name.size()), data_size = static_cast<DWORD>(data.size()), type = REG_NONE;
        LSTATUS e = RegEnumValueW(key.get(), i, name.data(), &name_size, nullptr, &type, data.data(), &data_size);
        if (e == ERROR_MORE_DATA && data_size > data.size() && data_size <= (64u << 20)) {
            data.resize(data_size);
            name_size = static_cast<DWORD>(name.size());
            e = RegEnumValueW(key.get(), i, name.data(), &name_size, nullptr, &type, data.data(), &data_size);
        }
        if (e == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (e != ERROR_SUCCESS) {
            if (e == ERROR_MORE_DATA) {
                continue; // one value too large to show: the others still are
            }
            break;
        }
        out.push_back(Value{std::wstring(name.data(), name_size), type, Bytes(data.begin(), data.begin() + data_size)});
    }
    std::sort(out.begin(), out.end(), [](const Value& a, const Value& b) { return lower(a.name) < lower(b.name); });
    return out;
}

LSTATUS set_value(std::wstring_view path, std::wstring_view name, DWORD type, const Bytes& data) {
    wil::unique_hkey key;
    if (const LSTATUS e = open(path, KEY_SET_VALUE, key); e != ERROR_SUCCESS) {
        return e;
    }
    return RegSetValueExW(key.get(), std::wstring(name).c_str(), 0, type, data.data(), static_cast<DWORD>(data.size()));
}

LSTATUS delete_value(std::wstring_view path, std::wstring_view name) {
    wil::unique_hkey key;
    if (const LSTATUS e = open(path, KEY_SET_VALUE, key); e != ERROR_SUCCESS) {
        return e;
    }
    return RegDeleteValueW(key.get(), std::wstring(name).c_str());
}

LSTATUS rename_value(std::wstring_view path, const Value& value, std::wstring_view new_name) {
    wil::unique_hkey key;
    if (const LSTATUS e = open(path, KEY_SET_VALUE, key); e != ERROR_SUCCESS) {
        return e;
    }
    const LSTATUS e = RegSetValueExW(key.get(), std::wstring(new_name).c_str(), 0, value.type, value.data.data(), static_cast<DWORD>(value.data.size()));
    return e != ERROR_SUCCESS ? e : RegDeleteValueW(key.get(), value.name.c_str());
}

LSTATUS delete_key(std::wstring_view path) {
    if (!may_remove(path)) {
        return ERROR_ACCESS_DENIED;
    }
    const Split s = split(path);
    if (s.root == nullptr || s.sub.empty()) {
        return ERROR_FILE_NOT_FOUND;
    }
    const LSTATUS e = RegDeleteTreeW(s.root, s.sub.c_str());
    if (e == ERROR_SUCCESS) {
        RegDeleteKeyW(s.root, s.sub.c_str()); // RegDeleteTreeW leaves the key itself on some builds
    }
    return e;
}

LSTATUS rename_key(std::wstring_view path, std::wstring_view new_name) {
    if (!may_remove(path) || !valid_key_name(new_name)) {
        return ERROR_ACCESS_DENIED;
    }
    const std::size_t slash = path.rfind(L'\\');
    wil::unique_hkey parent;
    if (const LSTATUS e = open(path.substr(0, slash), KEY_WRITE, parent); e != ERROR_SUCCESS) {
        return e;
    }
    return RegRenameKey(parent.get(), std::wstring(path.substr(slash + 1)).c_str(), std::wstring(new_name).c_str());
}

LSTATUS create_key(std::wstring_view parent, std::wstring_view name, bool& created) {
    created = false;
    if (!valid_key_name(name)) {
        return ERROR_INVALID_NAME;
    }
    wil::unique_hkey key, made;
    if (const LSTATUS e = open(parent, KEY_CREATE_SUB_KEY, key); e != ERROR_SUCCESS) {
        return e;
    }
    DWORD how = 0;
    const LSTATUS e = RegCreateKeyExW(key.get(), std::wstring(name).c_str(), 0, nullptr, 0, KEY_READ, nullptr, &made, &how);
    created = e == ERROR_SUCCESS && how == REG_CREATED_NEW_KEY;
    return e;
}

bool export_key(std::wstring_view path, const std::filesystem::path& file) {
    if (!quotable(path) || !quotable(file.native())) {
        return false;
    }
    return run_reg(L"export \"" + std::wstring(path) + L"\" \"" + file.native() + L"\" /y");
}

bool import_file(const std::filesystem::path& file) {
    return quotable(file.native()) && run_reg(L"import \"" + file.native() + L"\"");
}

bool backup(std::wstring_view path) {
    wchar_t local[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return false;
    }
    const std::filesystem::path dir = std::filesystem::path(local) / L"WinCpp" / L"regedit-backups";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return false;
    }
    FILETIME now = {};
    GetSystemTimeAsFileTime(&now);
    const ULONGLONG stamp = (static_cast<ULONGLONG>(now.dwHighDateTime) << 32 | now.dwLowDateTime) / 10'000; // ms: one file per delete
    const std::filesystem::path file = dir / (std::to_wstring(stamp) + L".reg");
    return export_key(path, file) && std::filesystem::exists(file, ec);
}

LSTATUS list_permissions(std::wstring_view path, std::wstring& out) {
    Dacl dacl;
    if (const LSTATUS e = read_dacl(path, dacl); e != ERROR_SUCCESS) {
        return e;
    }
    const DWORD count = dacl.acl != nullptr ? dacl.acl->AceCount : 0;
    for (DWORD i = 0; i < count; ++i) {
        void* raw = nullptr;
        if (!GetAce(dacl.acl, i, &raw)) {
            continue;
        }
        // allow and deny entries share this layout; others are not listed
        auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(raw);
        if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE && ace->Header.AceType != ACCESS_DENIED_ACE_TYPE) {
            continue;
        }
        const Text rights = (ace->Mask & KEY_ALL_ACCESS) == KEY_ALL_ACCESS || (ace->Mask & GENERIC_ALL) != 0 ? Text::re_full :
                            (ace->Mask & KEY_READ) == KEY_READ || (ace->Mask & GENERIC_READ) != 0 ? Text::re_read : Text::re_special;
        out += account_of(&ace->SidStart) + L": ";
        if (ace->Header.AceType == ACCESS_DENIED_ACE_TYPE) {
            out += std::wstring(t(Text::re_deny)) + L" "; // the texts are stored without spaces at their ends
        }
        out += t(rights);
        if ((ace->Header.AceFlags & INHERITED_ACE) != 0) {
            out += L" " + std::wstring(t(Text::re_inherited));
        }
        out += L'\n';
    }
    return ERROR_SUCCESS;
}

LSTATUS change_permissions(std::wstring_view path, std::wstring_view account, Grant grant) {
    Dacl dacl;
    if (const LSTATUS e = read_dacl(path, dacl); e != ERROR_SUCCESS) {
        return e;
    }
    std::wstring name(account), object = security_object(path);
    EXPLICIT_ACCESSW entry = {};
    BuildExplicitAccessWithNameW(&entry, name.data(), grant == Grant::full ? KEY_ALL_ACCESS : grant == Grant::read ? KEY_READ : 0,
                                 grant == Grant::remove ? REVOKE_ACCESS : GRANT_ACCESS, CONTAINER_INHERIT_ACE);
    PACL made = nullptr;
    if (const DWORD e = SetEntriesInAclW(1, &entry, dacl.acl, &made); e != ERROR_SUCCESS) {
        return static_cast<LSTATUS>(e);
    }
    const wil::unique_hlocal owned(made);
    return static_cast<LSTATUS>(SetNamedSecurityInfoW(object.data(), SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, nullptr, nullptr, made, nullptr));
}

} // namespace wincpp::regedit
