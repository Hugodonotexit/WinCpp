#include "setmodel.h"

#include <algorithm>
#include <cwchar>
#include <iterator>
#include <utility>

namespace wincpp::settings {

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

constexpr int kGap = 4; // between two rows

} // namespace

Page page_for(std::wstring_view argument) {
    std::wstring a = lower_ascii(argument);
    while (!a.empty() && (a.front() == L' ' || a.front() == L'"' || a.front() == L'-' || a.front() == L'/')) {
        a.erase(a.begin());
    }
    while (!a.empty() && (a.back() == L' ' || a.back() == L'"')) {
        a.pop_back();
    }
    constexpr std::wstring_view kScheme = L"ms-settings:";
    if (a.starts_with(kScheme)) {
        a.erase(0, kScheme.size());
    }
    // the start of the name decides: Windows has dozens of addresses per area ("personalization-colors", "appsfeatures-app")
    static constexpr std::pair<std::wstring_view, Page> kNames[] = {{L"display", Page::display}, {L"screenrotation", Page::display}, {L"bluetooth", Page::bluetooth}, {L"connecteddevices", Page::bluetooth}, {L"network-airplanemode", Page::bluetooth}, {L"network-wifi", Page::wifi}, {L"wifi", Page::wifi}, {L"wi-fi", Page::wifi}, {L"network", Page::network}, {L"sound", Page::sound}, {L"apps-volume", Page::sound}, {L"audio", Page::sound},
        {L"power", Page::power}, {L"battery", Page::power}, {L"storage", Page::power}, {L"disksandvolumes", Page::power}, {L"personalization", Page::personalization}, {L"colors", Page::personalization},
        {L"themes", Page::personalization}, {L"look", Page::personalization}, {L"appsfeatures", Page::apps}, {L"apps", Page::apps}, {L"optionalfeatures", Page::apps},
        {L"about", Page::about}, {L"system", Page::about}};
    for (const auto& [name, page] : kNames) {
        if (a.starts_with(name)) {
            return page;
        }
    }
    return Page::personalization;
}

float slider_level(int x, int left, int right) noexcept {
    if (right <= left) {
        return 0;
    }
    return std::clamp(static_cast<float>(x - left) / static_cast<float>(right - left), 0.0F, 1.0F);
}

BatteryInfo battery_info(unsigned ac_line, unsigned flag, unsigned percent) noexcept {
    if ((flag & 128U) != 0 || flag == 255 || percent > 100) { // "no system battery", "unknown"
        return {};
    }
    return {ac_line == 1 ? Battery::plugged_in : Battery::on_battery, static_cast<int>(percent)};
}

std::optional<std::size_t> timeout_index(std::uint32_t seconds) noexcept {
    for (std::size_t i = 0; i < std::size(kTimeouts); ++i) {
        if (kTimeouts[i] == seconds) {
            return i;
        }
    }
    return std::nullopt;
}

Duration duration_of(std::uint32_t seconds) noexcept {
    if (seconds == 0) {
        return {};
    }
    return seconds >= 3600 ? Duration{seconds / 3600, true} : Duration{std::max<std::uint32_t>(seconds / 60, 1), false};
}

std::wstring format_size(std::uint64_t bytes, wchar_t point) {
    constexpr double kGb = 1024.0 * 1024.0 * 1024.0;
    const auto value = static_cast<double>(bytes);
    wchar_t text[48] = {};
    if (value >= 1024.0 * kGb) {
        swprintf_s(text, L"%.2f TB", value / (1024.0 * kGb));
    } else if (value >= kGb) {
        swprintf_s(text, L"%.1f GB", value / kGb);
    } else {
        swprintf_s(text, L"%.0f MB", value / (1024.0 * 1024.0));
    }
    std::wstring out = text;
    std::replace(out.begin(), out.end(), L'.', point);
    return out;
}

bool temp_file_is_old(std::uint64_t written, std::uint64_t now) noexcept {
    constexpr std::uint64_t kDay = 24ULL * 3600 * 10'000'000;
    return written < now && now - written > kDay; // a time in the future is a wrong clock, not an old file
}

bool toggle_on(std::optional<std::uint32_t> stored, std::uint32_t on_when, std::uint32_t fallback) noexcept {
    return stored.value_or(fallback) == on_when;
}

std::uint32_t toggle_value(bool on, std::uint32_t on_when) noexcept {
    return on ? on_when : (on_when == 0 ? 1U : 0U);
}

int row_height(RowKind kind) noexcept {
    return kind == RowKind::header ? 40 : 48;
}

int content_height(std::span<const Row> rows) noexcept {
    int height = 0;
    for (const Row& row : rows) {
        height += row_height(row.kind) + kGap;
    }
    return height;
}

int clamp_scroll(int scroll, int content, int view) noexcept {
    return std::clamp(scroll, 0, std::max(content - view, 0));
}

int row_top(std::span<const Row> rows, std::size_t index) noexcept {
    int top = 0;
    for (std::size_t i = 0; i < index && i < rows.size(); ++i) {
        top += row_height(rows[i].kind) + kGap;
    }
    return top;
}

std::optional<std::size_t> row_at(std::span<const Row> rows, int y) noexcept {
    int top = 0;
    for (std::size_t i = 0; i < rows.size() && y >= top; ++i) {
        const int height = row_height(rows[i].kind);
        if (y < top + height) {
            return i;
        }
        top += height + kGap;
    }
    return std::nullopt;
}

std::optional<std::size_t> next_clickable(std::span<const Row> rows, std::optional<std::size_t> from, int direction) noexcept {
    const auto count = static_cast<std::ptrdiff_t>(rows.size());
    std::ptrdiff_t i = from ? static_cast<std::ptrdiff_t>(*from) + (direction >= 0 ? 1 : -1) : (direction >= 0 ? 0 : count - 1);
    for (; i >= 0 && i < count; i += direction >= 0 ? 1 : -1) {
        if (clickable(rows[static_cast<std::size_t>(i)])) {
            return static_cast<std::size_t>(i);
        }
    }
    return from;
}

} // namespace wincpp::settings
