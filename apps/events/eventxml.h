// The parts of the event viewer that need no event log: reading fields out of an event's XML, the level filters,
// and the text search.
#pragma once
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace wincpp::events {

/// The first `<tag ...>` element of the XML: its attribute `attr`, or its text when no attribute is asked for.
/// The value is returned as it stands in the XML (entities are not decoded).
std::optional<std::wstring_view> field(std::wstring_view xml, std::wstring_view tag, std::optional<std::wstring_view> attr = std::nullopt);

struct Utc {
    unsigned short year, month, day, hour, minute, second;
    bool operator==(const Utc&) const = default;
};
/// "2026-12-14T10:11:12.5Z" -> its six numbers. Nothing when a part is missing or out of range.
std::optional<Utc> parse_time(std::wstring_view s);

enum class Level { critical, error, warning, information, verbose };
/// The level of an event from the text of its <Level> element; 0, 4 and anything unknown is information.
Level level_of(std::wstring_view number) noexcept;

/// The event log queries of the level box, in the order of the box: all, critical and errors, warnings,
/// information, verbose.
inline constexpr std::array<std::wstring_view, 5> kLevelQueries = {
    L"*", L"*[System[(Level=1 or Level=2)]]", L"*[System[(Level=3)]]", L"*[System[(Level=4 or Level=0)]]", L"*[System[(Level=5)]]"};

std::wstring lower(std::wstring_view s);
/// True when the event's (lowered) XML contains the lowered needle; an empty needle matches everything.
bool matches(std::wstring_view lowered_xml, std::wstring_view lowered_needle) noexcept;

} // namespace wincpp::events
