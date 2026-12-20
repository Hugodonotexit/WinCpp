#include "autostart.h"

#include <filesystem>

#include <windows.h>

#include <wil/resource.h>

#include <wincpp/utf16.h>

namespace wincpp::taskmgr {

namespace {

constexpr const wchar_t* kRun = LR"(Software\Microsoft\Windows\CurrentVersion\Run)";
constexpr const wchar_t* kRun32 = LR"(SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Run)";
constexpr const wchar_t* kApproved = LR"(Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\)";

HKEY root(Source source) noexcept {
    return needs_admin(source) ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
}

/// The string values of a key: (name, data).
std::vector<std::pair<std::wstring, std::wstring>> string_values(HKEY base, const wchar_t* path) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    wil::unique_hkey key;
    if (RegOpenKeyExW(base, path, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return out;
    }
    std::wstring name(16384, L'\0');
    std::vector<std::uint8_t> data(65536);
    for (DWORD i = 0;; ++i) {
        DWORD name_size = static_cast<DWORD>(name.size()), data_size = static_cast<DWORD>(data.size()), type = 0;
        const LSTATUS e = RegEnumValueW(key.get(), i, name.data(), &name_size, nullptr, &type, data.data(), &data_size);
        if (e == ERROR_MORE_DATA) {
            continue; // a command longer than 32 thousand characters is not a startup entry worth showing
        }
        if (e != ERROR_SUCCESS) {
            break;
        }
        if (type == REG_SZ || type == REG_EXPAND_SZ) {
            std::wstring value(reinterpret_cast<const wchar_t*>(data.data()), data_size / sizeof(wchar_t));
            value.resize(wcsnlen(value.c_str(), value.size())); // the stored end mark, if any, is not part of it
            out.emplace_back(name.substr(0, name_size), std::move(value));
        }
    }
    return out;
}

bool approved(Source source, const std::wstring& name) {
    wil::unique_hkey key;
    if (RegOpenKeyExW(root(source), (kApproved + std::wstring(approved_key(source))).c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return true;
    }
    std::uint8_t value[12] = {};
    DWORD size = sizeof(value);
    const LSTATUS e = RegQueryValueExW(key.get(), name.c_str(), nullptr, nullptr, value, &size);
    return approval_enabled(e == ERROR_SUCCESS && size != 0 ? std::optional(value[0]) : std::nullopt);
}

std::filesystem::path startup_folder(bool machine) {
    wchar_t base[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(machine ? L"ProgramData" : L"APPDATA", base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return {};
    }
    return std::filesystem::path(base) / L"Microsoft" / L"Windows" / L"Start Menu" / L"Programs" / L"Startup";
}

} // namespace

std::vector<Service> services() {
    std::vector<Service> out;
    const wil::unique_schandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE));
    if (!manager) {
        return out;
    }
    DWORD needed = 0, count = 0, resume = 0;
    // the first call only asks for the size, so it fails by design
    (void)EnumServicesStatusExW(manager.get(), SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, nullptr, 0, &needed, &count, &resume, nullptr);
    std::vector<std::uint64_t> buffer(needed / sizeof(std::uint64_t) + 4096); // aligned for the structures, with room for a service added meanwhile
    resume = 0;
    if (!EnumServicesStatusExW(manager.get(), SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, reinterpret_cast<BYTE*>(buffer.data()),
                               static_cast<DWORD>(buffer.size() * sizeof(std::uint64_t)), &needed, &count, &resume, nullptr)) {
        return out;
    }
    const auto* entries = reinterpret_cast<const ENUM_SERVICE_STATUS_PROCESSW*>(buffer.data());
    out.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
        const ENUM_SERVICE_STATUS_PROCESSW& e = entries[i];
        out.push_back({e.lpServiceName, e.lpDisplayName, e.ServiceStatusProcess.dwProcessId, e.ServiceStatusProcess.dwCurrentState == SERVICE_RUNNING});
    }
    return out;
}

unsigned long control_service(const std::wstring& name, bool start) noexcept {
    const wil::unique_schandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager) {
        return GetLastError();
    }
    const wil::unique_schandle service(OpenServiceW(manager.get(), name.c_str(), start ? SERVICE_START : SERVICE_STOP));
    if (!service) {
        return GetLastError();
    }
    SERVICE_STATUS status{};
    const BOOL ok = start ? StartServiceW(service.get(), 0, nullptr) : ControlService(service.get(), SERVICE_CONTROL_STOP, &status);
    return ok ? ERROR_SUCCESS : GetLastError();
}

std::vector<StartupItem> startup_items() {
    std::vector<StartupItem> out;
    const std::pair<Source, const wchar_t*> keys[] = {{Source::run_user, kRun}, {Source::run_machine, kRun}, {Source::run_machine_32, kRun32}};
    for (const auto& [source, path] : keys) {
        for (auto& [name, command] : string_values(root(source), path)) {
            const bool enabled = approved(source, name);
            out.push_back({std::move(name), std::move(command), source, enabled});
        }
    }
    for (const Source source : {Source::folder_user, Source::folder_machine}) {
        const std::filesystem::path folder = startup_folder(source == Source::folder_machine);
        std::error_code ec;
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            std::wstring name = it->path().filename().native();
            if (iequals(name, L"desktop.ini")) {
                continue;
            }
            const bool enabled = approved(source, name);
            out.push_back({std::move(name), it->path().native(), source, enabled});
        }
    }
    return out;
}

unsigned long set_startup_enabled(const StartupItem& item, bool enabled) noexcept {
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const auto value = approval_value(enabled, (static_cast<std::uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime);
    wil::unique_hkey key;
    const std::wstring path = kApproved + std::wstring(approved_key(item.source));
    LSTATUS e = RegCreateKeyExW(root(item.source), path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (e == ERROR_SUCCESS) {
        e = RegSetValueExW(key.get(), item.name.c_str(), 0, REG_BINARY, value.data(), static_cast<DWORD>(value.size()));
    }
    return static_cast<unsigned long>(e);
}

} // namespace wincpp::taskmgr
