#include "display.h"

#include <algorithm>

#include <windows.h>

namespace wincpp::settings {

namespace {

DEVMODEW blank() {
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    return mode;
}

std::optional<DEVMODEW> current(const std::wstring& device) {
    DEVMODEW mode = blank();
    return EnumDisplaySettingsW(device.c_str(), ENUM_CURRENT_SETTINGS, &mode) ? std::optional<DEVMODEW>(mode) : std::nullopt;
}

/// The test run refuses a mode the driver cannot set before anything on the screen changes.
bool change(const std::wstring& device, DEVMODEW& mode, bool save) {
    return ChangeDisplaySettingsExW(device.c_str(), &mode, nullptr, CDS_TEST, nullptr) == DISP_CHANGE_SUCCESSFUL
        && ChangeDisplaySettingsExW(device.c_str(), &mode, nullptr, save ? CDS_UPDATEREGISTRY : CDS_FULLSCREEN, nullptr) == DISP_CHANGE_SUCCESSFUL;
}

std::vector<DISPLAYCONFIG_PATH_INFO> active_paths() {
    for (int attempt = 0; attempt < 3; ++attempt) { // the count can change between the two calls
        UINT32 path_count = 0, mode_count = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS) {
            break;
        }
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
        std::vector<DISPLAYCONFIG_MODE_INFO> mode_infos(mode_count);
        const LONG code = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, mode_infos.data(), nullptr);
        if (code == ERROR_SUCCESS) {
            paths.resize(path_count);
            return paths;
        }
        if (code != ERROR_INSUFFICIENT_BUFFER) {
            break;
        }
    }
    return {};
}

/// The active path whose source is this display.
std::optional<DISPLAYCONFIG_PATH_INFO> path_of(const std::wstring& device) {
    for (const DISPLAYCONFIG_PATH_INFO& path : active_paths()) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), path.sourceInfo.adapterId, path.sourceInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) == ERROR_SUCCESS && device == source.viewGdiDeviceName) {
            return path;
        }
    }
    return std::nullopt;
}

std::wstring monitor_name(const std::wstring& device) {
    const auto path = path_of(device);
    DISPLAYCONFIG_TARGET_DEVICE_NAME target = {};
    if (!path) {
        return {};
    }
    target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target), path->targetInfo.adapterId, path->targetInfo.id};
    if (DisplayConfigGetDeviceInfo(&target.header) != ERROR_SUCCESS) {
        return {};
    }
    return std::wstring(target.monitorFriendlyDeviceName, wcsnlen(target.monitorFriendlyDeviceName, std::size(target.monitorFriendlyDeviceName)));
}

// The scale has no documented call. Types -3 (read) and -4 (write) of DisplayConfigGetDeviceInfo and
// DisplayConfigSetDeviceInfo are what Windows' own Settings uses, unchanged since Windows 10 1607. The steps are
// counted from the recommended scale.
struct ScaleGet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    INT32 lowest, current, highest;
};
struct ScaleSet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    INT32 step;
};

std::optional<ScaleGet> scale_steps(const DISPLAYCONFIG_PATH_INFO& path) {
    ScaleGet get = {};
    get.header = {static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-3), sizeof(get), path.sourceInfo.adapterId, path.sourceInfo.id};
    if (DisplayConfigGetDeviceInfo(&get.header) != ERROR_SUCCESS || get.lowest > get.highest) {
        return std::nullopt;
    }
    return get;
}

} // namespace

std::vector<Display> displays() {
    std::vector<Display> out;
    for (DWORD index = 0; index < 64; ++index) {
        DISPLAY_DEVICEW device = {};
        device.cb = sizeof(device);
        if (!EnumDisplayDevicesW(nullptr, index, &device, 0)) {
            break;
        }
        if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0) {
            out.push_back({device.DeviceName, monitor_name(device.DeviceName), (device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0});
        }
    }
    return out;
}

