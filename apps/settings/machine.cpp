#include "machine.h"

#include <cwchar>

#include <winsock2.h> // before windows.h

#include <windows.h>

#include <iphlpapi.h>
#include <netioapi.h>
#include <netlistmgr.h>
#include <powrprof.h>
#include <shellapi.h>
#include <winternl.h> // NTSTATUS for the next one

#include <d3dkmthk.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>

#include "update.h"

namespace wincpp::settings {

namespace {

constexpr wchar_t kStartupKey[] = LR"(HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Power)", kGraphicsKey[] = LR"(HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers)",
                  kUpdateKey[] = LR"(HKLM\SOFTWARE\Microsoft\WindowsUpdate\UX\Settings)", kAdapterKey[] = LR"(HKLM\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Interfaces\)";
constexpr const wchar_t *kPauseStarts[] = {L"PauseUpdatesStartTime", L"PauseFeatureUpdatesStartTime", L"PauseQualityUpdatesStartTime"},
                        *kPauseEnds[] = {L"PauseUpdatesExpiryTime", L"PauseFeatureUpdatesEndTime", L"PauseQualityUpdatesEndTime"};

std::optional<std::uint32_t> number(const wchar_t* key, const wchar_t* name) {
    const auto value = reg_read(key, name);
    return value && value.value() ? reg_as_dword(*value.value()) : std::nullopt;
}

std::wstring words(const std::wstring& key, const wchar_t* name) {
    const auto value = reg_read(key, name);
    return value && value.value() ? reg_as_string(*value.value()).value_or(L"") : L"";
}

bool write_number(const wchar_t* key, const wchar_t* name, int value) {
    return static_cast<bool>(reg_write(key, name, reg_dword(static_cast<std::uint32_t>(value))));
}

/// Days from now as Windows Update writes a time: "2026-12-26T10:00:00Z".
std::wstring utc_text(int days) {
    FILETIME now = {};
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER ticks = {{now.dwLowDateTime, now.dwHighDateTime}};
    ticks.QuadPart += 864'000'000'000ULL * static_cast<unsigned>(days);
    now = {ticks.LowPart, ticks.HighPart};
    SYSTEMTIME at = {};
    FileTimeToSystemTime(&now, &at);
    wchar_t text[32] = {};
    swprintf_s(text, L"%04u-%02u-%02uT%02u:%02u:%02uZ", at.wYear, at.wMonth, at.wDay, at.wHour, at.wMinute, at.wSecond);
    return text;
}

int pause_updates(int days) {
    bool ok = true;
    for (int i = 0; i < 3; ++i) {
        ok = ok && (days == 0 ? reg_delete_value(kUpdateKey, kPauseStarts[i]) && reg_delete_value(kUpdateKey, kPauseEnds[i])
                              : reg_write(kUpdateKey, kPauseStarts[i], reg_sz(utc_text(0))) && reg_write(kUpdateKey, kPauseEnds[i], reg_sz(utc_text(days))));
    }
    return ok ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}

int set_servers(const std::wstring& adapter, const NameServers& servers) {
    GUID id = {};
    if (FAILED(CLSIDFromString(adapter.c_str(), &id))) {
        return ERROR_INVALID_PARAMETER;
    }
    for (const bool six : {false, true}) {
        std::wstring list = six ? servers.ipv6 : servers.ipv4; // empty: back to the network's own
        DNS_INTERFACE_SETTINGS settings = {};
        settings.Version = DNS_INTERFACE_SETTINGS_VERSION1;
        settings.Flags = DNS_SETTING_NAMESERVER | (six ? DNS_SETTING_IPV6 : 0U);
        settings.NameServer = list.data();
        if (const DWORD code = SetInterfaceDnsSettings(id, &settings); code != NO_ERROR && !six) { // an adapter without IPv6 refuses the second one
            return static_cast<int>(code);
        }
    }
    return ERROR_SUCCESS;
}

int set_network_kind(const std::wstring& network, bool is_private) {
    GUID id = {};
    wil::com_ptr_nothrow<INetworkListManager> manager;
    wil::com_ptr_nothrow<INetwork> found;
    HRESULT hr = CLSIDFromString(network.c_str(), &id);
    if (SUCCEEDED(hr)) {
        hr = CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&manager));
    }
    if (SUCCEEDED(hr)) {
        hr = manager->GetNetwork(id, &found);
    }
    if (SUCCEEDED(hr)) {
        hr = found->SetCategory(is_private ? NLM_NETWORK_CATEGORY_PRIVATE : NLM_NETWORK_CATEGORY_PUBLIC);
    }
    return static_cast<int>(hr);
}

