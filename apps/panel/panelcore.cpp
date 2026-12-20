#include "panelcore.h"

#include <algorithm>

namespace wincpp::panel {

Month step(Month from, int by) noexcept {
    const int months = from.year * 12 + (from.month - 1) + by;
    const int year = months >= 0 ? months / 12 : -((-months + 11) / 12);
    return {year, months - year * 12 + 1};
}

int days_in(Month month) noexcept {
    static constexpr std::array<int, 12> kDays = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month.month < 1 || month.month > 12) {
        return 0;
    }
    const bool leap = month.year % 4 == 0 && (month.year % 100 != 0 || month.year % 400 == 0);
    return month.month == 2 && leap ? 29 : kDays[static_cast<std::size_t>(month.month - 1)];
}

int weekday_of(int year, int month, int day) noexcept {
    // Sakamoto's way: a table of the months' offsets, January and February counted to the year before
    static constexpr std::array<int, 12> kOffset = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (month < 1 || month > 12) {
        return 0;
    }
    const int y = month < 3 ? year - 1 : year;
    const int sunday_first = ((y + y / 4 - y / 100 + y / 400 + kOffset[static_cast<std::size_t>(month - 1)] + day) % 7 + 7) % 7; // 0 Sunday
    return (sunday_first + 6) % 7;
}

namespace {

/// Days since 1970-01-01 (Howard Hinnant's days_from_civil).
long long day_number(Date d) noexcept {
    const long long y = d.month <= 2 ? d.year - 1LL : d.year;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long doy = (153LL * (d.month + (d.month > 2 ? -3 : 9)) + 2) / 5 + d.day - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

Date date_of(long long number) noexcept {
    const long long z = number + 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const long long doe = z - era * 146097;
    const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long long mp = (5 * doy + 2) / 153;
    const int month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    return {static_cast<int>(yoe + era * 400 + (month <= 2 ? 1 : 0)), month, static_cast<int>(doy - (153 * mp + 2) / 5 + 1)};
}

} // namespace

Date add_days(Date from, int by) noexcept {
    return date_of(day_number(from) + by);
}

Date last_day(const Event& event) noexcept {
    constexpr long long kDay = 24 * 60;
    const long long length = std::clamp<long long>(event.minutes, 0, 3660LL * kDay); // ten years: a broken entry does not run on for ever
    const long long end = std::clamp(event.start_minute, 0, 1439) + length;        // minutes after the first day's midnight
    const long long days = length > 0 && end % kDay == 0 ? end / kDay - 1 : end / kDay;
    return date_of(day_number(event.day) + days);
}

std::vector<Event> events_on(std::span<const Event> events, Date day) {
    std::vector<Event> out;
    for (const Event& e : events) {
        if (e.day <= day && day <= last_day(e)) {
            out.push_back(e);
        }
    }
    const auto begins = [day](const Event& e) { return e.day < day ? 0 : e.start_minute; };
    std::stable_sort(out.begin(), out.end(), [&begins](const Event& a, const Event& b) {
        if (a.all_day != b.all_day) {
            return a.all_day;
        }
        if (begins(a) != begins(b)) {
            return begins(a) < begins(b);
        }
        return a.subject < b.subject;
    });
    return out;
}

std::array<bool, 42> event_marks(std::span<const Event> events, Month month, const Grid& grid) {
    std::array<bool, 42> out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (grid.days[i] == 0) {
            continue;
        }
        const Date day{month.year, month.month, grid.days[i]};
        out[i] = std::any_of(events.begin(), events.end(), [&day](const Event& e) { return e.day <= day && day <= last_day(e); });
    }
    return out;
}

Grid month_grid(Month month, int first_weekday) noexcept {
    Grid out;
    const int count = days_in(month);
    if (count == 0) {
        return out;
    }
    const int lead = ((weekday_of(month.year, month.month, 1) - first_weekday) % 7 + 7) % 7; // empty cells before the 1st
    for (int day = 1; day <= count; ++day) {
        out.days[static_cast<std::size_t>(lead + day - 1)] = day;
    }
    out.weeks = (lead + count + 6) / 7;
    return out;
}

int slider_percent(int x, int left, int right) noexcept {
    if (right <= left) {
        return 0;
    }
    const long long along = static_cast<long long>(std::clamp(x, left, right) - left) * 100;
    return static_cast<int>((along + (right - left) / 2) / (right - left));
}

int signal_bars(unsigned quality) noexcept {
    return quality >= 75 ? 3 : quality >= 50 ? 2 : quality >= 25 ? 1 : 0;
}

} // namespace wincpp::panel