std::optional<Mode> current_mode(const std::wstring& device) {
    const auto mode = current(device);
    return mode ? std::optional<Mode>(Mode{mode->dmPelsWidth, mode->dmPelsHeight, mode->dmDisplayFrequency}) : std::nullopt;
}

std::vector<Mode> modes(const std::wstring& device) {
    std::vector<Mode> out;
    for (DWORD index = 0; index < 4096; ++index) {
        DEVMODEW mode = blank();
        if (!EnumDisplaySettingsW(device.c_str(), index, &mode)) {
            break;
        }
        const Mode found = {mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency};
        if (mode.dmBitsPerPel == 32 && found.hz > 1 && std::find(out.begin(), out.end(), found) == out.end()) {
            out.push_back(found);
        }
    }
    return out;
}

std::optional<unsigned> orientation(const std::wstring& device) {
    const auto mode = current(device);
    return mode ? std::optional<unsigned>(mode->dmDisplayOrientation % 4) : std::nullopt;
}

bool apply_mode(const std::wstring& device, Mode mode, bool save) {
    auto now = current(device); // the orientation and the position stay as they are
    if (!now) {
        return false;
    }
    now->dmPelsWidth = mode.width;
    now->dmPelsHeight = mode.height;
    now->dmDisplayFrequency = mode.hz;
    now->dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_DISPLAYORIENTATION | DM_POSITION;
    return change(device, *now, save);
}

bool set_orientation(const std::wstring& device, unsigned to, bool save) {
    auto now = current(device);
    if (!now) {
        return false;
    }
    const Mode size = turned({now->dmPelsWidth, now->dmPelsHeight, now->dmDisplayFrequency}, now->dmDisplayOrientation, to);
    now->dmPelsWidth = size.width;
    now->dmPelsHeight = size.height;
    now->dmDisplayOrientation = to % 4;
    now->dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYORIENTATION | DM_POSITION;
    return change(device, *now, save);
}

void revert() {
    ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
}

std::optional<Scales> scales(const std::wstring& device) {
    const auto path = path_of(device);
    const auto steps = path ? scale_steps(*path) : std::nullopt;
    if (!steps) {
        return std::nullopt;
    }
    Scales out;
    for (int step = steps->lowest; step <= steps->highest; ++step) {
        if (const auto percent = scale_percent(steps->lowest, step)) {
            if (step == steps->current) {
                out.current = out.percents.size();
            }
            out.percents.push_back(*percent);
        }
    }
    return out.percents.empty() ? std::nullopt : std::optional<Scales>(out);
}

bool set_scale(const std::wstring& device, std::size_t index) {
    const auto path = path_of(device);
    const auto steps = path ? scale_steps(*path) : std::nullopt;
    if (!steps || index > static_cast<std::size_t>(steps->highest - steps->lowest)) {
        return false;
    }
    ScaleSet set = {};
    set.header = {static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-4), sizeof(set), path->sourceInfo.adapterId, path->sourceInfo.id};
    set.step = steps->lowest + static_cast<INT32>(index);
    return DisplayConfigSetDeviceInfo(&set.header) == ERROR_SUCCESS;
}

std::optional<bool> hdr(const std::wstring& device) {
    const auto path = path_of(device);
    if (!path) {
        return std::nullopt;
    }
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO colour = {};
    colour.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, sizeof(colour), path->targetInfo.adapterId, path->targetInfo.id};
    return DisplayConfigGetDeviceInfo(&colour.header) == ERROR_SUCCESS ? hdr_state(colour.value) : std::nullopt;
}

bool set_hdr(const std::wstring& device, bool on) {
    const auto path = path_of(device);
    if (!path) {
        return false;
    }
    DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE state = {};
    state.header = {DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE, sizeof(state), path->targetInfo.adapterId, path->targetInfo.id};
    state.enableAdvancedColor = on ? 1U : 0U;
    return DisplayConfigSetDeviceInfo(&state.header) == ERROR_SUCCESS;
}

} // namespace wincpp::settings
