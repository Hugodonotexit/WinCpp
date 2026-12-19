#include "power.h"

#include <windows.h>

#include <powrprof.h>
#include <shellapi.h>

#include <wil/resource.h>

namespace wincpp::settings {

namespace {

// Windows' names for the two settings: the display subgroup and its idle time, the sleep subgroup and its idle time
constexpr GUID kVideo = {0x7516b95f, 0xf776, 0x4464, {0x8c, 0x53, 0x06, 0x16, 0x7f, 0x40, 0xcc, 0x99}};
constexpr GUID kVideoIdle = {0x3c0bc021, 0xc8a8, 0x4e07, {0xa9, 0x73, 0x6b, 0x14, 0xcb, 0xcb, 0x2b, 0x7e}};
constexpr GUID kSleep = {0x238c9fa8, 0x0aad, 0x41ed, {0x83, 0xf4, 0x97, 0xbe, 0x24, 0x2c, 0x8f, 0x20}};
constexpr GUID kSleepIdle = {0x29f6c1db, 0x86da, 0x48c5, {0x9f, 0xdb, 0xf2, 0xb6, 0x7b, 0x1f, 0x44, 0xda}};

std::vector<GUID> schemes() {
    std::vector<GUID> out;
    for (ULONG index = 0; index < 64; ++index) {
        GUID scheme = {};
        DWORD size = sizeof(scheme);
        if (PowerEnumerate(nullptr, nullptr, nullptr, ACCESS_SCHEME, index, reinterpret_cast<UCHAR*>(&scheme), &size) != ERROR_SUCCESS) {
            break;
        }
        out.push_back(scheme);
    }
    return out;
}

std::optional<GUID> active_scheme() {
    GUID* active = nullptr;
    if (PowerGetActiveScheme(nullptr, &active) != ERROR_SUCCESS || active == nullptr) {
        return std::nullopt;
    }
    const GUID out = *active;
    LocalFree(active);
    return out;
}

std::wstring scheme_name(const GUID& scheme) {
    DWORD size = 0;
    PowerReadFriendlyName(nullptr, &scheme, nullptr, nullptr, nullptr, &size);
    if (size < sizeof(wchar_t) || size > 4096) {
        return L"?";
    }
    std::wstring name(size / sizeof(wchar_t) + 1, L'\0');
    if (PowerReadFriendlyName(nullptr, &scheme, nullptr, nullptr, reinterpret_cast<UCHAR*>(name.data()), &size) != ERROR_SUCCESS) {
        return L"?";
    }
    name.resize(wcsnlen(name.c_str(), name.size()));
    return name;
}

std::uint64_t ticks(const FILETIME& t) noexcept {
    return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
}

std::wstring temp_folder() {
    wchar_t path[MAX_PATH + 2] = {};
    const DWORD length = GetTempPathW(MAX_PATH + 1, path);
    std::wstring out(path, length <= MAX_PATH ? length : 0);
    while (!out.empty() && out.back() == L'\\') {
        out.pop_back();
    }
    // a temporary folder that is a drive's root or next to it is a broken setup: nothing is cleaned there
    return out.size() > 6 ? out : std::wstring();
}

/// Walks `folder`. With `remove` the old files and the folders left empty are deleted. The value says whether
/// the folder is empty afterwards.
bool walk(const std::wstring& folder, std::uint64_t now, bool remove, TempUse& use, int depth, const std::stop_token& stop) {
    if (depth > 32 || stop.stop_requested()) {
        return false;
    }
    WIN32_FIND_DATAW found = {};
    const wil::unique_hfind find(FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH));
    if (!find) {
        return false;
    }
    bool empty = true;
    do {
        const std::wstring_view name = found.cFileName;
        if (name == L"." || name == L"..") {
            continue;
        }
        const std::wstring path = folder + L"\\" + found.cFileName;
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            empty = false; // a link or a junction: what it points to is not ours to clean
        } else if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (!walk(path, now, remove, use, depth + 1, stop) || !remove || !RemoveDirectoryW(path.c_str())) {
                empty = false;
            }
        } else if (temp_file_is_old(ticks(found.ftLastWriteTime), now)) {
            const std::uint64_t size = (static_cast<std::uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
            if (!remove) {
                use.bytes += size;
                ++use.files;
                empty = false;
            } else if (DeleteFileW(path.c_str())) {
                use.bytes += size;
                ++use.files;
            } else {
                empty = false; // in use
            }
        } else {
            empty = false;
        }
    } while (!stop.stop_requested() && FindNextFileW(find.get(), &found));
    if (stop.stop_requested()) {
        return false; // not looked through: not known to be empty
    }
    return empty;
}

