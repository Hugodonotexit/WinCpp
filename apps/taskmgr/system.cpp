#include "system.h"

#include <cstddef>

#include <windows.h>
#include <winternl.h>

#include <wil/resource.h>

namespace wincpp::taskmgr {

std::vector<Sample> snapshot() {
    // the list grows between the size query and the read, so leave room and try again when it was not enough.
    // The room is kept from one reading to the next: a list that outgrew it once would cost two readings every second
    thread_local std::vector<std::uint64_t> buffer(1 << 16); // aligned for the structures; 512 KB to start with
    for (int attempt = 0; attempt < 6; ++attempt) {
        ULONG needed = 0;
        const NTSTATUS status = NtQuerySystemInformation(SystemProcessInformation, buffer.data(), static_cast<ULONG>(buffer.size() * sizeof(std::uint64_t)), &needed);
        if (NT_SUCCESS(status)) {
            const std::size_t used = std::min<std::size_t>(needed, buffer.size() * sizeof(std::uint64_t));
            return parse_snapshot({reinterpret_cast<const std::byte*>(buffer.data()), used});
        }
        if (status != static_cast<NTSTATUS>(0xC0000004L)) { // STATUS_INFO_LENGTH_MISMATCH
            break;
        }
        buffer.resize(std::max<std::size_t>(buffer.size() * 2, needed / sizeof(std::uint64_t) + 4096));
    }
    return {};
}

std::uint64_t now_ticks() noexcept {
    ULONGLONG ticks = 0;
    QueryUnbiasedInterruptTime(&ticks);
    return ticks;
}

unsigned core_count() noexcept {
    const DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return n == 0 ? 1 : n;
}

unsigned memory_percent() noexcept {
    MEMORYSTATUSEX status = {sizeof(status)};
    return GlobalMemoryStatusEx(&status) ? status.dwMemoryLoad : 0;
}

wchar_t decimal_point() noexcept {
    wchar_t text[8] = {};
    return GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, text, static_cast<int>(std::size(text))) > 1 ? text[0] : L'.';
}

std::optional<std::wstring> exe_path(std::uint32_t pid) {
    const wil::unique_process_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process) {
        return std::nullopt;
    }
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process.get(), 0, path.data(), &size)) {
        return std::nullopt;
    }
    path.resize(size);
    return path;
}

std::vector<std::pair<std::uint32_t, std::wstring>> hung_windows() {
    std::vector<std::pair<std::uint32_t, std::wstring>> out;
    EnumWindows(
        [](HWND window, LPARAM param) -> BOOL {
            auto& found = *reinterpret_cast<std::vector<std::pair<std::uint32_t, std::wstring>>*>(param);
            if (IsWindowVisible(window) && GetWindow(window, GW_OWNER) == nullptr && IsHungAppWindow(window)) {
                wchar_t title[200] = {};
                InternalGetWindowText(window, title, 200); // does not ask the window, which would not answer
                DWORD pid = 0;
                GetWindowThreadProcessId(window, &pid);
                if (title[0] != L'\0' && pid != 0) {
                    found.emplace_back(pid, title);
                }
            }
            return found.size() < 20;
        },
        reinterpret_cast<LPARAM>(&out));
    return out;
}

std::optional<std::wstring> process_user(std::uint32_t pid) {
    const wil::unique_process_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    wil::unique_handle token;
    if (!process || !OpenProcessToken(process.get(), TOKEN_QUERY, &token)) {
        return std::nullopt;
    }
    alignas(TOKEN_USER) std::byte buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE] = {};
    DWORD used = 0;
    if (!GetTokenInformation(token.get(), TokenUser, buffer, sizeof(buffer), &used)) {
        return std::nullopt;
    }
    wchar_t name[257] = {}, domain[257] = {};
    DWORD name_size = 257, domain_size = 257;
    SID_NAME_USE use = SidTypeUnknown;
    if (!LookupAccountSidW(nullptr, reinterpret_cast<const TOKEN_USER*>(buffer)->User.Sid, name, &name_size, domain, &domain_size, &use)) {
        return std::nullopt;
    }
    return domain[0] != L'\0' ? std::wstring(domain) + L"\\" + name : std::wstring(name);
}

std::optional<std::filesystem::path> history_path() {
    wchar_t local[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return std::nullopt;
    }
    return std::filesystem::path(local) / L"WinCpp" / L"taskmgr-history.tsv";
}

bool append_text(const std::filesystem::path& file, std::string_view text) noexcept {
    std::error_code ignored;
    std::filesystem::create_directories(file.parent_path(), ignored);
    const wil::unique_hfile out(CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    DWORD written = 0;
    return out && WriteFile(out.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size();
}

std::int64_t unix_now() noexcept {
    FILETIME now = {};
    GetSystemTimeAsFileTime(&now);
    const std::uint64_t ticks = (static_cast<std::uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
    return static_cast<std::int64_t>(ticks / 10'000'000ULL) - 11'644'473'600LL;
}

std::wstring local_time_text(std::int64_t unix_seconds) {
    if (unix_seconds < 0 || unix_seconds > 400'000'000'000LL) {
        return {};
    }
    const std::uint64_t ticks = (static_cast<std::uint64_t>(unix_seconds) + 11'644'473'600ULL) * 10'000'000ULL;
    const FILETIME utc = {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME universal = {}, local = {};
    if (!FileTimeToSystemTime(&utc, &universal) || !SystemTimeToTzSpecificLocalTime(nullptr, &universal, &local)) {
        return {};
    }
    wchar_t date[64] = {}, time[64] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, time, 64);
    return std::wstring(date) + L"  " + time;
}

unsigned long end_process(std::uint32_t pid) noexcept {
    const wil::unique_process_handle process(OpenProcess(PROCESS_TERMINATE, FALSE, pid));
    if (!process) {
        return GetLastError();
    }
    return TerminateProcess(process.get(), 1) ? ERROR_SUCCESS : GetLastError();
}

std::optional<unsigned long> priority_of(std::uint32_t pid) noexcept {
    const wil::unique_process_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    const DWORD priority = process ? GetPriorityClass(process.get()) : 0;
    return priority != 0 ? std::optional<unsigned long>(priority) : std::nullopt;
}

unsigned long set_priority(std::uint32_t pid, unsigned long priority_class) noexcept {
    const wil::unique_process_handle process(OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid));
    if (!process) {
        return GetLastError();
    }
    return SetPriorityClass(process.get(), priority_class) ? ERROR_SUCCESS : GetLastError();
}

} // namespace wincpp::taskmgr
