#include "setdisplay.h"

#include <algorithm>
#include <cwchar>

namespace wincpp::settings {

std::vector<std::pair<std::uint32_t, std::uint32_t>> resolutions(std::span<const Mode> modes) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    for (const Mode& m : modes) {
        out.emplace_back(m.width, m.height);
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        const std::uint64_t area_a = std::uint64_t{a.first} * a.second, area_b = std::uint64_t{b.first} * b.second;
        return area_a != area_b ? area_a > area_b : a.first > b.first;
    });
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<std::uint32_t> rates_at(std::span<const Mode> modes, std::uint32_t width, std::uint32_t height) {
    std::vector<std::uint32_t> out;
    for (const Mode& m : modes) {
        if (m.width == width && m.height == height) {
            out.push_back(m.hz);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

Mode with_resolution(std::span<const Mode> modes, Mode current, std::uint32_t width, std::uint32_t height) {
    const std::vector<std::uint32_t> rates = rates_at(modes, width, height);
    const bool has = std::find(rates.begin(), rates.end(), current.hz) != rates.end();
    return {width, height, has || rates.empty() ? current.hz : rates.back()};
}

Mode turned(Mode mode, unsigned from, unsigned to) noexcept {
    if (((from ^ to) & 1U) != 0) {
        std::swap(mode.width, mode.height);
    }
    return mode;
}

std::optional<std::uint32_t> scale_percent(int lowest, int step) noexcept {
    const long long index = static_cast<long long>(step) - lowest;
    return index >= 0 && index < static_cast<long long>(std::size(kScales)) ? std::optional<std::uint32_t>(kScales[index]) : std::nullopt;
}

std::optional<bool> hdr_state(std::uint32_t bits) noexcept {
    // bit 0 supported, bit 1 enabled, bit 3 forced off
    return (bits & 1U) != 0 && (bits & 8U) == 0 ? std::optional<bool>((bits & 2U) != 0) : std::nullopt;
}

bool link_local(const Ipv4& ip) noexcept {
    return ip.address[0] == 169 && ip.address[1] == 254;
}

NetStatus status(const Adapter& adapter) noexcept {
    if (!adapter.up) {
        return NetStatus::not_connected;
    }
    if (adapter.internet == true) {
        return NetStatus::internet;
    }
    if (!adapter.ipv4.empty() && link_local(adapter.ipv4.front()) && adapter.ipv6.empty()) {
        return NetStatus::no_address;
    }
    return adapter.internet == false ? NetStatus::no_internet : NetStatus::connected;
}

std::wstring ipv4_text(const Ipv4& ip) {
    wchar_t text[32] = {};
    swprintf_s(text, L"%u.%u.%u.%u/%u", ip.address[0], ip.address[1], ip.address[2], ip.address[3], ip.prefix);
    return text;
}

std::wstring mac_text(std::span<const std::uint8_t> bytes) {
    std::wstring out;
    for (std::size_t i = 0; i < std::min<std::size_t>(bytes.size(), 8); ++i) {
        wchar_t part[8] = {};
        swprintf_s(part, i == 0 ? L"%02X" : L":%02X", bytes[i]);
        out += part;
    }
    return out;
}

std::optional<std::pair<std::wstring, bool>> link_speed(std::uint64_t bits_per_second, wchar_t point) {
    const std::uint64_t mega = bits_per_second / 1'000'000;
    if (mega == 0) {
        return std::nullopt;
    }
    if (mega < 1000) {
        return std::pair{std::to_wstring(mega), false};
    }
    std::wstring text = std::to_wstring(mega / 1000);
    if (const std::uint64_t tenth = mega % 1000 / 100; tenth != 0) {
        text += point;
        text += std::to_wstring(tenth);
    }
    return std::pair{text, true};
}

std::wstring joined(std::span<const std::wstring> values) {
    std::wstring out;
    for (const std::wstring& value : values) {
        out += (out.empty() ? L"" : L", ") + value;
    }
    return out.empty() ? L"\x2014" : out;
}

} // namespace wincpp::settings
