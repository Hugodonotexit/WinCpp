#include "perf.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <map>
#include <unordered_map>

namespace wincpp::taskmgr {

namespace {

std::wstring lower_ascii(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t& c : out) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return out;
}

/// `value` with `digits` after the separator.
std::wstring fixed(double value, int digits, wchar_t point) {
    wchar_t text[48] = {};
    swprintf_s(text, L"%.*f", digits, value);
    std::wstring out = text;
    std::replace(out.begin(), out.end(), L'.', point);
    return out;
}

} // namespace

void History::push(float value) noexcept {
    ring_[next_] = value;
    next_ = (next_ + 1) % kHistory;
    count_ = std::min(count_ + 1, kHistory);
}

std::vector<float> History::values() const {
    std::vector<float> out;
    out.reserve(count_);
    const std::size_t first = (next_ + kHistory - count_) % kHistory;
    for (std::size_t i = 0; i < count_; ++i) {
        out.push_back(ring_[(first + i) % kHistory]);
    }
    return out;
}

float History::last() const noexcept {
    return count_ == 0 ? 0.0F : ring_[(next_ + kHistory - 1) % kHistory];
}

float History::max() const noexcept {
    float top = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        top = std::max(top, ring_[(next_ + kHistory - 1 - i) % kHistory]);
    }
    return top;
}

std::optional<DiskName> parse_disk(std::wstring_view instance) {
    const std::size_t space = instance.find(L' ');
    const std::wstring_view digits = instance.substr(0, space);
    if (digits.empty() || digits.size() > 6) {
        return std::nullopt;
    }
    unsigned number = 0;
    for (const wchar_t c : digits) {
        if (c < L'0' || c > L'9') {
            return std::nullopt;
        }
        number = number * 10 + static_cast<unsigned>(c - L'0');
    }
    return DiskName{number, space == std::wstring_view::npos ? std::wstring() : std::wstring(instance.substr(space + 1))};
}

std::wstring_view engine_type(std::wstring_view instance) noexcept {
    constexpr std::wstring_view kMark = L"engtype_";
    const std::size_t at = instance.rfind(kMark);
    return at == std::wstring_view::npos ? std::wstring_view() : instance.substr(at + kMark.size());
}

std::optional<std::uint64_t> card_of(std::wstring_view instance) noexcept {
    constexpr std::wstring_view kMark = L"luid_0x", kNext = L"_0x";
    std::size_t at = instance.find(kMark);
    if (at == std::wstring_view::npos) {
        return std::nullopt;
    }
    at += kMark.size();
    const auto hex = [&](std::uint32_t& out) {
        std::size_t digits = 0;
        for (out = 0; at < instance.size() && digits < 8; ++at, ++digits) {
            const wchar_t c = instance[at];
            const int value = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : c >= L'A' && c <= L'F' ? c - L'A' + 10 : -1;
            if (value < 0) {
                break;
            }
            out = out * 16 + static_cast<std::uint32_t>(value);
        }
        return digits != 0;
    };
    std::uint32_t high = 0, low = 0;
    if (!hex(high) || instance.substr(at, kNext.size()) != kNext) {
        return std::nullopt;
    }
    at += kNext.size();
    if (!hex(low)) {
        return std::nullopt;
    }
    return (static_cast<std::uint64_t>(high) << 32) | low;
}

float gpu_load(std::span<const std::pair<std::wstring, double>> engines) {
    std::unordered_map<std::wstring_view, double> by_type;
    for (const auto& [name, value] : engines) {
        if (std::isfinite(value) && value > 0) {
            by_type[engine_type(name)] += value;
        }
    }
    double top = 0;
    for (const auto& [type, value] : by_type) {
        top = std::max(top, value);
    }
    return static_cast<float>(std::min(top, 100.0));
}

std::unordered_map<std::uint32_t, float> gpu_by_process(std::span<const std::pair<std::wstring, double>> engines) {
    std::map<std::pair<std::uint32_t, std::wstring_view>, double> by_type;
    for (const auto& [name, value] : engines) {
        constexpr std::wstring_view kMark = L"pid_";
        if (!std::isfinite(value) || value <= 0 || !std::wstring_view(name).starts_with(kMark)) {
            continue;
        }
        std::uint32_t pid = 0;
        std::size_t digits = 0;
        for (std::size_t i = kMark.size(); i < name.size() && name[i] >= L'0' && name[i] <= L'9' && digits < 10; ++i, ++digits) {
            pid = pid * 10 + static_cast<std::uint32_t>(name[i] - L'0');
        }
        if (digits == 0 || digits > 9) {
            continue;
        }
        by_type[{pid, engine_type(name)}] += value;
    }
    std::unordered_map<std::uint32_t, float> out;
    for (const auto& [key, value] : by_type) {
        float& top = out[key.first];
        top = std::max(top, static_cast<float>(std::min(value, 100.0)));
    }
    return out;
}

