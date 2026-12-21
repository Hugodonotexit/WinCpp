#include "signin.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <objbase.h>

#include <wil/resource.h>

#include <wincpp/registry.h>

#include "deskcore.h"

namespace wincpp::desktop {
namespace {

/// The user's list of what is started once. The machine's needs an administrator to take an entry off it.
constexpr wchar_t kOnce[] = LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\RunOnce)";
constexpr wchar_t kApproved[] = LR"(\Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\)";

/// The names Task Manager has switched off in one of its lists ("Run", "Run32", "StartupFolder"). An entry of the
/// machine's list is switched off in the machine's part or, by a user without administrator rights, in the user's:
/// both count.
std::vector<std::wstring> switched_off(std::wstring_view list) {
    std::vector<std::wstring> off;
    for (const std::wstring_view hive : {std::wstring_view(L"HKLM"), std::wstring_view(L"HKCU")}) {
        const std::wstring key = std::wstring(hive) + kApproved + std::wstring(list);
        const auto names = reg_value_names(key);
        if (!names) {
            continue;
        }
        for (const std::wstring& name : names.value()) {
            const auto value = reg_read(key, name);
            if (value && value.value() && value.value()->type == REG_BINARY && startup_off(value.value()->data)) {
                off.push_back(name);
            }
        }
    }
    return off;
}

std::vector<StartEntry> values_of(const std::wstring& key) {
    std::vector<StartEntry> entries;
    const auto names = reg_value_names(key);
    if (!names) {
        return entries;
    }
    for (const std::wstring& name : names.value()) {
        const auto value = reg_read(key, name);
        if (value && value.value()) {
            if (auto text = reg_as_string(*value.value())) {
                entries.push_back({name, std::move(*text)});
            }
        }
    }
    return entries;
}

std::wstring expanded(const std::wstring& text) {
    std::wstring out(32768, L'\0');
    const DWORD n = ExpandEnvironmentStringsW(text.c_str(), out.data(), static_cast<DWORD>(out.size()));
    if (n == 0 || n > out.size()) {
        return text;
    }
    out.resize(n - 1);
    return out;
}

/// A file, a shortcut or an address, opened as a double click would, without any message.
void open(const std::wstring& file, const wchar_t* options) {
    SHELLEXECUTEINFOW run = {sizeof(run)};
    run.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC | SEE_MASK_DOENVSUBST;
    run.lpFile = file.c_str();
    run.lpParameters = options;
    run.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&run);
}

void run(const std::wstring& command) {
    std::wstring line = expanded(command);
    if (line.empty()) {
        return;
    }
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information made;
    if (CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &made)) {
        return;
    }
    if (GetLastError() == ERROR_ELEVATION_REQUIRED) {
        return; // Windows starts no program with administrator rights at sign-in, and neither does this
    }
    // not a program by itself: a document, an address, or a line Windows' own way of reading makes sense of
    std::wstring file = expanded(command);
    const std::wstring options = PathGetArgsW(file.c_str());
    PathRemoveArgsW(file.data());
    PathUnquoteSpacesW(file.data());
    file.resize(std::wcslen(file.c_str()));
    if (!file.empty()) {
        open(file, options.empty() ? nullptr : options.c_str());
    }
}

std::vector<StartEntry> files_of(const KNOWNFOLDERID& id) {
    std::vector<StartEntry> entries;
    wil::unique_cotaskmem_string path;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &path))) {
        return entries;
    }
    std::error_code ec;
    for (std::filesystem::directory_iterator it(path.get(), ec), end; !ec && it != end; it.increment(ec)) {
        const DWORD attributes = GetFileAttributesW(it->path().c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
            continue; // desktop.ini, and what a user hid
        }
        entries.push_back({it->path().filename().native(), it->path().native()});
    }
    return entries;
}

} // namespace

std::vector<SigninProgram> signin_programs() {
    std::vector<SigninProgram> all;
    std::vector<std::wstring> seen;
    for (StartEntry& entry : startup_wanted(values_of(kOnce), {}, seen)) {
        all.push_back({SigninProgram::once, std::move(entry)});
    }
    static constexpr std::pair<const wchar_t*, const wchar_t*> kLists[] = {
        {LR"(HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Run)", L"Run"},
        {LR"(HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Run)", L"Run32"}, // where 32-bit programs write
        {LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\Run)", L"Run"},
    };
    for (const auto& [key, list] : kLists) {
        for (StartEntry& entry : startup_wanted(values_of(key), switched_off(list), seen)) {
            all.push_back({SigninProgram::command, std::move(entry)});
        }
    }
    const std::vector<std::wstring> off = switched_off(L"StartupFolder");
    for (const KNOWNFOLDERID& folder : {FOLDERID_CommonStartup, FOLDERID_Startup}) {
        for (StartEntry& entry : startup_wanted(files_of(folder), off, seen)) {
            all.push_back({SigninProgram::file, std::move(entry)});
        }
    }
    return all;
}

void start_signin_programs() {
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)); // shortcuts are opened through the shell's objects
    const auto leave = wil::scope_exit([com] {
        if (com) {
            CoUninitialize();
        }
    });
    for (const SigninProgram& one : signin_programs()) {
        if (one.kind == SigninProgram::file) {
            open(one.entry.command, nullptr);
        } else if (one.kind == SigninProgram::command || reg_delete_value(kOnce, one.entry.name)) {
            run(one.entry.command); // once only: off its list before it is started
        }
        Sleep(150); // a dozen programs starting in the same instant fight for the disk
    }
}

} // namespace wincpp::desktop
