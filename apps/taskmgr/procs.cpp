#include "procs.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>

#include <windows.h>

#include <wincpp/utf16.h>

namespace wincpp::taskmgr {

namespace {

/// SYSTEM_PROCESS_INFORMATION as 64-bit Windows lays it out; winternl.h hides most of it behind "Reserved".
struct RawString {
    USHORT Length, MaximumLength; // bytes
    const wchar_t* Buffer;
};
struct RawProcess {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LONGLONG WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LONGLONG CreateTime, UserTime, KernelTime;
    RawString ImageName;
    LONG BasePriority;
    HANDLE UniqueProcessId, InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR UniqueProcessKey;
    SIZE_T PeakVirtualSize, VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage, QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage,
        PeakPagefileUsage, PrivatePageCount;
    LONGLONG ReadOperationCount, WriteOperationCount, OtherOperationCount, ReadTransferCount, WriteTransferCount, OtherTransferCount;
};
static_assert(sizeof(void*) != 8 || offsetof(RawProcess, UniqueProcessId) == 0x50, "the layout Windows documents for 64 bit");

std::uint64_t positive(LONGLONG v) noexcept {
    return v < 0 ? 0 : static_cast<std::uint64_t>(v);
}

std::wstring number(double value, int digits, wchar_t point) {
    wchar_t out[64];
    swprintf_s(out, L"%.*f", digits, value);
    std::wstring s = out;
    std::replace(s.begin(), s.end(), L'.', point);
    return s;
}

std::wstring grouped(std::uint64_t value) {
    std::wstring s = std::to_wstring(value);
    for (std::size_t at = s.size(); at > 3;) {
        at -= 3;
        s.insert(at, 1, L'\u00A0'); // a space that does not break the number
    }
    return s;
}

constexpr double kNoNumber = std::numeric_limits<double>::quiet_NaN();

} // namespace

std::vector<Sample> parse_snapshot(std::span<const std::byte> buffer) {
    std::vector<Sample> out;
    const auto begin = reinterpret_cast<std::uintptr_t>(buffer.data());
    std::size_t at = 0;
    while (at <= buffer.size() && buffer.size() - at >= sizeof(RawProcess)) {
        RawProcess raw;
        std::memcpy(&raw, buffer.data() + at, sizeof(raw)); // the buffer need not be aligned
        Sample s;
        s.pid = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(raw.UniqueProcessId));
        s.parent = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(raw.InheritedFromUniqueProcessId));
        s.cpu_time = positive(raw.UserTime) + positive(raw.KernelTime);
        s.memory = positive(raw.WorkingSetPrivateSize);
        s.commit = raw.PrivatePageCount;
        s.io_bytes = positive(raw.ReadTransferCount) + positive(raw.WriteTransferCount);
        s.threads = raw.NumberOfThreads;
        s.handles = raw.HandleCount;
        // the name is a pointer into the same buffer; one that points anywhere else is not followed
        const auto name = reinterpret_cast<std::uintptr_t>(raw.ImageName.Buffer);
        const std::size_t bytes = raw.ImageName.Length & ~std::size_t{1};
        if (name >= begin && name - begin <= buffer.size() && buffer.size() - (name - begin) >= bytes && bytes > 0) {
            s.name.resize(bytes / sizeof(wchar_t));
            std::memcpy(s.name.data(), buffer.data() + (name - begin), bytes);
        }
        out.push_back(std::move(s));
        if (raw.NextEntryOffset == 0) {
            break;
        }
        if (raw.NextEntryOffset < sizeof(RawProcess)) {
            break; // would step into this entry again
        }
        at += raw.NextEntryOffset;
    }
    return out;
}

