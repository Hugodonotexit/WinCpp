#include "sampler.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

#include <windows.h>

#include <dxgi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>

#include <wil/com.h>

#include "perf.h"

namespace wincpp::taskmgr {

namespace {

using Values = std::vector<std::pair<std::wstring, double>>;

std::uint64_t ticks(const FILETIME& t) noexcept {
    return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
}

/// The graphics cards of the machine, in Windows' order: the one the main screen hangs on first. The software
/// renderer every Windows has is left out.
std::vector<GpuUse> graphics_cards() {
    std::vector<GpuUse> out;
    wil::com_ptr_nothrow<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return out;
    }
    wil::com_ptr_nothrow<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 about = {};
        if (SUCCEEDED(adapter->GetDesc1(&about)) && (about.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
            GpuUse gpu;
            gpu.card = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(about.AdapterLuid.HighPart)) << 32) | about.AdapterLuid.LowPart;
            gpu.name = about.Description;
            gpu.memory = about.DedicatedVideoMemory;
            out.push_back(std::move(gpu));
        }
        adapter.reset();
    }
    return out;
}

/// A counter value as a whole number of bytes; a broken reading counts as nothing.
std::uint64_t whole(double value) noexcept {
    return std::isfinite(value) && value > 0 && value < 1e18 ? static_cast<std::uint64_t>(value) : 0;
}

double find(const Values& values, const std::wstring& name) noexcept {
    for (const auto& [key, value] : values) {
        if (key == name) {
            return value;
        }
    }
    return 0;
}

std::wstring registry_text(const wchar_t* key, const wchar_t* name) {
    wchar_t text[256] = {};
    DWORD size = sizeof(text) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, nullptr, text, &size) != ERROR_SUCCESS) {
        return {};
    }
    std::wstring out = text;
    while (!out.empty() && out.back() == L' ') {
        out.pop_back();
    }
    return out;
}

} // namespace

struct Sampler::Counters {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER disk_active = nullptr, disk_read = nullptr, disk_write = nullptr, disk_response = nullptr;
    PDH_HCOUNTER gpu_engine = nullptr, gpu_dedicated = nullptr, gpu_shared = nullptr;
    PDH_HCOUNTER net_receive = nullptr, net_send = nullptr, net_link = nullptr;
    PDH_HCOUNTER cpu_speed = nullptr;
    std::uint64_t idle = 0, busy = 0; // the processor times of the previous reading
    bool first = true;

    PDH_HCOUNTER add(const wchar_t* path) const noexcept {
        PDH_HCOUNTER counter = nullptr;
        return query != nullptr && PdhAddEnglishCounterW(query, path, 0, &counter) == ERROR_SUCCESS ? counter : nullptr;
    }

    static double value(PDH_HCOUNTER counter) noexcept {
        PDH_FMT_COUNTERVALUE v = {};
        if (counter == nullptr || PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, nullptr, &v) != ERROR_SUCCESS || v.CStatus != ERROR_SUCCESS) {
            return 0;
        }
        return std::isfinite(v.doubleValue) ? v.doubleValue : 0;
    }

    /// Every instance of a wildcard counter with its value.
    static Values all(PDH_HCOUNTER counter) {
        Values out;
        if (counter == nullptr) {
            return out;
        }
        // the room of the last reading is tried first: asking for the size is a whole reading of its own, and there
        // are ten of these every second
        thread_local std::vector<std::uint64_t> buffer(2048); // aligned for the structures; the names lie behind them
        DWORD size = static_cast<DWORD>(buffer.size() * sizeof(std::uint64_t)), count = 0;
        PDH_STATUS status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count, reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data()));
        if (status == static_cast<PDH_STATUS>(PDH_MORE_DATA)) {
            size = 0; // the size it names after a buffer that was too small is not to be relied on
            if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count, nullptr) != static_cast<PDH_STATUS>(PDH_MORE_DATA) || size == 0) {
                return out;
            }
            buffer.resize(size / sizeof(std::uint64_t) + size / (4 * sizeof(std::uint64_t)) + 1); // a quarter more: a program that starts adds lines
            size = static_cast<DWORD>(buffer.size() * sizeof(std::uint64_t));
            status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count, reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data()));
        }
        if (status != ERROR_SUCCESS) {
            return out;
        }
        const auto* items = reinterpret_cast<const PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        out.reserve(count);
        for (DWORD i = 0; i < count; ++i) {
            if (items[i].szName != nullptr && items[i].FmtValue.CStatus == ERROR_SUCCESS && std::isfinite(items[i].FmtValue.doubleValue)) {
                out.emplace_back(items[i].szName, items[i].FmtValue.doubleValue);
            }
        }
        return out;
    }
};

