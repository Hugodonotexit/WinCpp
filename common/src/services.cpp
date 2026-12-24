#include <wincpp/services.h>

#include <string>
#include <vector>

#include <windows.h>

#include <wil/resource.h>

#include <wincpp/text.h>

namespace wincpp {

namespace {

Error failed(std::wstring_view name, DWORD code) {
    return Error{tf<Text::svc_failed>(name, code)};
}

} // namespace

std::string_view to_string(StartMode mode) noexcept {
    switch (mode) {
    case StartMode::automatic: return "auto";
    case StartMode::delayed_auto: return "delayed-auto";
    case StartMode::demand: return "demand";
    case StartMode::disabled: return "disabled";
    }
    return "demand";
}

std::optional<StartMode> start_mode_from_string(std::string_view text) noexcept {
    for (const StartMode mode : {StartMode::automatic, StartMode::delayed_auto, StartMode::demand, StartMode::disabled}) {
        if (to_string(mode) == text) {
            return mode;
        }
    }
    return std::nullopt;
}

std::optional<StartMode> start_mode_from(std::uint32_t start_type, bool delayed) noexcept {
    switch (start_type) {
    case SERVICE_AUTO_START: return delayed ? StartMode::delayed_auto : StartMode::automatic;
    case SERVICE_DEMAND_START: return StartMode::demand;
    case SERVICE_DISABLED: return StartMode::disabled;
    default: return std::nullopt;
    }
}

Result<std::optional<StartMode>> service_start_mode(std::wstring_view name) {
    const std::wstring name_z(name);
    const wil::unique_schandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager) {
        return failed(name, GetLastError());
    }
    const wil::unique_schandle service(OpenServiceW(manager.get(), name_z.c_str(), SERVICE_QUERY_CONFIG));
    if (!service) {
        const DWORD code = GetLastError();
        if (code == ERROR_SERVICE_DOES_NOT_EXIST) {
            return std::optional<StartMode>{};
        }
        return failed(name, code);
    }
    DWORD need = 0;
    // the first call only asks for the size
    if (QueryServiceConfigW(service.get(), nullptr, 0, &need) || GetLastError() != ERROR_INSUFFICIENT_BUFFER || need < sizeof(QUERY_SERVICE_CONFIGW)) {
        return failed(name, GetLastError());
    }
    std::vector<std::uint64_t> buffer((need + 7) / 8); // 8-byte units: aligned for the struct
    auto* config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer.data());
    if (!QueryServiceConfigW(service.get(), config, need, &need)) {
        return failed(name, GetLastError());
    }
    SERVICE_DELAYED_AUTO_START_INFO delayed = {};
    DWORD got = 0;
    if (!QueryServiceConfig2W(service.get(), SERVICE_CONFIG_DELAYED_AUTO_START_INFO, reinterpret_cast<BYTE*>(&delayed), sizeof(delayed), &got)) {
        delayed = {}; // a service without this setting is not delayed
    }
    const auto mode = start_mode_from(config->dwStartType, delayed.fDelayedAutostart != FALSE);
    if (!mode) {
        return Error{tf<Text::svc_unknown_start>(name)};
    }
    return std::optional<StartMode>(*mode);
}

Result<void> set_service_start_mode(std::wstring_view name, StartMode mode) {
    const std::wstring name_z(name);
    const wil::unique_schandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager) {
        return failed(name, GetLastError());
    }
    const wil::unique_schandle service(OpenServiceW(manager.get(), name_z.c_str(), SERVICE_CHANGE_CONFIG));
    if (!service) {
        return failed(name, GetLastError());
    }
    const DWORD start = mode == StartMode::disabled ? SERVICE_DISABLED : mode == StartMode::demand ? SERVICE_DEMAND_START : SERVICE_AUTO_START;
    if (!ChangeServiceConfigW(service.get(), SERVICE_NO_CHANGE, start, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)) {
        return failed(name, GetLastError());
    }
    if (start == SERVICE_AUTO_START) {
        SERVICE_DELAYED_AUTO_START_INFO delayed = {};
        delayed.fDelayedAutostart = mode == StartMode::delayed_auto ? TRUE : FALSE;
        if (!ChangeServiceConfig2W(service.get(), SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &delayed)) {
            return failed(name, GetLastError());
        }
    }
    return {};
}

bool service_exists(std::wstring_view name) {
    const std::wstring name_z(name);
    const wil::unique_schandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager) {
        return false;
    }
    const wil::unique_schandle service(OpenServiceW(manager.get(), name_z.c_str(), SERVICE_QUERY_STATUS));
    return service || GetLastError() == ERROR_ACCESS_DENIED;
}

void stop_service(std::wstring_view name) {
    const std::wstring name_z(name);
    const wil::unique_schandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager) {
        return;
    }
    const wil::unique_schandle service(OpenServiceW(manager.get(), name_z.c_str(), SERVICE_STOP));
    SERVICE_STATUS status = {};
    if (service) {
        (void)ControlService(service.get(), SERVICE_CONTROL_STOP, &status);
    }
}

void start_service(std::wstring_view name) {
    const std::wstring name_z(name);
    const wil::unique_schandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager) {
        return;
    }
    const wil::unique_schandle service(OpenServiceW(manager.get(), name_z.c_str(), SERVICE_START));
    if (service) {
        (void)StartServiceW(service.get(), 0, nullptr);
    }
}

} // namespace wincpp
