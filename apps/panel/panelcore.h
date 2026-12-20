// The quick panel's logic that asks Windows nothing: the month as a grid of days, stepping from month to month,
// where a slider stands, how many bars a Wi-Fi signal has, and which calendar events fall on a day.
#pragma once
#include <array>
#include <compare>
#include <span>
#include <string>
#include <vector>

namespace wincpp::panel {

struct Month {
    int year = 1970, month = 1; // 1..12
    bool operator==(const Month&) const = default;
};
/// `by` months later (earlier when negative), through the years.
Month step(Month from, int by) noexcept;
/// 28 to 31; 0 for a month that is none.
int days_in(Month month) noexcept;
/// The day of the week of a date of the Gregorian calendar: 0 Monday .. 6 Sunday.
int weekday_of(int year, int month, int day) noexcept;

/// A month as the calendar shows it: six weeks of seven cells, 0 where the cell belongs to another month.
struct Grid {
    std::array<int, 42> days{};
    int weeks = 0; // the rows that hold a day of the month
};
/// `first_weekday`: the day the weeks begin with where the user lives, 0 Monday .. 6 Sunday.
Grid month_grid(Month month, int first_weekday) noexcept;

struct Date {
    int year = 1970, month = 1, day = 1;
    auto operator<=>(const Date&) const = default;
};
/// `by` days later (earlier when negative), through the months and years.
Date add_days(Date from, int by) noexcept;

/// An entry of the user's calendar, in the time of the place the user is in.
struct Event {
    Date day;             // where it begins
    int start_minute = 0; // of that day, 0..1439
    long long minutes = 0; // how long it lasts
    bool all_day = false;
    std::wstring subject, place;
    bool operator==(const Event&) const = default;
};
/// The last day an event touches. One that ends at midnight does not touch the day that begins there.
Date last_day(const Event& event) noexcept;
/// The events of one day in the order they are listed: those of the whole day first, then by their beginning (an
/// event that began on an earlier day counts from midnight), then by name.
std::vector<Event> events_on(std::span<const Event> events, Date day);
/// For each cell of a month's grid: whether an event touches its day.
std::array<bool, 42> event_marks(std::span<const Event> events, Month month, const Grid& grid);

/// Where the pointer at `x` puts a slider whose track goes from `left` to `right`: 0..100.
int slider_percent(int x, int left, int right) noexcept;
/// 0 (hardly there) to 3 (full) for a signal quality of 0..100.
int signal_bars(unsigned quality) noexcept;

} // namespace wincpp::panel
