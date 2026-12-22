// wincpp-shell: puts the WinCpp taskbar and desktop in the place of Explorer's, and guards the session after.
//
// wincpp-shell             started at sign-in. Starts wincpp-desktop --desktop, waits until it and the WinCpp taskbar
//                          (wincpp-taskbar --replace, started at sign-in by its own component) are on screen, and only
//                          then ends the Explorer that is the shell. If they do not come within half a minute, the
//                          desktop it started is closed again and Explorer stays.
//                          From then on it looks every two seconds: when no shell is there and the taskbar or the
//                          desktop has been gone for three looks, it starts Explorer again. When Explorer is back by
//                          any way (Ctrl+Alt+Del, Task Manager, "explorer.exe"), our desktop steps aside.
// wincpp-shell --restore   starts Explorer if no shell is running, and does nothing else. The installer runs it on
//                          uninstall.
// wincpp-shell --guard N   started by the first copy, never by hand: waits for process N (that copy) to end, and if
//                          no shell is left then, starts Explorer. The first copy starts a new guard when its guard
//                          ends, so ending either one in Task Manager leaves the session guarded.
//
// It writes nothing and depends on one setting only, the installer's start at sign-in. Windows' own rule stays as
// it is: a shell that crashes is started again by Windows (AutoRestartShell). Explorer is ended with exit code 1,
// which Windows takes as "ended on purpose"; should a Windows version start it again all the same, this program
// sees Explorer as the shell and closes our desktop. Folder windows of Explorer are other processes and are left
// alone.

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <windows.h>

#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/shellmarks.h>
#include <wincpp/utf16.h>

#include "deskcore.h"

void start_signin_programs();

using namespace wincpp;
namespace dk = wincpp::desktop;

namespace {

/// A window of the class that carries the mark: a preview of the taskbar or the desktop does not count.
HWND marked(const wchar_t* window_class, const wchar_t* mark) {
    for (HWND found = FindWindowExW(nullptr, nullptr, window_class, nullptr); found != nullptr; found = FindWindowExW(nullptr, found, window_class, nullptr)) {
        if (GetPropW(found, mark) != nullptr) {
            return found;
        }
    }
    return nullptr;
}

bool taskbar_up() {
    return marked(shellmarks::kTaskbarClass, shellmarks::kTaskbarMark) != nullptr;
}

HWND our_desktop() {
    return marked(shellmarks::kDesktopClass, shellmarks::kDesktopMark);
}

std::filesystem::path explorer_exe() {
    wchar_t windows[MAX_PATH] = {};
    const UINT n = GetWindowsDirectoryW(windows, MAX_PATH);
    return n > 0 && n < MAX_PATH ? std::filesystem::path(windows) / L"explorer.exe" : std::filesystem::path();
}

/// The process behind the shell's desktop window, opened only when it is Windows' own explorer.exe.
wil::unique_process_handle shell_explorer(DWORD access) {
    const HWND desktop = GetShellWindow();
    DWORD id = 0;
    if (desktop == nullptr || GetWindowThreadProcessId(desktop, &id) == 0 || id == 0) {
        return {};
    }
    wil::unique_process_handle process(OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id));
    wchar_t image[MAX_PATH] = {};
    DWORD size = MAX_PATH;
    if (!process || !QueryFullProcessImageNameW(process.get(), 0, image, &size)) {
        return {};
    }
    std::error_code ec;
    const std::filesystem::path own = explorer_exe();
    return !own.empty() && std::filesystem::equivalent(image, own, ec) ? std::move(process) : wil::unique_process_handle();
}

bool explorer_is_shell() {
    return static_cast<bool>(shell_explorer(0));
}

bool start(const std::filesystem::path& exe, std::wstring_view arguments) {
    std::wstring line = L"\"" + exe.native() + L"\"";
    if (!arguments.empty()) {
        line += L' ';
        line += arguments;
    }
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information made;
    return CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &made) != FALSE;
}

std::filesystem::path app_runtime_exe() {
    wchar_t system[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(system, MAX_PATH);
    return length > 0 && length < MAX_PATH ? std::filesystem::path(system) / L"ShellAppRuntime.exe" : std::filesystem::path();
}

/// Windows' host for Store apps in this session, opened with `access`: by its name and by where its file lies.
std::vector<wil::unique_process_handle> app_runtimes(DWORD access) {
    std::vector<wil::unique_process_handle> out;
    const std::filesystem::path runtime = app_runtime_exe();
    DWORD here = 0;
    if (runtime.empty() || !ProcessIdToSessionId(GetCurrentProcessId(), &here)) {
        return out;
    }
    for (const ProcessInfo& one : list_processes()) {
        DWORD session = 0;
        if (!iequals(one.exe, L"ShellAppRuntime.exe") || !ProcessIdToSessionId(one.pid, &session) || session != here) {
            continue;
        }
        wil::unique_process_handle process(OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, one.pid));
        wchar_t image[MAX_PATH] = {};
        DWORD size = MAX_PATH;
        std::error_code ec;
        if (process && QueryFullProcessImageNameW(process.get(), 0, image, &size) && std::filesystem::equivalent(image, runtime, ec)) {
            out.push_back(std::move(process));
        }
    }
    return out;
}