Sampler::Sampler() : counters_(std::make_unique<Counters>()) {
    Counters& c = *counters_;
    FILETIME idle_time = {}, kernel_time = {}, user_time = {};
    if (GetSystemTimes(&idle_time, &kernel_time, &user_time)) { // the first sample has a load to tell: what was worked since here
        c.idle = ticks(idle_time);
        c.busy = ticks(kernel_time) + ticks(user_time) - std::min(c.idle, ticks(kernel_time) + ticks(user_time));
        c.first = false;
    }
    if (PdhOpenQueryW(nullptr, 0, &c.query) != ERROR_SUCCESS) {
        c.query = nullptr;
        return;
    }
    c.disk_active = c.add(L"\\PhysicalDisk(*)\\% Disk Time");
    c.disk_read = c.add(L"\\PhysicalDisk(*)\\Disk Read Bytes/sec");
    c.disk_write = c.add(L"\\PhysicalDisk(*)\\Disk Write Bytes/sec");
    c.disk_response = c.add(L"\\PhysicalDisk(*)\\Avg. Disk sec/Transfer");
    c.gpu_engine = c.add(L"\\GPU Engine(*)\\Utilization Percentage");
    c.gpu_dedicated = c.add(L"\\GPU Adapter Memory(*)\\Dedicated Usage");
    c.gpu_shared = c.add(L"\\GPU Adapter Memory(*)\\Shared Usage");
    c.net_receive = c.add(L"\\Network Interface(*)\\Bytes Received/sec");
    c.net_send = c.add(L"\\Network Interface(*)\\Bytes Sent/sec");
    c.net_link = c.add(L"\\Network Interface(*)\\Current Bandwidth");
    c.cpu_speed = c.add(L"\\Processor Information(_Total)\\% Processor Performance");
    PdhCollectQueryData(c.query); // rates need a first reading to count from
}

Sampler::~Sampler() {
    if (counters_->query != nullptr) {
        PdhCloseQuery(counters_->query);
    }
}