std::vector<Proc> Tracker::update(std::span<const Sample> samples, std::uint64_t elapsed, unsigned cores) {
    std::vector<Proc> out;
    std::unordered_map<std::uint32_t, Last> now;
    out.reserve(samples.size());
    for (const Sample& s : samples) {
        if (s.pid == 0) {
            continue; // the idle "process": its time is the time nobody used
        }
        Proc p;
        p.pid = s.pid;
        p.parent = s.parent;
        p.name = s.name.empty() ? std::wstring(s.pid == 4 ? L"System" : L"?") : s.name;
        p.memory = s.memory;
        p.commit = s.commit;
        p.threads = s.threads;
        p.handles = s.handles;
        const auto before = last_.find(s.pid);
        // a smaller total means the pid now belongs to another process: no rate this time
        if (before != last_.end() && elapsed > 0 && s.cpu_time >= before->second.cpu_time && s.io_bytes >= before->second.io_bytes) {
            const double used = static_cast<double>(s.cpu_time - before->second.cpu_time);
            p.cpu = static_cast<float>(std::min(100.0, used * 100.0 / (static_cast<double>(elapsed) * std::max(cores, 1U))));
            p.disk = static_cast<double>(s.io_bytes - before->second.io_bytes) * 1e7 / static_cast<double>(elapsed);
        }
        // a plain mean for the first half minute, then each second counts for a thirtieth
        const bool same = before != last_.end() && s.cpu_time >= before->second.cpu_time;
        const std::uint32_t seen = same ? std::min<std::uint32_t>(before->second.seen + 1, 30) : 1;
        p.average = same ? before->second.average + (p.cpu - before->second.average) / static_cast<float>(seen) : p.cpu;
        now[s.pid] = {s.cpu_time, s.io_bytes, p.average, seen};
        out.push_back(std::move(p));
    }
    last_ = std::move(now);
    return out;
}

std::wstring format_cpu(float percent, wchar_t point) {
    return percent < 0.05F ? std::wstring(L"0%") : number(percent, 1, point) + L"%";
}

std::wstring format_memory(std::uint64_t bytes, wchar_t point) {
    const double mb = static_cast<double>(bytes) / 1'048'576.0;
    if (mb >= 1000) {
        return grouped(static_cast<std::uint64_t>(mb)) + L" MB";
    }
    return number(mb, mb >= 100 ? 0 : 1, point) + L" MB";
}

std::wstring format_rate(double bytes_per_second, wchar_t point) {
    const double mb = bytes_per_second / 1'048'576.0;
    return mb < 0.05 ? std::wstring(L"0 MB/s") : number(mb, 1, point) + L" MB/s";
}

std::wstring_view without_exe(std::wstring_view name) noexcept {
    return name.size() > 4 && iequals(name.substr(name.size() - 4), L".exe") ? name.substr(0, name.size() - 4) : name;
}

std::span<const ColumnInfo> columns(Page page) noexcept {
    static constexpr ColumnInfo kProcesses[] = {{L"Name", 300, false}, {L"CPU", 84, true}, {L"Memory", 110, true}, {L"Disk", 100, true}, {L"GPU", 80, true}, {L"Network", 100, true}};
    static constexpr ColumnInfo kDetails[] = {{L"Name", 240, false}, {L"PID", 70, true}, {L"CPU", 70, true}, {L"Memory", 110, true}, {L"Commit", 110, true},
        {L"Disk", 100, true}, {L"Threads", 80, true}, {L"Handles", 80, true}, {L"GPU", 70, true}, {L"Network", 100, true}, {L"Description", 280, false}};
    static constexpr ColumnInfo kServices[] = {{L"Name", 220, false}, {L"PID", 70, true}, {L"Description", 380, false}, {L"Status", 110, false}};
    static constexpr ColumnInfo kUsers[] = {{L"User", 280, false}, {L"Processes", 110, true}, {L"CPU", 84, true}, {L"Memory", 110, true}, {L"Disk", 100, true}};
    static constexpr ColumnInfo kHistory[] = {{L"Time", 170, false}, {L"CPU", 84, true}, {L"Memory", 100, true}, {L"Disk", 110, true}, {L"Busiest program", 320, false}};
    static constexpr ColumnInfo kRules[] = {{L"Program", 240, false}, {L"Condition", 260, false}, {L"Action", 300, false}, {L"Times acted", 120, true}};
    static constexpr ColumnInfo kSlow[] = {{L"Finding", 1080, false}};
    static constexpr ColumnInfo kSuspect[] = {{L"Program", 220, false}, {L"PID", 70, true}, {L"Level", 110, false}, {L"Why", 700, false}};
    static constexpr ColumnInfo kBoost[] = {{L"Switch", 330, false}, {L"State", 250, false}, {L"What it does", 1400, false}};
    static constexpr ColumnInfo kStartup[] = {{L"Name", 220, false}, {L"Status", 100, false}, {L"Command", 340, false}, {L"Source", 220, false}};
    switch (page) {
    case Page::processes: return kProcesses;
    case Page::details: return kDetails;
    case Page::services: return kServices;
    case Page::startup: return kStartup;
    case Page::users: return kUsers;
    case Page::history: return kHistory;
    case Page::rules: return kRules;
    case Page::slow: return kSlow;
    case Page::suspect: return kSuspect;
    case Page::boost: return kBoost;
    case Page::performance: break;
    }
    return {};
}

