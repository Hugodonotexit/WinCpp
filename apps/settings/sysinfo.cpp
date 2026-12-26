#include "sysinfo.h"

#include <cwchar>

#include <windows.h>

#include <shellapi.h>

#include <wil/resource.h>

namespace wincpp::settings {

namespace {

std::wstring text_value(HKEY key, const wchar_t* name) {
    wchar_t text[1024] = {};
    DWORD size = sizeof(text) - sizeof(wchar_t);
    if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, text, &size) != ERROR_SUCCESS) {
        return {};
    }
    return text;
}

/// A command, with the %names% in it replaced where its kind says that it has some.
std::wstring command_value(HKEY key, const wchar_t* name) {
    std::wstring text = text_value(key, name);
    DWORD type = 0;
    if (text.empty() || RegQueryValueExW(key, name, nullptr, &type, nullptr, nullptr) != ERROR_SUCCESS || type != REG_EXPAND_SZ) {
        return text;
    }
    std::wstring whole(4096, L'\0');
    const DWORD length = ExpandEnvironmentStringsW(text.c_str(), whole.data(), static_cast<DWORD>(whole.size()));
    if (length == 0 || length > whole.size()) {
        return text;
    }
    whole.resize(length - 1); // without the end mark
    return whole;
}

std::optional<std::uint32_t> number_value(HKEY key, const wchar_t* name) {
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(key, nullptr, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS ? std::optional<std::uint32_t>(value) : std::nullopt;
}

void read_uninstall(HKEY root, REGSAM view, bool per_user, std::vector<RawApp>& out) {
    wil::unique_hkey list;
    if (RegOpenKeyExW(root, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", 0, KEY_READ | view, &list) != ERROR_SUCCESS) {
        return;
    }
    for (DWORD index = 0; index < 20000; ++index) {
        wchar_t name[256] = {};
        DWORD length = 256;
        const LSTATUS status = RegEnumKeyExW(list.get(), index, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS) {
            break;
        }
        wil::unique_hkey entry;
        if (status != ERROR_SUCCESS || RegOpenKeyExW(list.get(), name, 0, KEY_READ | view, &entry) != ERROR_SUCCESS) {
            continue;
        }
        RawApp app;
        app.key = name;
        app.name = text_value(entry.get(), L"DisplayName");
        app.publisher = text_value(entry.get(), L"Publisher");
        app.version = text_value(entry.get(), L"DisplayVersion");
        app.uninstall = command_value(entry.get(), L"UninstallString");
        app.parent = text_value(entry.get(), L"ParentKeyName");
        app.icon = text_value(entry.get(), L"DisplayIcon");
        app.modify = command_value(entry.get(), L"ModifyPath");
        app.windows_installer = number_value(entry.get(), L"WindowsInstaller").value_or(0) == 1;
        app.no_modify = number_value(entry.get(), L"NoModify").value_or(0) == 1;
        app.no_repair = number_value(entry.get(), L"NoRepair").value_or(0) == 1;
        app.no_remove = number_value(entry.get(), L"NoRemove").value_or(0) == 1;
        app.size_kb = number_value(entry.get(), L"EstimatedSize").value_or(0);
        app.system_component = number_value(entry.get(), L"SystemComponent").value_or(0) == 1;
        app.per_user = per_user;
        out.push_back(std::move(app));
    }
}

std::wstring machine_text(const wchar_t* key, const wchar_t* name) {
    wil::unique_hkey opened;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ | KEY_WOW64_64KEY, &opened) != ERROR_SUCCESS) {
        return {};
    }
    std::wstring out = text_value(opened.get(), name);
    while (!out.empty() && out.back() == L' ') {
        out.pop_back();
    }
    return out;
}

} // namespace

std::optional<std::uint32_t> user_number(const wchar_t* key, const wchar_t* name) {
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS ? std::optional<std::uint32_t>(value) : std::nullopt;
}

unsigned long set_user_number(const wchar_t* key, const wchar_t* name, std::uint32_t value) {
    const DWORD data = value;
    const LSTATUS status = RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_DWORD, &data, sizeof(data));
    if (status == ERROR_SUCCESS) {
        // what Windows' own Settings sends: the taskbar, Explorer and themed programs follow at once
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"), SMTO_ABORTIFHUNG, 200, nullptr);
    }
    return static_cast<unsigned long>(status);
}

std::vector<RawApp> read_uninstall_keys() {
    std::vector<RawApp> out;
    read_uninstall(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, false, out);
    read_uninstall(HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, false, out);
    read_uninstall(HKEY_CURRENT_USER, 0, true, out);
    return out;
}

unsigned long start_uninstaller(const std::wstring& command) {
    const auto parts = split_command(command);
    if (!parts) {
        return ERROR_BAD_COMMAND;
    }
    SHELLEXECUTEINFOW info = {sizeof(info)};
    info.fMask = SEE_MASK_NOASYNC;
    info.lpVerb = L"open"; // an uninstaller that needs rights asks through its own manifest
    info.lpFile = parts->exe.c_str();
    info.lpParameters = parts->arguments.empty() ? nullptr : parts->arguments.c_str();
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) ? ERROR_SUCCESS : GetLastError();
}

std::vector<std::pair<Fact, std::wstring>> about_facts(wchar_t point) {
    std::vector<std::pair<Fact, std::wstring>> out;
    wchar_t device[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD length = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(device, &length)) {
        out.emplace_back(Fact::device, device);
    }
    constexpr const wchar_t* kNt = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    const std::wstring build = machine_text(kNt, L"CurrentBuildNumber");
    std::wstring edition = machine_text(kNt, L"ProductName");
    // the registry still says "Windows 10" on Windows 11, whose builds start at 22000
    if (edition.starts_with(L"Windows 10") && std::wcstoul(build.c_str(), nullptr, 10) >= 22000) {
        edition.replace(0, 10, L"Windows 11");
    }
    out.emplace_back(Fact::edition, edition);
    out.emplace_back(Fact::version, machine_text(kNt, L"DisplayVersion"));
    wil::unique_hkey nt;
    std::wstring full = build;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kNt, 0, KEY_READ | KEY_WOW64_64KEY, &nt) == ERROR_SUCCESS) {
        if (const auto revision = number_value(nt.get(), L"UBR")) {
            full += L"." + std::to_wstring(*revision);
        }
    }
    out.emplace_back(Fact::build, full);
    out.emplace_back(Fact::processor, machine_text(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString"));
    MEMORYSTATUSEX memory = {sizeof(memory)};
    if (GlobalMemoryStatusEx(&memory)) {
        wchar_t text[48] = {};
        swprintf_s(text, L"%.1f GB", static_cast<double>(memory.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0));
        std::wstring size = text;
        for (wchar_t& c : size) {
            if (c == L'.') {
                c = point;
            }
        }
        out.emplace_back(Fact::memory, size);
    }
    SYSTEM_INFO system = {};
    GetNativeSystemInfo(&system);
    out.emplace_back(Fact::system_type, system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64 ? L"ARM64" : system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? L"x64" : L"x86");
    std::erase_if(out, [](const auto& fact) { return fact.second.empty(); });
    return out;
}

} // namespace wincpp::settings