std::wstring system_tool(const wchar_t* name) {
    wchar_t folder[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(folder, MAX_PATH);
    return n == 0 || n >= MAX_PATH ? std::wstring(name) : std::wstring(folder) + L"\\" + name;
}

} // namespace

unsigned long run_self_elevated(const std::wstring& arguments) {
    wchar_t self[MAX_PATH] = {};
    if (const DWORD n = GetModuleFileNameW(nullptr, self, MAX_PATH); n == 0 || n >= MAX_PATH) {
        return ERROR_FILE_NOT_FOUND;
    }
    SHELLEXECUTEINFOW start = {};
    start.cbSize = sizeof(start);
    start.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    start.lpVerb = L"runas";
    start.lpFile = self;
    start.lpParameters = arguments.c_str();
    start.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&start)) {
        return GetLastError();
    }
    const wil::unique_handle process(start.hProcess);
    DWORD code = ERROR_GEN_FAILURE;
    if (!process || WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.get(), &code)) {
        return GetLastError();
    }
    return code;
}

unsigned long run_machine_job(const MachineJob& job) {
    const auto arguments = machine_arguments(job);
    if (!arguments) {
        return ERROR_INVALID_PARAMETER;
    }
    // an update always gets a process of its own: closing the window must not stop it between two files
    return is_elevated() && job.what != Machine::update_wincpp ? static_cast<unsigned long>(machine_job(job)) : run_self_elevated(*arguments);
}

int machine_job(const MachineJob& job) {
    const auto com = wil::CoInitializeEx_failfast(COINIT_MULTITHREADED);
    const auto done = [](bool ok) { return ok ? ERROR_SUCCESS : ERROR_ACCESS_DENIED; };
    switch (job.what) {
    case Machine::fast_startup: return done(write_number(kStartupKey, L"HiberbootEnabled", job.number));
    case Machine::graphics_queue: return done(write_number(kGraphicsKey, L"HwSchMode", job.number != 0 ? 2 : 1));
    case Machine::newest_updates: return done(write_number(kUpdateKey, L"IsContinuousInnovationOptedIn", job.number));
    case Machine::pause_updates: return pause_updates(job.number);
    case Machine::active_hours: // chosen by hand, not learned from the PC's use
        return done(write_number(kUpdateKey, L"ActiveHoursStart", job.number / 100) && write_number(kUpdateKey, L"ActiveHoursEnd", job.number % 100) && write_number(kUpdateKey, L"SmartActiveHoursState", 2));
    case Machine::name_servers: return set_servers(job.target, name_servers()[static_cast<std::size_t>(job.number)]);
    case Machine::private_network: return set_network_kind(job.target, job.number != 0);
    case Machine::pc_name: return SetComputerNameExW(ComputerNamePhysicalDnsHostname, job.target.c_str()) ? ERROR_SUCCESS : static_cast<int>(GetLastError());
    case Machine::recovery_menu: {
        const auto run = run_and_wait(system_tool(L"shutdown.exe"), L"/r /o /t 0");
        return run ? static_cast<int>(run.value()) : ERROR_FILE_NOT_FOUND;
    }
    case Machine::update_wincpp: return update::run(update::built_in(), install_root(), false, job.target) ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
    }
    return ERROR_INVALID_PARAMETER;
}

std::optional<bool> fast_startup() {
    SYSTEM_POWER_CAPABILITIES can = {};
    if (!GetPwrCapabilities(&can) || !can.HiberFilePresent) {
        return std::nullopt; // it writes into the hibernation file
    }
    return number(kStartupKey, L"HiberbootEnabled").value_or(1) != 0;
}