std::pair<int, bool> default_sort(Page page) noexcept {
    switch (page) {
    case Page::processes: return {1, true}; // CPU, largest first
    case Page::details: return {2, true};
    case Page::users: return {2, true};
    case Page::history: return {0, true}; // newest first
    case Page::suspect: return {2, true}; // the gravest first
    default: return {0, false}; // by name
    }
}

std::wstring clean_description(std::wstring_view raw) {
    std::wstring out;
    for (const wchar_t ch : raw) {
        if (ch == L'\0') {
            break; // the resource counts its terminator in
        }
        out.push_back(ch < L' ' || ch == 0x7F ? L' ' : ch);
    }
    const auto first = out.find_first_not_of(L' ');
    if (first == std::wstring::npos) {
        return {};
    }
    out = out.substr(first, out.find_last_not_of(L' ') - first + 1);
    if (out.size() > 120) {
        out.resize(120);
    }
    return out;
}

std::vector<Row> detail_rows(std::span<const Proc> procs, wchar_t point) {
    std::vector<Row> rows;
    rows.reserve(procs.size());
    for (const Proc& p : procs) {
        Row r;
        r.key = std::to_wstring(p.pid);
        r.cells = {p.name, std::to_wstring(p.pid), format_cpu(p.cpu, point), format_memory(p.memory, point), format_memory(p.commit, point), format_rate(p.disk, point),
            std::to_wstring(p.threads), std::to_wstring(p.handles), format_cpu(p.gpu, point), p.net < 0 ? std::wstring() : format_rate(p.net, point), p.description};
        r.sort = {kNoNumber, static_cast<double>(p.pid), p.cpu, static_cast<double>(p.memory), static_cast<double>(p.commit), p.disk, static_cast<double>(p.threads),
            static_cast<double>(p.handles), p.gpu, p.net, kNoNumber};
        r.pids = {p.pid};
        r.icon = p.path;
        rows.push_back(std::move(r));
    }
    return rows;
}

std::vector<Row> process_rows(std::span<const Proc> procs, wchar_t point) {
    struct Group {
        std::wstring name; // as the first process spells it
        std::wstring description, path; // of the first process that has them
        float cpu = 0, gpu = 0;
        std::uint64_t memory = 0;
        double disk = 0;
        double net = -1; // stays below 0 while none of its processes was measured
        std::vector<std::uint32_t> pids;
    };
    std::map<std::wstring, Group> groups; // by lowered name
    for (const Proc& p : procs) {
        Group& g = groups[lower(p.name)];
        if (g.pids.empty()) {
            g.name = without_exe(p.name);
        }
        if (g.description.empty()) {
            g.description = p.description;
        }
        if (g.path.empty()) {
            g.path = p.path;
        }
        g.cpu += p.cpu;
        g.gpu += p.gpu;
        g.memory += p.memory;
        g.disk += p.disk;
        if (p.net >= 0) {
            g.net = std::max(g.net, 0.0) + p.net;
        }
        g.pids.push_back(p.pid);
    }
    std::vector<Row> rows;
    rows.reserve(groups.size());
    for (auto& [key, g] : groups) {
        Row r;
        r.key = key;
        const float gpu = std::min(g.gpu, 100.0F);
        const float cpu = std::min(g.cpu, 100.0F);
        const std::wstring& title = g.description.empty() ? g.name : g.description;
        r.cells = {g.pids.size() > 1 ? title + L" (" + std::to_wstring(g.pids.size()) + L")" : title, format_cpu(cpu, point), format_memory(g.memory, point),
            format_rate(g.disk, point), format_cpu(gpu, point), g.net < 0 ? std::wstring() : format_rate(g.net, point)};
        r.sort = {kNoNumber, cpu, static_cast<double>(g.memory), g.disk, gpu, g.net};
        r.pids = std::move(g.pids);
        r.alias = key;
        r.icon = std::move(g.path);
        rows.push_back(std::move(r));
    }
    return rows;
}