/// Windows' host for Store apps (see start_app_runtime) takes the shell's place while it runs: it owns the desktop
/// window Windows asks for. An Explorer started beside it finds a shell there and shows no taskbar and no desktop,
/// so the screen stays black. It is ended, in this session only, before Explorer is asked back.
void end_app_runtime() {
    for (const wil::unique_process_handle& process : app_runtimes(PROCESS_TERMINATE | SYNCHRONIZE)) {
        if (TerminateProcess(process.get(), 0)) {
            WaitForSingleObject(process.get(), 3000);
        }
    }
    for (int i = 0; i < 20 && GetShellWindow() != nullptr && !explorer_is_shell(); ++i) {
        Sleep(100); // its desktop window goes a moment after the process
    }
}

constexpr wchar_t kWinlogon[] = LR"(HKCU\Software\Microsoft\Windows NT\CurrentVersion\Winlogon)";

bool registered_shell() {
    const auto value = reg_read(kWinlogon, L"Shell");
    if (!value || !value.value()) {
        return false;
    }
    const auto command = reg_as_string(*value.value());
    if (!command || command->empty()) {
        return false;
    }
    std::wstring path = *command;
    if (path.front() == L'"') {
        path.erase(path.begin());
        path.resize(path.find(L'"'));
    } else if (const auto exe = path.find(L".exe"); exe != std::wstring::npos) {
        path.resize(exe + 4);
    } else {
        path.resize(path.find(L' '));
    }
    std::error_code ec;
    return std::filesystem::equivalent(path, exe_path(), ec);
}

std::filesystem::path sibling_exe(const wchar_t* folder, const wchar_t* name);

bool start_explorer() {
    const std::filesystem::path exe = explorer_exe();
    if (exe.empty()) {
        return false;
    }
    end_app_runtime();
    const std::filesystem::path taskbar = sibling_exe(L"taskbar", L"wincpp-taskbar.exe");
    if (!taskbar.empty()) {
        (void)start(taskbar, L"--restore");
    }
    // With a custom Winlogon shell, Explorer started as an ordinary process may only open a folder. Temporarily
    // lend this user's Shell value to Explorer so it can become the session shell; restore WinCpp immediately after.
    const auto old = reg_read(kWinlogon, L"Shell");
    const bool lent = registered_shell() && old && old.value() &&
        static_cast<bool>(reg_write(kWinlogon, L"Shell", reg_sz(L"explorer.exe")));
    const auto restore = wil::scope_exit([&] {
        if (lent && old && old.value()) {
            (void)reg_write(kWinlogon, L"Shell", *old.value());
        }
    });
    if (!start(exe, {})) {
        return false;
    }
    for (int i = 0; i < 100 && !explorer_is_shell(); ++i) {
        Sleep(100);
    }
    return explorer_is_shell();
}

/// Store apps (Snipping Tool, Calculator, Windows' own Settings) are started through services Explorer hosts while
/// it is the shell; without them their start ends in "class not registered" and a process without a window.
/// Windows has a small host for exactly this, for machines whose shell is not Explorer: it is started once Explorer's
/// shell is gone, and left alone where it runs already.
void start_app_runtime() {
    const std::filesystem::path runtime = app_runtime_exe();
    if (runtime.empty() || GetShellWindow() != nullptr || process_running(L"ShellAppRuntime.exe")) {
        return;
    }
    std::error_code ec;
    if (std::filesystem::exists(runtime, ec)) {
        (void)start(runtime, {});
    }
}

