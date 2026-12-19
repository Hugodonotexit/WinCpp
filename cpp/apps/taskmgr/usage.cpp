#include "usage.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>

#include <wincpp/utf16.h>

namespace wincpp::taskmgr {

namespace {

const double kNoNumber = std::numeric_limits<double>::quiet_NaN();

/// A number field of the log; nothing when it is not a finite number in [low, high].
std::optional<double> number(std::string_view field, double low, double high) {
    double value = 0;
    const auto [end, error] = std::from_chars(field.data(), field.data() + field.size(), value);
    if (error != std::errc() || end != field.data() + field.size() || !std::isfinite(value) || value < low || value > high) {
        return std::nullopt;
    }
    return value;
}

std::string fixed(double value) {
    char text[64] = {};
    const auto [end, error] = std::to_chars(text, text + sizeof(text), value, std::chars_format::fixed, 1);
    return error == std::errc() ? std::string(text, end) : std::string("0");
}

std::optional<Minute> parse_line(std::string_view line) {
    std::string_view fields[5];
    for (std::size_t i = 0; i < 5; ++i) {
        const std::size_t tab = line.find('\t');
        if ((tab == std::string_view::npos) != (i == 4)) {
            return std::nullopt; // exactly five fields
        }
        fields[i] = line.substr(0, tab);
        line = i == 4 ? std::string_view() : line.substr(tab + 1);
    }
    const auto time = number(fields[0], 0, 4e11), cpu = number(fields[1], 0, 100), memory = number(fields[2], 0, 100), disk = number(fields[3], 0, 1e15);
    if (!time || !cpu || !memory || !disk || fields[4].size() > 400) {
        return std::nullopt;
    }
    Minute m;
    m.time = static_cast<std::int64_t>(*time);
    m.cpu = static_cast<float>(*cpu);
    m.memory = static_cast<float>(*memory);
    m.disk = *disk;
    m.top = to_wide(fields[4]);
    return m;
}

} // namespace

std::vector<Row> user_rows(std::span<const Proc> procs, std::wstring_view system_word, wchar_t point) {
    struct Group {
        std::wstring name;
        float cpu = 0;
        std::uint64_t memory = 0;
        double disk = 0;
        std::vector<std::uint32_t> pids;
    };
    std::map<std::wstring, Group> groups; // by lowered account: Windows does not tell cases apart
    for (const Proc& p : procs) {
        const std::wstring_view user = p.user.empty() ? system_word : std::wstring_view(p.user);
        Group& g = groups[lower(user)];
        if (g.pids.empty()) {
            g.name = user;
        }
        g.cpu += p.cpu;
        g.memory += p.memory;
        g.disk += p.disk;
        g.pids.push_back(p.pid);
    }
    std::vector<Row> rows;
    rows.reserve(groups.size());
    for (auto& [key, g] : groups) {
        Row r;
        r.key = L"user:" + key;
        const float cpu = std::min(g.cpu, 100.0F);
        r.cells = {g.name, std::to_wstring(g.pids.size()), format_cpu(cpu, point), format_memory(g.memory, point), format_rate(g.disk, point)};
        r.sort = {kNoNumber, static_cast<double>(g.pids.size()), cpu, static_cast<double>(g.memory), g.disk};
        r.pids = std::move(g.pids);
        rows.push_back(std::move(r));
    }
    return rows;
}

std::vector<Row> user_process_rows(std::span<const Proc> procs, std::wstring_view user_key, std::wstring_view system_word, wchar_t point) {
    std::vector<Row> rows;
    for (const Proc& p : procs) {
        const std::wstring_view user = p.user.empty() ? system_word : std::wstring_view(p.user);
        if (L"user:" + lower(user) != user_key) {
            continue;
        }
        Row r;
        r.key = L"userproc:" + std::to_wstring(p.pid);
        const float cpu = std::min(p.cpu, 100.0F);
        r.cells = {L"        " + (p.description.empty() ? std::wstring(without_exe(p.name)) : p.description), std::wstring(), format_cpu(cpu, point), format_memory(p.memory, point),
            format_rate(p.disk, point)};
        r.sort = {kNoNumber, 1.0, cpu, static_cast<double>(p.memory), p.disk};
        r.pids = {p.pid};
        r.icon = p.path;
        rows.push_back(std::move(r));
    }
    return rows;
}

bool is_user_process(const Row& row) noexcept {
    return row.key.starts_with(L"userproc:");
}

void open_rows(std::vector<Row>& rows, std::span<const std::wstring> open, const std::function<std::vector<Row>(const Row&)>& under) {
    if (open.empty()) {
        return;
    }
    std::vector<Row> out;
    out.reserve(rows.size());
    for (Row& row : rows) {
        const bool is_open = std::find(open.begin(), open.end(), row.key) != open.end();
        out.push_back(std::move(row));
        if (is_open) {
            std::vector<Row> children = under(out.back());
            out.insert(out.end(), std::make_move_iterator(children.begin()), std::make_move_iterator(children.end()));
        }
    }
    rows = std::move(out);
}

std::optional<Minute> MinuteMeter::add(float cpu, float memory, std::span<const Proc> procs, std::int64_t now) {
    cpu_ += std::isfinite(cpu) ? std::clamp(cpu, 0.0F, 100.0F) : 0.0F;
    memory_ += std::isfinite(memory) ? std::clamp(memory, 0.0F, 100.0F) : 0.0F;
    for (const Proc& p : procs) {
        if (std::isfinite(p.disk) && p.disk > 0) {
            disk_ += p.disk;
        }
        if (p.cpu > 0 && p.pid != 0) {
            by_name_[p.description.empty() ? std::wstring(without_exe(p.name)) : p.description] += p.cpu;
        }
    }
    if (++seconds_ < 60) {
        return std::nullopt;
    }
    Minute m;
    m.time = now;
    m.cpu = static_cast<float>(cpu_ / seconds_);
    m.memory = static_cast<float>(memory_ / seconds_);
    m.disk = disk_ / seconds_;
    double most = 0;
    for (const auto& [name, used] : by_name_) {
        if (used > most || (used == most && name < m.top)) { // a tie goes to the name, so the answer is steady
            most = used;
            m.top = name;
        }
    }
    *this = MinuteMeter();
    return m;
}

std::string log_line(const Minute& minute) {
    std::wstring top = minute.top.substr(0, 100);
    for (wchar_t& c : top) {
        if (c < L' ' || c == 0x7F) {
            c = L' '; // a tab or a line end in a name would break the line
        }
    }
    return std::to_string(std::max<std::int64_t>(minute.time, 0)) + '\t' + fixed(std::clamp(minute.cpu, 0.0F, 100.0F)) + '\t' + fixed(std::clamp(minute.memory, 0.0F, 100.0F)) +
           '\t' + fixed(std::isfinite(minute.disk) ? std::clamp(minute.disk, 0.0, 1e15) : 0.0) + '\t' + to_utf8(top) + '\n';
}

std::string write_log(std::span<const Minute> minutes) {
    std::string out(kLogHeader);
    for (const Minute& m : minutes) {
        out += log_line(m);
    }
    return out;
}

std::optional<std::vector<Minute>> read_log(std::string_view bytes, std::size_t limit) {
    std::vector<Minute> out;
    if (bytes.empty()) {
        return out;
    }
    if (!bytes.starts_with(kLogHeader)) {
        return std::nullopt;
    }
    bytes.remove_prefix(kLogHeader.size());
    while (!bytes.empty()) {
        const std::size_t end = bytes.find('\n');
        if (end == std::string_view::npos) {
            break; // a line cut off while it was written
        }
        if (auto minute = parse_line(bytes.substr(0, end))) {
            out.push_back(std::move(*minute));
        }
        bytes.remove_prefix(end + 1);
    }
    if (out.size() > limit) {
        out.erase(out.begin(), out.end() - static_cast<std::ptrdiff_t>(limit));
    }
    return out;
}

std::vector<Row> history_rows(std::span<const Minute> minutes, const std::function<std::wstring(std::int64_t)>& time_text, wchar_t point) {
    std::vector<Row> rows;
    rows.reserve(minutes.size());
    for (std::size_t i = minutes.size(); i-- > 0;) {
        const Minute& m = minutes[i];
        Row r;
        r.key = std::to_wstring(m.time) + L"#" + std::to_wstring(i);
        r.cells = {time_text(m.time), format_cpu(m.cpu, point), format_cpu(m.memory, point), format_rate(m.disk, point), m.top};
        r.sort = {static_cast<double>(m.time), m.cpu, m.memory, m.disk, kNoNumber};
        r.alias = lower(m.top); // the search looks at the first cell and the alias: the time and the program
        rows.push_back(std::move(r));
    }
    return rows;
}

} // namespace wincpp::taskmgr