std::optional<wchar_t> key_char(unsigned vk, bool shift) noexcept {
    if (vk == 0x08 || vk == 0x1B || vk == 0x20) { // Backspace, Esc, the space bar
        return static_cast<wchar_t>(vk);
    }
    if (vk >= '0' && vk <= '9') {
        return static_cast<wchar_t>(vk);
    }
    if (vk >= 'A' && vk <= 'Z') {
        return static_cast<wchar_t>(shift ? vk : vk + ('a' - 'A'));
    }
    return std::nullopt;
}

std::optional<std::wstring> typed(std::wstring_view current, wchar_t ch) {
    if (ch == 0x08) {
        if (current.empty()) {
            return std::nullopt;
        }
        // a character outside the first 65 536 is two units: both go
        const bool pair = current.size() >= 2 && current.back() >= 0xDC00 && current.back() <= 0xDFFF && current[current.size() - 2] >= 0xD800 && current[current.size() - 2] <= 0xDBFF;
        return std::wstring(current.substr(0, current.size() - (pair ? 2 : 1)));
    }
    if (ch == 0x1B) {
        return current.empty() ? std::nullopt : std::optional<std::wstring>(std::wstring());
    }
    if (ch < L' ' || ch == 0x7F) {
        return std::nullopt;
    }
    return std::wstring(current) + ch;
}

std::wstring lower(std::wstring_view s) {
    std::wstring out(s);
    if (!out.empty()) {
        CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    }
    return out;
}

void filter_rows(std::vector<Row>& rows, std::wstring_view lowered_query) {
    if (lowered_query.empty()) {
        return;
    }
    std::erase_if(rows, [&](const Row& r) {
        if (!r.cells.empty() && lower(r.cells[0]).find(lowered_query) != std::wstring::npos) {
            return false;
        }
        if (r.alias.find(lowered_query) != std::wstring::npos) {
            return false;
        }
        return std::none_of(r.pids.begin(), r.pids.end(), [&](std::uint32_t pid) { return std::to_wstring(pid) == lowered_query; });
    });
}

void sort_rows(std::vector<Row>& rows, std::size_t column, bool descending) {
    // the lowered text is made once per row, not once per comparison
    std::vector<std::pair<std::wstring, std::size_t>> text(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        text[i] = {column < rows[i].cells.size() ? lower(rows[i].cells[column]) : std::wstring(), i};
    }
    const auto value = [&](std::size_t i) { return column < rows[i].sort.size() ? rows[i].sort[column] : kNoNumber; };
    std::vector<std::size_t> order(rows.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const double x = value(a), y = value(b);
        int cmp = 0;
        if (std::isnan(x) || std::isnan(y)) {
            cmp = text[a].first.compare(text[b].first);
        } else if (x != y) {
            cmp = x < y ? -1 : 1;
        }
        if (cmp != 0) {
            return descending ? cmp > 0 : cmp < 0;
        }
        return rows[a].key < rows[b].key; // the same both ways: equal rows never swap places
    });
    std::vector<Row> sorted;
    sorted.reserve(rows.size());
    for (const std::size_t i : order) {
        sorted.push_back(std::move(rows[i]));
    }
    rows = std::move(sorted);
}

bool is_critical(std::wstring_view name, std::uint32_t pid) noexcept {
    if (pid == 0 || pid == 4) {
        return true;
    }
    static constexpr std::wstring_view kCritical[] = {L"csrss.exe", L"wininit.exe", L"smss.exe", L"lsass.exe", L"services.exe", L"winlogon.exe", L"Registry",
        L"Memory Compression", L"Secure System", L"System"};
    for (const std::wstring_view critical : kCritical) {
        if (iequals(name, critical)) {
            return true;
        }
    }
    return false;
}

} // namespace wincpp::taskmgr