TempUse temp_walk(bool remove, const std::stop_token& stop) {
    TempUse use;
    const std::wstring folder = temp_folder();
    if (!folder.empty()) {
        FILETIME now = {};
        GetSystemTimeAsFileTime(&now);
        walk(folder, ticks(now), remove, use, 0, stop);
    }
    return use;
}

} // namespace

BatteryInfo battery() {
    SYSTEM_POWER_STATUS status = {};
    return GetSystemPowerStatus(&status) ? battery_info(status.ACLineStatus, status.BatteryFlag, status.BatteryLifePercent) : BatteryInfo();
}

Plans power_plans() {
    Plans out;
    const std::vector<GUID> all = schemes();
    const auto active = active_scheme();
    for (std::size_t i = 0; i < all.size(); ++i) {
        out.names.push_back(scheme_name(all[i]));
        if (active && IsEqualGUID(all[i], *active)) {
            out.active = i;
        }
    }
    return out;
}

unsigned long set_power_plan(std::size_t index) {
    const std::vector<GUID> all = schemes();
    return index < all.size() ? PowerSetActiveScheme(nullptr, &all[index]) : ERROR_INVALID_PARAMETER;
}

std::optional<std::uint32_t> timeout(Timeout which) {
    const auto scheme = active_scheme();
    DWORD seconds = 0;
    if (!scheme || PowerReadACValueIndex(nullptr, &*scheme, which == Timeout::screen ? &kVideo : &kSleep, which == Timeout::screen ? &kVideoIdle : &kSleepIdle, &seconds) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    return seconds;
}

unsigned long set_timeout(Timeout which, std::uint32_t seconds) {
    const auto scheme = active_scheme();
    if (!scheme) {
        return ERROR_NOT_FOUND;
    }
    const GUID* group = which == Timeout::screen ? &kVideo : &kSleep;
    const GUID* setting = which == Timeout::screen ? &kVideoIdle : &kSleepIdle;
    if (const DWORD code = PowerWriteACValueIndex(nullptr, &*scheme, group, setting, seconds); code != ERROR_SUCCESS) {
        return code;
    }
    if (const DWORD code = PowerWriteDCValueIndex(nullptr, &*scheme, group, setting, seconds); code != ERROR_SUCCESS) {
        return code;
    }
    return PowerSetActiveScheme(nullptr, &*scheme); // takes the new values into use
}

std::vector<Drive> drives() {
    std::vector<Drive> out;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        const wchar_t root[] = {static_cast<wchar_t>(L'A' + i), L':', L'\\', L'\0'};
        ULARGE_INTEGER free_bytes = {}, total = {};
        if ((mask >> i & 1U) != 0 && GetDriveTypeW(root) == DRIVE_FIXED && GetDiskFreeSpaceExW(root, &free_bytes, &total, nullptr)) {
            out.push_back({root[0], free_bytes.QuadPart, total.QuadPart});
        }
    }
    return out;
}

std::optional<std::uint64_t> recycle_bin_bytes() {
    SHQUERYRBINFO info = {sizeof(info)};
    return SUCCEEDED(SHQueryRecycleBinW(nullptr, &info)) && info.i64Size >= 0 ? std::optional<std::uint64_t>(static_cast<std::uint64_t>(info.i64Size)) : std::nullopt;
}

unsigned long empty_recycle_bin(void* owner_window) {
    const HRESULT result = SHEmptyRecycleBinW(static_cast<HWND>(owner_window), nullptr, 0); // no flags: Windows asks and shows progress
    return SUCCEEDED(result) ? ERROR_SUCCESS : static_cast<unsigned long>(result);
}

TempUse measure_temp(std::stop_token stop) {
    return temp_walk(false, stop);
}

TempUse clean_temp(std::stop_token stop) {
    return temp_walk(true, stop);
}

} // namespace wincpp::settings
