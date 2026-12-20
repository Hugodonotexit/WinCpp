// "What is slow": plain findings from the figures at hand, for someone who does not read tables. No Windows call.
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "procs.h"

namespace wincpp::taskmgr {

struct Hint {
    enum class Kind {
        cpu,       // a program averages much processor: name, average %, now %
        cpu_full,  // the processor is nearly full
        memory,    // memory is nearly full: percent, the three biggest users
        disk,      // a disk is busy: its name, active %, MB/s
        disk_slow, // a disk answers slowly: its name, milliseconds, active %
        gpu,       // a program uses much of the graphics card: name, %
        hung,      // a window does not respond: its title, the program
        fine,      // nothing found
    } kind = Kind::fine;
    std::vector<std::wstring> args;
    bool operator==(const Hint&) const = default;
};

/// What the hints need beside the processes.
struct HintInput {
    float cpu = 0;            // the machine's load, percent
    float memory = 0;         // percent in use
    std::wstring disk;        // the busiest disk's name
    float disk_active = 0;    // percent
    double disk_bytes = 0;    // read + written per second on it
    float disk_response = 0;  // milliseconds
    std::vector<std::pair<std::uint32_t, std::wstring>> hung; // pid and title of windows that do not respond
};

/// Never empty: with nothing to say it holds the one hint `fine`.
std::vector<Hint> hints(std::span<const Proc> procs, const HintInput& input, wchar_t point);

} // namespace wincpp::taskmgr
