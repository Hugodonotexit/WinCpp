#include "security.h"

#include <windows.h>

#include <shellapi.h>
#include <tbs.h>
#include <winevt.h>
#include <wscapi.h>

#include <wil/resource.h>

namespace wincpp::settings {

namespace {

std::optional<std::uint32_t> machine_number(const wchar_t* key, const wchar_t* name) {
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS ? std::optional<std::uint32_t>(value) : std::nullopt;
}

std::optional<std::wstring> machine_text(const wchar_t* key, const wchar_t* name) {
    wchar_t value[256] = {};
    DWORD size = sizeof(value);
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS ? std::optional<std::wstring>(value) : std::nullopt;
}

/// The DLL is loaded on first use, after this check: Windows Server has no Security Center.
bool has_dll(const wchar_t* name) {
    return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) != nullptr;
}

Health provider_health(DWORD provider) {
    static const bool present = has_dll(L"wscapi.dll");
    WSC_SECURITY_PROVIDER_HEALTH health = WSC_SECURITY_PROVIDER_HEALTH_POOR;
    if (!present) {
        return Health::unknown;
    }
    const HRESULT result = WscGetSecurityProviderHealth(provider, &health); // first the call, then the reading of what it wrote
    return health_of(result, static_cast<int>(health));
}

std::optional<std::wstring> tpm_version() {
    static const bool present = has_dll(L"tbs.dll");
    TPM_DEVICE_INFO info = {};
    if (!present || Tbsi_GetDeviceInfo(sizeof(info), &info) != TBS_SUCCESS) {
        return std::nullopt;
    }
    return std::wstring(info.tpmVersion == TPM_VERSION_20 ? L"2.0" : L"1.2");
}

using EvtHandle = wil::unique_any<EVT_HANDLE, decltype(&::EvtClose), ::EvtClose>;

std::wstring render(EVT_HANDLE event) {
    DWORD used = 0, properties = 0;
    EvtRender(nullptr, event, EvtRenderEventXml, 0, nullptr, &used, &properties);
    if (used == 0 || used > 1024 * 1024) {
        return {};
    }
    std::wstring out(used / sizeof(wchar_t) + 1, L'\0');
    if (!EvtRender(nullptr, event, EvtRenderEventXml, static_cast<DWORD>(out.size() * sizeof(wchar_t)), out.data(), &used, &properties)) {
        return {};
    }
    out.resize(wcsnlen(out.c_str(), out.size()));
    return out;
}

} // namespace

Protection protection() {
    static constexpr wchar_t kDefender[] = L"SOFTWARE\\Microsoft\\Windows Defender";
    Protection out;
    out.antivirus = provider_health(WSC_SECURITY_PROVIDER_ANTIVIRUS);
    out.firewall = provider_health(WSC_SECURITY_PROVIDER_FIREWALL);
    out.realtime = machine_number((std::wstring(kDefender) + L"\\Real-Time Protection").c_str(), L"DisableRealtimeMonitoring") != 1U;
    out.definitions = machine_text((std::wstring(kDefender) + L"\\Signature Updates").c_str(), L"AVSignatureVersion").value_or(L"");
    out.smartscreen = smartscreen_on(machine_text(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer", L"SmartScreenEnabled"),
        machine_number(L"SOFTWARE\\Policies\\Microsoft\\Windows\\System", L"EnableSmartScreen"));
    out.memory_integrity = machine_number(L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity", L"Enabled") == 1U;
    out.secure_boot = machine_number(L"SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State", L"UEFISecureBootEnabled") == 1U;
    out.tpm = tpm_version();
    return out;
}

std::vector<Threat> read_threats() {
    std::vector<std::wstring> xml;
    const EvtHandle found(EvtQuery(nullptr, L"Microsoft-Windows-Windows Defender/Operational", L"*[System[(EventID=1116 or EventID=1117)]]", EvtQueryChannelPath | EvtQueryReverseDirection));
    EVT_HANDLE batch[32];
    DWORD count = 0;
    while (found && xml.size() < 100 && EvtNext(found.get(), static_cast<DWORD>(std::size(batch)), batch, 2000, 0, &count)) {
        for (DWORD i = 0; i < count; ++i) {
            const EvtHandle event(batch[i]);
            xml.push_back(render(event.get()));
        }
    }
    return threats_from(xml);
}

bool run_defender(DefenderJob job) {
    wchar_t folder[MAX_PATH] = {};
    if (const DWORD length = GetEnvironmentVariableW(L"ProgramFiles", folder, MAX_PATH); length == 0 || length >= MAX_PATH) {
        return false;
    }
    const std::wstring exe = std::wstring(folder) + L"\\Windows Defender\\MpCmdRun.exe";
    // the arguments are fixed texts: nothing typed or read anywhere goes into the command line
    const wchar_t* arguments = job == DefenderJob::quick_scan ? L"-Scan -ScanType 1" : job == DefenderJob::full_scan ? L"-Scan -ScanType 2" : L"-SignatureUpdate";
    std::wstring command = L"\"" + exe + L"\" " + arguments;
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information process;
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        return false;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    return GetExitCodeProcess(process.hProcess, &code) && code == 0;
}

void open_windows_security() {
    ShellExecuteW(nullptr, L"open", L"windowsdefender:", nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace wincpp::settings