std::optional<bool> graphics_queue() {
    DISPLAY_DEVICEW device = {sizeof(device)};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i) {
        if ((device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) == 0) {
            continue;
        }
        D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME open = {};
        wcscpy_s(open.DeviceName, device.DeviceName);
        if (D3DKMTOpenAdapterFromGdiDisplayName(&open) != 0) {
            return std::nullopt;
        }
        D3DKMT_WDDM_2_7_CAPS caps = {};
        D3DKMT_QUERYADAPTERINFO ask = {open.hAdapter, KMTQAITYPE_WDDM_2_7_CAPS, &caps, sizeof(caps)};
        const bool answered = D3DKMTQueryAdapterInfo(&ask) == 0;
        const D3DKMT_CLOSEADAPTER close = {open.hAdapter};
        (void)D3DKMTCloseAdapter(&close);
        if (!answered || !caps.HwSchSupported) {
            return std::nullopt;
        }
        const auto wanted = number(kGraphicsKey, L"HwSchMode"); // from the next start on
        return wanted ? *wanted == 2 : caps.HwSchEnabled != 0;
    }
    return std::nullopt;
}

std::optional<bool> newest_updates() {
    return number(kUpdateKey, L"IsContinuousInnovationOptedIn").value_or(0) != 0;
}

std::wstring updates_paused() {
    SYSTEMTIME until = {};
    unsigned year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (swscanf_s(words(kUpdateKey, kPauseEnds[0]).c_str(), L"%4u-%2u-%2uT%2u:%2u:%2u", &year, &month, &day, &hour, &minute, &second) != 6) {
        return {};
    }
    until = {static_cast<WORD>(year), static_cast<WORD>(month), 0, static_cast<WORD>(day), static_cast<WORD>(hour), static_cast<WORD>(minute), static_cast<WORD>(second), 0};
    FILETIME end = {}, now = {};
    GetSystemTimeAsFileTime(&now);
    SYSTEMTIME local = {};
    wchar_t text[64] = {};
    if (!SystemTimeToFileTime(&until, &end) || CompareFileTime(&end, &now) <= 0 || !SystemTimeToTzSpecificLocalTime(nullptr, &until, &local) ||
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, text, 64, nullptr) == 0) {
        return {};
    }
    return text;
}

int active_hours() {
    return static_cast<int>(number(kUpdateKey, L"ActiveHoursStart").value_or(8) % 24 * 100 + number(kUpdateKey, L"ActiveHoursEnd").value_or(17) % 24);
}

std::optional<MainAdapter> main_adapter() {
    DWORD index = 0; // the way to an address on the internet; nothing is sent there
    if (GetBestInterface(0x01010101, &index) != NO_ERROR) {
        return std::nullopt;
    }
    NET_LUID luid = {};
    GUID id = {};
    wchar_t name[IF_MAX_STRING_SIZE + 1] = {}, text[40] = {};
    if (ConvertInterfaceIndexToLuid(index, &luid) != NO_ERROR || ConvertInterfaceLuidToGuid(&luid, &id) != NO_ERROR || StringFromGUID2(id, text, 40) == 0) {
        return std::nullopt;
    }
    (void)ConvertInterfaceLuidToAlias(&luid, name, IF_MAX_STRING_SIZE + 1);
    return MainAdapter{text, name, words(std::wstring(kAdapterKey) + text, L"NameServer")};
}

std::optional<NetworkPlace> network_place() {
    wil::com_ptr_nothrow<INetworkListManager> manager;
    wil::com_ptr_nothrow<IEnumNetworks> all;
    if (FAILED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&manager))) || FAILED(manager->GetNetworks(NLM_ENUM_NETWORK_CONNECTED, &all))) {
        return std::nullopt;
    }
    std::optional<NetworkPlace> out;
    wil::com_ptr_nothrow<INetwork> one;
    for (ULONG got = 0; all->Next(1, &one, &got) == S_OK && got == 1; one.reset()) {
        GUID id = {};
        wchar_t text[40] = {};
        wil::unique_bstr name;
        NLM_NETWORK_CATEGORY kind = NLM_NETWORK_CATEGORY_PUBLIC;
        VARIANT_BOOL internet = VARIANT_FALSE;
        if (FAILED(one->GetNetworkId(&id)) || StringFromGUID2(id, text, 40) == 0 || FAILED(one->GetCategory(&kind)) || FAILED(one->GetName(&name))) {
            continue;
        }
        (void)one->get_IsConnectedToInternet(&internet);
        if (!out || internet != VARIANT_FALSE) {
            out = NetworkPlace{text, name ? name.get() : L"", kind == NLM_NETWORK_CATEGORY_PRIVATE, kind == NLM_NETWORK_CATEGORY_DOMAIN_AUTHENTICATED};
        }
        if (internet != VARIANT_FALSE) {
            break;
        }
    }
    return out;
}

} // namespace wincpp::settings