bool is_virtual_adapter(std::wstring_view name) {
    const std::wstring low = lower_ascii(name);
    for (const std::wstring_view word : {L"loopback", L"isatap", L"teredo", L"pseudo", L"6to4"}) {
        if (low.find(word) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

double graph_top(double peak, double least) noexcept {
    if (!std::isfinite(peak) || peak <= least) {
        return least;
    }
    double step = 1;
    while (step * 10 < peak) {
        step *= 10;
    }
    for (const double factor : {1.0, 2.0, 5.0, 10.0}) {
        if (step * factor >= peak) {
            return step * factor;
        }
    }
    return step * 10;
}

std::vector<Point> graph_points(std::span<const float> values, int width, int height, double top) {
    std::vector<Point> out;
    if (values.size() < 2 || width <= 0 || height <= 0 || !(top > 0)) {
        return out;
    }
    if (values.size() > kHistory) {
        values = values.last(kHistory);
    }
    out.reserve(values.size());
    const double step = static_cast<double>(width) / static_cast<double>(kHistory - 1);
    for (std::size_t i = 0; i < values.size(); ++i) {
        const double age = static_cast<double>(values.size() - 1 - i); // seconds back from the right edge
        const double value = std::isfinite(values[i]) ? std::clamp(static_cast<double>(values[i]), 0.0, top) : 0.0;
        out.push_back({static_cast<int>(std::lround(width - age * step)), static_cast<int>(std::lround((height - 1) * (1.0 - value / top)))});
    }
    return out;
}

std::wstring format_uptime(std::uint64_t seconds) {
    wchar_t text[64] = {};
    const std::uint64_t days = seconds / 86400, hours = seconds / 3600 % 24, minutes = seconds / 60 % 60;
    if (days > 0) {
        swprintf_s(text, L"%llu:%02llu:%02llu:%02llu", days, hours, minutes, seconds % 60);
    } else {
        swprintf_s(text, L"%llu:%02llu:%02llu", hours, minutes, seconds % 60);
    }
    return text;
}

std::wstring format_link(double bits_per_second, wchar_t point) {
    if (!std::isfinite(bits_per_second) || bits_per_second <= 0) {
        return L"";
    }
    const bool giga = bits_per_second >= 1e9;
    const double value = bits_per_second / (giga ? 1e9 : 1e6);
    const bool whole = std::abs(value - std::round(value)) < 0.05;
    return fixed(value, whole ? 0 : 1, point) + (giga ? L" Gbit/s" : L" Mbit/s");
}

std::wstring format_ghz(double mhz, wchar_t point) {
    return std::isfinite(mhz) && mhz > 0 ? fixed(mhz / 1000.0, 2, point) + L" GHz" : std::wstring();
}

std::wstring format_ms(double milliseconds, wchar_t point) {
    return fixed(std::isfinite(milliseconds) && milliseconds > 0 ? milliseconds : 0.0, 1, point) + L" ms";
}

std::wstring format_gb(std::uint64_t bytes, wchar_t point) {
    constexpr double kGb = 1024.0 * 1024.0 * 1024.0;
    const auto value = static_cast<double>(bytes);
    return value >= kGb ? fixed(value / kGb, 1, point) + L" GB" : fixed(value / (1024.0 * 1024.0), 0, point) + L" MB";
}

std::optional<NetEvent> net_event(unsigned id, std::span<const std::uint8_t> data) noexcept {
    bool received = false;
    switch (id) {
    case 10: case 26: case 42: case 58: break;                  // sent: TCP v4, TCP v6, UDP v4, UDP v6
    case 11: case 27: case 43: case 59: received = true; break; // received
    default: return std::nullopt;
    }
    if (data.size() < 8) {
        return std::nullopt;
    }
    const auto number = [&data](std::size_t at) {
        return static_cast<std::uint32_t>(data[at]) | static_cast<std::uint32_t>(data[at + 1]) << 8 | static_cast<std::uint32_t>(data[at + 2]) << 16 | static_cast<std::uint32_t>(data[at + 3]) << 24;
    };
    return NetEvent{number(0), number(4), received};
}

} // namespace wincpp::taskmgr
