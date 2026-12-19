#include "hints.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace wincpp::taskmgr {

namespace {

struct Group {
    std::wstring name;
    std::size_t count = 0;
    float average = 0, now = 0, gpu = 0;
    std::uint64_t memory = 0;

    std::wstring title() const { return count > 1 ? name + L" (" + std::to_wstring(count) + L")" : name; }
};

std::wstring whole(double value) {
    return std::to_wstring(std::isfinite(value) ? std::lround(std::clamp(value, 0.0, 1e9)) : 0L);
}

} // namespace

std::vector<Hint> hints(std::span<const Proc> procs, const HintInput& input, wchar_t point) {
    std::map<std::wstring, Group> by_name; // by lowered exe name, as the Processes page groups
    for (const Proc& p : procs) {
        Group& g = by_name[lower(p.name)];
        if (g.count == 0 || (g.name == without_exe(p.name) && !p.description.empty())) {
            g.name = p.description.empty() ? std::wstring(without_exe(p.name)) : p.description;
        }
        ++g.count;
        g.average += p.average;
        g.now += p.cpu;
        g.gpu = std::max(g.gpu, p.gpu);
        g.memory += p.memory;
    }
    std::vector<const Group*> groups;
    groups.reserve(by_name.size());
    for (const auto& [key, g] : by_name) {
        groups.push_back(&g);
    }
    std::vector<Hint> out;

    std::stable_sort(groups.begin(), groups.end(), [](const Group* a, const Group* b) { return a->average > b->average; });
    for (std::size_t i = 0; i < groups.size() && i < 3; ++i) {
        if (groups[i]->average >= 8.0F) {
            out.push_back({Hint::Kind::cpu, {groups[i]->title(), whole(std::min(groups[i]->average, 100.0F)), whole(std::min(groups[i]->now, 100.0F))}});
        }
    }
    if (input.cpu > 90.0F) {
        out.push_back({Hint::Kind::cpu_full, {}});
    }
    if (input.memory >= 80.0F) {
        std::stable_sort(groups.begin(), groups.end(), [](const Group* a, const Group* b) { return a->memory > b->memory; });
        std::wstring biggest;
        for (std::size_t i = 0; i < groups.size() && i < 3; ++i) {
            biggest += (i > 0 ? L"; " : L"") + groups[i]->title() + L" \x2014 " + format_memory(groups[i]->memory, point);
        }
        out.push_back({Hint::Kind::memory, {whole(input.memory), std::move(biggest)}});
    }
    constexpr double kMb = 1024.0 * 1024.0;
    if (input.disk_active > 90.0F || input.disk_bytes > 150.0 * kMb) {
        out.push_back({Hint::Kind::disk, {input.disk, whole(input.disk_active), whole(input.disk_bytes / kMb)}});
    }
    if (input.disk_response > 50.0F && input.disk_active > 50.0F) {
        out.push_back({Hint::Kind::disk_slow, {input.disk, whole(input.disk_response), whole(input.disk_active)}});
    }
    std::stable_sort(groups.begin(), groups.end(), [](const Group* a, const Group* b) { return a->gpu > b->gpu; });
    if (!groups.empty() && groups.front()->gpu >= 50.0F) {
        out.push_back({Hint::Kind::gpu, {groups.front()->title(), whole(groups.front()->gpu)}});
    }
    for (std::size_t i = 0; i < input.hung.size() && i < 5; ++i) {
        const auto& [pid, title] = input.hung[i];
        const auto owner = std::find_if(procs.begin(), procs.end(), [&](const Proc& p) { return p.pid == pid; });
        out.push_back({Hint::Kind::hung, {title.substr(0, 80), owner == procs.end() ? L"PID " + std::to_wstring(pid) : owner->name}});
    }
    if (out.empty()) {
        out.push_back({Hint::Kind::fine, {}});
    }
    return out;
}

} // namespace wincpp::taskmgr
