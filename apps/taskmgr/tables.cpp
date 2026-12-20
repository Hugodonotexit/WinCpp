#include "tables.h"

#include <limits>

namespace wincpp::taskmgr {

namespace {
constexpr double kNoNumber = std::numeric_limits<double>::quiet_NaN();
}

bool needs_admin(Source source) noexcept {
    return source == Source::run_machine || source == Source::run_machine_32 || source == Source::folder_machine;
}

std::wstring_view approved_key(Source source) noexcept {
    switch (source) {
    case Source::run_machine_32: return L"Run32";
    case Source::folder_user:
    case Source::folder_machine: return L"StartupFolder";
    default: return L"Run";
    }
}

bool approval_enabled(std::optional<std::uint8_t> first_byte) noexcept {
    return !first_byte || (*first_byte & 1) == 0;
}

std::array<std::uint8_t, 12> approval_value(bool enabled, std::uint64_t filetime) noexcept {
    std::array<std::uint8_t, 12> value{};
    value[0] = enabled ? 2 : 3;
    if (!enabled) {
        for (std::size_t i = 0; i < 8; ++i) {
            value[4 + i] = static_cast<std::uint8_t>(filetime >> (8 * i));
        }
    }
    return value;
}

std::vector<Row> service_rows(std::span<const Service> services, const Words& words) {
    std::vector<Row> rows;
    rows.reserve(services.size());
    for (const Service& s : services) {
        Row r;
        r.key = s.name;
        r.cells = {s.name, s.pid == 0 ? std::wstring() : std::to_wstring(s.pid), s.display, s.running ? words.running : words.stopped};
        r.sort = {kNoNumber, static_cast<double>(s.pid), kNoNumber, kNoNumber};
        if (s.pid != 0) {
            r.pids = {s.pid};
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

std::wstring startup_key(const StartupItem& item) {
    return std::to_wstring(static_cast<int>(item.source)) + L"|" + item.name;
}

std::vector<Row> startup_rows(std::span<const StartupItem> items, const Words& words) {
    std::vector<Row> rows;
    rows.reserve(items.size());
    for (const StartupItem& item : items) {
        const auto source = static_cast<std::size_t>(item.source);
        Row r;
        r.key = startup_key(item);
        r.cells = {item.name, item.enabled ? words.enabled : words.disabled, item.command, source < words.sources.size() ? words.sources[source] : std::wstring()};
        r.sort = {kNoNumber, kNoNumber, kNoNumber, kNoNumber};
        rows.push_back(std::move(r));
    }
    return rows;
}

} // namespace wincpp::taskmgr
