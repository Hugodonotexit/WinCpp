// Processes: who runs, with which rights, and starting this program again elevated.
#pragma once
#include <string>
#include <string_view>
#include <vector>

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

} // namespace wincpp
