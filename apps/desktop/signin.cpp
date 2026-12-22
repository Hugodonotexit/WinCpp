// Starts the user's normal sign-in entries when WinCpp is the Winlogon shell.
// Entries disabled in Task Manager's Startup page are deliberately left alone.
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wil/resource.h>

#include <wincpp/registry.h>

namespace {

using namespace wincpp;
constexpr wchar_t kRun[] = LR"(Software\Microsoft\Windows\CurrentVersion\Run)";
constexpr wchar_t kRunOnce[] = LR"(Software\Microsoft\Windows\CurrentVersion\RunOnce)";
constexpr wchar_t kRun32[] = LR"(Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Run)";
constexpr wchar_t kRunOnce32[] = LR"(Software\WOW6432Node\Microsoft\Windows\CurrentVersion\RunOnce)";
constexpr wchar_t kApprovedRun[] = LR"(Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run)";
constexpr wchar_t kApprovedRun32[] = LR"(Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run32)";
constexpr wchar_t kApprovedFolder[] = LR"(Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\StartupFolder)";

bool same(std::wstring_view a, std::wstring_view b) {
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

bool disabled(std::wstring_view key, std::wstring_view name) {
    const auto value = reg_read(key, name);
    return value && value.value() && !value.value()->data.empty() && (value.value()->data.front() & 1U) != 0;
}

std::wstring expanded(std::wstring_view source) {
    DWORD size = ExpandEnvironmentStringsW(std::wstring(source).c_str(), nullptr, 0);
    if (size == 0 || size > 32768) return std::wstring(source);
    std::wstring out(size, L'\0');
    const DWORD wrote = ExpandEnvironmentStringsW(std::wstring(source).c_str(), out.data(), size);
    if (wrote == 0 || wrote > size) return std::wstring(source);
    out.resize(wrote - 1);
    return out;
}

bool seen_command(const std::vector<std::wstring>& seen, std::wstring_view command) {
    return std::any_of(seen.begin(), seen.end(), [&](const std::wstring& one) { return same(one, command); });
}

void launch_command(std::wstring command) {
    command = expanded(command);
    if (command.empty()) return;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION made{};
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT, nullptr, nullptr, &startup, &made)) {
        CloseHandle(made.hThread);
        CloseHandle(made.hProcess);
    }
}

void launch_file(const std::filesystem::path& file) {
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpFile = file.c_str();
    info.nShow = SW_SHOWNORMAL;
    (void)ShellExecuteExW(&info);
}

void start_registry_list(std::wstring_view hive, std::wstring_view subkey, std::wstring_view approved,
                         bool once, std::vector<std::wstring>& seen) {
    const std::wstring key = std::wstring(hive) + L"\\" + std::wstring(subkey);
    const auto names = reg_value_names(key);
    if (!names) return;
    for (const std::wstring& name : names.value()) {
        std::wstring approval_name = name;
        if (!approval_name.empty() && (approval_name.front() == L'!' || approval_name.front() == L'*')) approval_name.erase(approval_name.begin());
        if (same(approval_name, L"WinCppTaskbar") || same(approval_name, L"WinCppShell")) continue;
        if (disabled(std::wstring(hive) + L"\\" + std::wstring(approved), approval_name)) continue;
        const auto value = reg_read(key, name);
        if (!value || !value.value()) continue;
        const auto command = reg_as_string(*value.value());
        if (!command || command->empty() || seen_command(seen, *command)) continue;
        seen.push_back(*command);
        // RunOnce values are removed before launch, as Windows does, so a failed app is not looped at every sign-in.
        if (once) (void)reg_delete_value(key, name);
        launch_command(*command);
    }
}

void start_folder(REFKNOWNFOLDERID id, std::wstring_view hive, std::vector<std::wstring>& seen) {
    wil::unique_cotaskmem_string folder;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &folder)) || !folder) return;
    std::error_code ec;
    for (const auto& item : std::filesystem::directory_iterator(folder.get(), ec)) {
        if (ec) break;
        if (!item.is_regular_file(ec)) continue;
        const std::wstring name = item.path().filename().native();
        if (disabled(std::wstring(hive) + L"\\" + std::wstring(kApprovedFolder), name)) continue;
        const std::wstring command = item.path().native();
        if (seen_command(seen, command)) continue;
        seen.push_back(command);
        launch_file(item.path());
    }
}

} // namespace

void start_signin_programs() {
    // Persist the logon-session LUID, not a process mutex: Windows may restart a crashed shell in the same
    // session, and the Run/Startup entries must not be launched a second time.
    wil::unique_handle token;
    TOKEN_STATISTICS statistics{};
    DWORD size = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) ||
        !GetTokenInformation(token.get(), TokenStatistics, &statistics, sizeof(statistics), &size)) {
        return;
    }
    const std::wstring session = std::to_wstring(statistics.AuthenticationId.HighPart) + L":" +
        std::to_wstring(statistics.AuthenticationId.LowPart);
    constexpr std::wstring_view marker = LR"(HKCU\Software\WinCpp\Shell)";
    const auto previous = reg_read(marker, L"SignInSession");
    if (previous && previous.value() && reg_as_string(*previous.value()) == std::optional<std::wstring>(session)) {
        return;
    }
    if (!reg_write(marker, L"SignInSession", reg_sz(session))) {
        return; // do not risk starting the same list twice if the marker could not be saved
    }
    std::vector<std::wstring> seen;
    // RunOnce is handled first; HKLM entries are included only for elevated sign-ins, matching Windows' policy.
    start_registry_list(L"HKCU", kRunOnce, kApprovedRun, true, seen);
    start_registry_list(L"HKCU", kRunOnce32, kApprovedRun32, true, seen);
    if (IsUserAnAdmin()) {
        start_registry_list(L"HKLM", kRunOnce, kApprovedRun, true, seen);
        start_registry_list(L"HKLM", kRunOnce32, kApprovedRun32, true, seen);
    }
    start_registry_list(L"HKCU", kRun, kApprovedRun, false, seen);
    start_registry_list(L"HKCU", kRun32, kApprovedRun32, false, seen);
    start_registry_list(L"HKLM", kRun, kApprovedRun, false, seen);
    start_registry_list(L"HKLM", kRun32, kApprovedRun32, false, seen);
    start_folder(FOLDERID_Startup, L"HKCU", seen);
    start_folder(FOLDERID_CommonStartup, L"HKLM", seen);
}