PerfSample Sampler::sample() {
    Counters& c = *counters_;
    PerfSample s;

    FILETIME idle_time = {}, kernel_time = {}, user_time = {};
    if (GetSystemTimes(&idle_time, &kernel_time, &user_time)) {
        const std::uint64_t idle = ticks(idle_time), total = ticks(kernel_time) + ticks(user_time); // kernel time holds the idle time
        const std::uint64_t busy = total >= idle ? total - idle : 0;
        if (!c.first && idle >= c.idle && busy >= c.busy && (idle - c.idle) + (busy - c.busy) > 0) {
            const auto worked = static_cast<double>(busy - c.busy);
            s.cpu = static_cast<float>(100.0 * worked / (worked + static_cast<double>(idle - c.idle)));
        }
        c.idle = idle;
        c.busy = busy;
        c.first = false;
    }

    MEMORYSTATUSEX memory = {sizeof(memory)};
    if (GlobalMemoryStatusEx(&memory)) {
        s.memory_total = memory.ullTotalPhys;
        s.memory_used = memory.ullTotalPhys - std::min(memory.ullAvailPhys, memory.ullTotalPhys);
    }
    PERFORMANCE_INFORMATION info = {sizeof(info)};
    if (GetPerformanceInfo(&info, sizeof(info))) {
        const std::uint64_t page = info.PageSize;
        s.commit_used = info.CommitTotal * page;
        s.commit_limit = info.CommitLimit * page;
        s.cached = info.SystemCache * page;
        s.paged_pool = info.KernelPaged * page;
        s.nonpaged_pool = info.KernelNonpaged * page;
        s.processes = info.ProcessCount;
        s.threads = info.ThreadCount;
        s.handles = info.HandleCount;
    }
    s.uptime = GetTickCount64() / 1000;

    if (c.query == nullptr || PdhCollectQueryData(c.query) != ERROR_SUCCESS) {
        return s;
    }
    s.cpu_speed = static_cast<float>(std::clamp(Counters::value(c.cpu_speed), 0.0, 1000.0));

    const Values read = Counters::all(c.disk_read), write = Counters::all(c.disk_write), response = Counters::all(c.disk_response);
    for (const auto& [name, active] : Counters::all(c.disk_active)) {
        if (const auto disk = parse_disk(name)) {
            s.disks.push_back({disk->number, disk->letters, static_cast<float>(std::clamp(active, 0.0, 100.0)), std::max(find(read, name), 0.0),
                std::max(find(write, name), 0.0), static_cast<float>(std::clamp(find(response, name) * 1000.0, 0.0, 1e6))});
        }
    }
    std::sort(s.disks.begin(), s.disks.end(), [](const DiskUse& a, const DiskUse& b) { return a.number < b.number; });

    const Values send = Counters::all(c.net_send), link = Counters::all(c.net_link);
    for (const auto& [name, receive] : Counters::all(c.net_receive)) {
        const double speed = find(link, name);
        if (speed > 0 && !is_virtual_adapter(name)) { // no link speed: not connected
            s.adapters.push_back({name, std::max(receive, 0.0), std::max(find(send, name), 0.0), speed});
        }
    }
    std::sort(s.adapters.begin(), s.adapters.end(), [](const AdapterUse& a, const AdapterUse& b) { return a.name < b.name; });

    const Values engines = Counters::all(c.gpu_engine), dedicated = Counters::all(c.gpu_dedicated), shared = Counters::all(c.gpu_shared);
    s.gpu_by_process = gpu_by_process(engines);
    // the counters name a card by a number only; which cards there are, and what they are called, Windows' graphics
    // layer says. A card that came later (a dock, a driver that was installed) is found by asking again.
    static std::vector<GpuUse> cards = graphics_cards();
    const auto known = [](const Values& lines) {
        return std::all_of(lines.begin(), lines.end(), [](const auto& line) {
            const auto card = card_of(line.first);
            return !card || std::any_of(cards.begin(), cards.end(), [&card](const GpuUse& one) { return one.card == *card; });
        });
    };
    static int asked = 0;
    if (!known(dedicated) && ++asked % 10 == 1) { // the software renderer has a line too and is never a card: not every second
        cards = graphics_cards();
    }
    s.gpus = cards;
    if (s.gpus.empty() && (!engines.empty() || !dedicated.empty())) {
        s.gpus.push_back({}); // no names to be had: one card that stands for all the lines
    }
    for (GpuUse& gpu : s.gpus) {
        const bool all = cards.empty();
        const auto of_card = [&](const std::wstring& line) { return all || card_of(line) == gpu.card; };
        Values own;
        std::copy_if(engines.begin(), engines.end(), std::back_inserter(own), [&](const auto& line) { return of_card(line.first); });
        gpu.load = gpu_load(own);
        for (const auto& [name, value] : dedicated) {
            gpu.dedicated += of_card(name) ? whole(value) : 0;
        }
        for (const auto& [name, value] : shared) {
            gpu.shared += of_card(name) ? whole(value) : 0;
        }
    }
    return s;
}

Machine machine() {
    Machine m;
    constexpr const wchar_t* kKey = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    m.cpu_name = registry_text(kKey, L"ProcessorNameString");
    DWORD mhz = 0, size = sizeof(mhz);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kKey, L"~MHz", RRF_RT_REG_DWORD, nullptr, &mhz, &size) == ERROR_SUCCESS) {
        m.base_mhz = mhz;
    }
    m.logical = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    std::vector<std::uint64_t> buffer(bytes / sizeof(std::uint64_t) + 1);
    bytes = static_cast<DWORD>(buffer.size() * sizeof(std::uint64_t));
    auto* first = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data());
    if (GetLogicalProcessorInformationEx(RelationProcessorCore, first, &bytes)) {
        for (DWORD at = 0; at + sizeof(DWORD) * 2 <= bytes;) {
            const auto* entry = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(reinterpret_cast<const BYTE*>(first) + at);
            if (entry->Size == 0) {
                break;
            }
            m.cores += entry->Relationship == RelationProcessorCore ? 1U : 0U;
            at += entry->Size;
        }
    }
    return m;
}

} // namespace wincpp::taskmgr
