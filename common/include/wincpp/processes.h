// Processes: who runs, with which rights, and starting this program again elevated.
#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp {

struct ProcessInfo {
    unsigned long pid = 0;
    unsigned long parent = 0;
    std::wstring exe; // file name only, as Toolhelp reports it
};

std::vector<ProcessInfo> list_processes();
/// Whether a process with this exe name (any case) is running.
bool process_running(std::wstring_view exe_name);
/// Whether this process has administrator rights (an elevated token).
bool is_elevated() noexcept;
/// Starts this exe again through UAC with `args`. False when the user said no or the start failed.
bool relaunch_elevated(std::wstring_view args);
/// Starts `exe` with `args` (already quoted where needed), without a window, and waits for it. The value is its exit code.
Result<unsigned long> run_and_wait(const std::filesystem::path& exe, std::wstring_view args);
struct Captured {
    unsigned long code = 0;
    std::string output; // what the program wrote to its output and error streams, at most 64 KB
};
/// The same, without a window, keeping what the program printed.
Result<Captured> run_captured(const std::filesystem::path& exe, std::wstring_view args);
/// Ends every process with this exe name (any case). The value is how many were ended.
std::size_t kill_processes(std::wstring_view exe_name);

} // namespace wincpp
