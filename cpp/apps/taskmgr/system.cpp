#include "system.h"

#include <cstddef>

#include <windows.h>
#include <winternl.h>

#include <wil/resource.h>

namespace wincpp::taskmgr {

std::vector<Sample> snapshot() {
    // the list grows between the size query and the read, so leave room and try again when it was not enough
    std::vector<std::uint64_t> buffer(1 << 16); // aligned for the structures; 512 KB to start with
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

unsigned long end_process(std::uint32_t pid) noexcept {
    const wil::unique_process_handle process(OpenProcess(PROCESS_TERMINATE, FALSE, pid));
    if (!process) {
        return GetLastError();
    }
    return TerminateProcess(process.get(), 1) ? ERROR_SUCCESS : GetLastError();
}

unsigned long set_priority(std::uint32_t pid, unsigned long priority_class) noexcept {
    const wil::unique_process_handle process(OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid));
    if (!process) {
        return GetLastError();
    }
    return SetPriorityClass(process.get(), priority_class) ? ERROR_SUCCESS : GetLastError();
}

} // namespace wincpp::taskmgr
