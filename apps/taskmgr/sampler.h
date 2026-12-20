// The whole machine's figures for the Performance page: one reading a second from Windows' performance counters.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace wincpp::taskmgr {

struct DiskUse {
    unsigned number = 0;
    std::wstring letters; // "C:" or "D: E:"
    float active = 0;     // percent of the time busy
    double read = 0, write = 0; // bytes per second
    float response_ms = 0;
};

struct AdapterUse {
    std::wstring name;
    double receive = 0, send = 0; // bytes per second
    double link = 0;              // bits per second
};

struct GpuUse {
    std::uint64_t card = 0; // the number Windows knows it by while it runs
    std::wstring name;      // "NVIDIA GeForce RTX 4070"; empty when Windows did not say
    float load = 0;         // percent
    std::uint64_t dedicated = 0, shared = 0; // bytes in use
    std::uint64_t memory = 0;                // bytes of its own; 0: it has none, or unknown
};

struct PerfSample {
    float cpu = 0;       // percent of all cores
    float cpu_speed = 0; // percent of the base frequency; 0 when unknown
    std::uint64_t memory_total = 0, memory_used = 0, commit_used = 0, commit_limit = 0, cached = 0, paged_pool = 0, nonpaged_pool = 0;
    std::uint32_t processes = 0, threads = 0, handles = 0;
    std::vector<DiskUse> disks;       // by number
    std::vector<AdapterUse> adapters; // connected network cards
    std::vector<GpuUse> gpus; // every graphics card, the main one first
    std::unordered_map<std::uint32_t, float> gpu_by_process; // percent, by pid
    std::uint64_t uptime = 0; // seconds
};

/// What does not change while the program runs.
struct Machine {
    std::wstring cpu_name;
    unsigned cores = 0, logical = 0;
    unsigned base_mhz = 0;
};
Machine machine();

class Sampler {
public:
    Sampler();
    ~Sampler();
    Sampler(const Sampler&) = delete;
    Sampler& operator=(const Sampler&) = delete;
    /// The figures since the previous call; call once a second. Counters Windows does not have stay zero.
    PerfSample sample();

private:
    struct Counters;
    std::unique_ptr<Counters> counters_;
};

} // namespace wincpp::taskmgr