/// The host holds some 40 MB and is asked for something only when a Store app starts. It cannot be started for
/// that moment alone: any program may start a Store app (a picture opened from a browser, a settings link), and
/// Windows tells nobody beforehand. So it stays, and the memory it has not touched lately is handed back to Windows;
/// what it needs again comes back by itself.
void rest_app_runtime() {
    for (const wil::unique_process_handle& process : app_runtimes(PROCESS_SET_QUOTA)) {
        SetProcessWorkingSetSize(process.get(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    }
}

/// Installed, each program has its own folder; in a build folder they lie side by side.
std::filesystem::path sibling_exe(const wchar_t* folder, const wchar_t* name) {
    const std::filesystem::path here = exe_path().parent_path();
    std::error_code ec;
    for (const std::filesystem::path& candidate : {here.parent_path() / folder / name, here / name}) {
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

std::filesystem::path desktop_exe() {
    return sibling_exe(L"desktop", L"wincpp-desktop.exe");
}

void close_our_desktop();

void start_missing() {
    if (our_desktop() == nullptr) {
        const auto desktop = desktop_exe();
        if (!desktop.empty()) {
            (void)start(desktop, L"--desktop");
        }
    }
    if (!taskbar_up()) {
        const auto taskbar = sibling_exe(L"taskbar", L"wincpp-taskbar.exe");
        if (!taskbar.empty()) {
            (void)start(taskbar, L"--replace");
        }
    }
}

bool bring_up_without_explorer() {
    start_missing(); // launch once, then wait for the two marked windows; do not flood slow starts
    for (int tenths = 0; tenths < 300; ++tenths) {
        if (taskbar_up() && our_desktop() != nullptr) {
            return true;
        }
        Sleep(100);
    }
    close_our_desktop();
    return false;
}

void close_our_desktop() {
    if (const HWND desktop = our_desktop()) {
        PostMessageW(desktop, WM_CLOSE, 0, 0);
    }
}

/// Explorer stays the shell until both of ours are up. True when it was ended.
bool take_over() {
    const std::filesystem::path desktop = desktop_exe();
    if (desktop.empty() || !start(desktop, L"--desktop")) {
        return false;
    }
    for (int seconds = 0;; ++seconds) {
        switch (dk::shell_step(taskbar_up(), our_desktop() != nullptr, seconds)) {
        case dk::ShellStep::give_up:
            close_our_desktop(); // only the one this program asked for; a taskbar that came half way has its own watchdog
            return false;
        case dk::ShellStep::take_over: {
            // exit code 1: Windows starts a shell again only after one that ended otherwise
            const wil::unique_process_handle explorer = shell_explorer(PROCESS_TERMINATE);
            return explorer && TerminateProcess(explorer.get(), 1) != FALSE;
        }
        case dk::ShellStep::wait:
            break;
        }
        Sleep(1000);
    }
}

/// The second copy, which watches this one.
wil::unique_process_handle start_guard() {
    const std::filesystem::path self = exe_path();
    std::wstring line = L"\"" + self.native() + L"\" --guard " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information made;
    if (!CreateProcessW(self.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &made)) {
        return {};
    }
    return wil::unique_process_handle(std::exchange(made.hProcess, nullptr));
}

int guard(unsigned long id) {
    const wil::unique_process_handle watched(OpenProcess(SYNCHRONIZE, FALSE, id));
    if (watched) {
        WaitForSingleObject(watched.get(), INFINITE);
    }
    Sleep(3000); // at sign-out both copies are ended: this one does not get this far
    // the first copy is gone, by a crash or by a hand in Task Manager. With Explorer as the shell nothing is
    // missing; without it nobody is left to notice a taskbar that goes away, so the session goes back to Explorer
    if (!explorer_is_shell()) {
        close_our_desktop();
        return start_explorer() ? 0 : 1;
    }
    return 0;
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    const std::wstring_view rest = arguments != nullptr ? arguments : L"";
    if (rest == L"--restore") {
        return explorer_is_shell() || start_explorer() ? 0 : 1;
    }
    if (const auto watched = dk::guarded_process(rest)) {
        return guard(*watched);
    }
    if (!rest.empty()) {
        return 2;
    }
    const wil::unique_mutex_nothrow only(CreateMutexW(nullptr, FALSE, L"Local\\WinCppShell"));
    if (!only || GetLastError() == ERROR_ALREADY_EXISTS) {
        return 0;
    }
    // Windows starts a registered WinCpp shell before Explorer. Bring up our desktop and taskbar ourselves;
    // when launched manually from an Explorer session, retain the safe hand-over path.
    bool ours = false;
    if (explorer_is_shell()) {
        ours = take_over();
    } else if (our_desktop() != nullptr && taskbar_up()) {
        ours = true; // restarted by the watchdog; the session is already ours
    } else {
        ours = bring_up_without_explorer();
        if (!ours) {
            return start_explorer() ? 0 : 1;
        }
    }
    // The helper stores the logon-session id, so a crash restart cannot replay startup entries.
    if (ours && registered_shell()) {
        start_signin_programs();
    }
    wil::unique_process_handle guarding = start_guard();
    unsigned looks = 0; // two seconds apart
    int restarts = 0;
    for (int missing = 0;;) {
        if (!guarding || WaitForSingleObject(guarding.get(), 2000) != WAIT_TIMEOUT) {
            if (guarding) {
                guarding.reset();
                Sleep(2000); // at sign-out the guard is ended first: no new one then, this copy is next
            }
            guarding = start_guard();
            if (!guarding) {
                Sleep(2000);
            }
        }
        if (explorer_is_shell()) {
            if (ours) {
                close_our_desktop(); // Explorer is back: its desktop is the one to see
                ours = false;
            }
            missing = 0;
            continue;
        }
        if (looks % 15 == 0) {
            start_app_runtime(); // at once, and every half minute: also after it ended by itself
        } else if (looks % 30 == 20) {
            rest_app_runtime(); // once a minute, never right after its start
        }
        ++looks;
        if (ours && taskbar_up() && our_desktop() != nullptr) {
            missing = 0;
            restarts = 0;
        } else if (ours && ++missing >= dk::kMissingChecks) {
            missing = 0;
            if (restarts < 5) {
                ++restarts;
                start_missing();
            } else {
                close_our_desktop();
                ours = false;
                if (!start_explorer()) {
                    return 1;
                }
                Sleep(5000); // time to become the shell before the next look
            }
        }
    }
}
