#include <catch2/catch_test_macros.hpp>

#include "panelcore.h"

using namespace wincpp::panel;

TEST_CASE("days are counted through months, years and leap days", "[panel]") {
    CHECK(add_days({2026, 12, 31}, 1) == Date{2027, 1, 1});
    CHECK(add_days({2027, 1, 1}, -1) == Date{2026, 12, 31});
    CHECK(add_days({2028, 2, 28}, 1) == Date{2028, 2, 29});
    CHECK(add_days({2027, 2, 28}, 1) == Date{2027, 3, 1});
    CHECK(add_days({2026, 12, 21}, 0) == Date{2026, 12, 21});
    CHECK(add_days({2026, 1, 1}, 365) == Date{2027, 1, 1});
    CHECK(add_days({1970, 1, 1}, -1) == Date{1969, 12, 31});
}

TEST_CASE("an event lies on every day it touches, and not on the day it ends at midnight", "[panel]") {
    const Event lunch{{2026, 12, 21}, 12 * 60, 60, false, L"Lunch", L""};
    const Event night{{2026, 12, 21}, 23 * 60, 120, false, L"Night", L""};        // until 01:00
    const Event evening{{2026, 12, 21}, 22 * 60, 120, false, L"Evening", L""};    // until midnight exactly
    const Event holiday{{2026, 12, 24}, 0, 3 * 24 * 60, true, L"Holiday", L""};   // three whole days
    const Event moment{{2026, 12, 21}, 0, 0, false, L"Moment", L""};
    CHECK(last_day(lunch) == Date{2026, 12, 21});
    CHECK(last_day(night) == Date{2026, 12, 22});
    CHECK(last_day(evening) == Date{2026, 12, 21});
    CHECK(last_day(holiday) == Date{2026, 12, 26});
    CHECK(last_day(moment) == Date{2026, 12, 21});
    Event broken = lunch;
    broken.minutes = -5;
    CHECK(last_day(broken) == Date{2026, 12, 21});
    broken.minutes = 1LL << 60;
    CHECK(last_day(broken).year < 2040);
    const Event year_end{{2026, 12, 31}, 23 * 60, 180, false, L"Party", L""};
    CHECK(last_day(year_end) == Date{2027, 1, 1});
}

TEST_CASE("a day's events: whole days first, then by the hour", "[panel]") {
    const std::vector<Event> all = {
        {{2026, 12, 21}, 15 * 60, 30, false, L"Call", L""},
        {{2026, 12, 21}, 9 * 60, 60, false, L"Standup", L"Room 2"},
        {{2026, 12, 20}, 0, 2 * 24 * 60, true, L"Trip", L""},
        {{2026, 12, 20}, 22 * 60, 4 * 60, false, L"Night shift", L""}, // runs into the 21st: counts from midnight there
        {{2026, 12, 21}, 9 * 60, 15, false, L"Coffee", L""},
        {{2026, 12, 22}, 9 * 60, 15, false, L"Tomorrow", L""},
    };
    const std::vector<Event> day = events_on(all, {2026, 12, 21});
    REQUIRE(day.size() == 5);
    CHECK(day[0].subject == L"Trip");
    CHECK(day[1].subject == L"Night shift");
    CHECK(day[2].subject == L"Coffee");
    CHECK(day[3].subject == L"Standup");
    CHECK(day[4].subject == L"Call");
    CHECK(events_on(all, {2026, 12, 23}).empty());
    CHECK(events_on({}, {2026, 12, 21}).empty());

    const Grid grid = month_grid({2026, 12}, 0); // December 2026 begins on a Tuesday
    const std::array<bool, 42> marks = event_marks(all, {2026, 12}, grid);
    int marked = 0;
    for (std::size_t i = 0; i < marks.size(); ++i) {
        if (marks[i]) {
            ++marked;
            CHECK((grid.days[i] >= 20 && grid.days[i] <= 22));
        }
    }
    CHECK(marked == 3);
    // an event of the month before that runs into this one marks its first days
    const std::vector<Event> over = {{{2026, 11, 29}, 0, 4 * 24 * 60, true, L"Fair", L""}};
    const std::array<bool, 42> december = event_marks(over, {2026, 12}, grid);
    CHECK(december[1]);  // the 1st, a Tuesday
    CHECK(december[2]);  // the 2nd
    CHECK(!december[3]); // the 3rd
    CHECK(!december[0]); // no day in that cell
}

TEST_CASE("months step through the years", "[panel]") {
    CHECK(step({2026, 12}, 1) == Month{2027, 1});
    CHECK(step({2026, 1}, -1) == Month{2025, 12});
    CHECK(step({2026, 6}, 0) == Month{2026, 6});
    CHECK(step({2026, 6}, 30) == Month{2028, 12});
    CHECK(step({2026, 6}, -18) == Month{2024, 12});
}

TEST_CASE("a month has the days of the Gregorian calendar", "[panel]") {
    CHECK(days_in({2026, 1}) == 31);
    CHECK(days_in({2026, 2}) == 28);
    CHECK(days_in({2024, 2}) == 29);
    CHECK(days_in({2000, 2}) == 29); // divisible by 400
    CHECK(days_in({1900, 2}) == 28); // by 100 only
    CHECK(days_in({2026, 4}) == 30);
    CHECK(days_in({2026, 13}) == 0);
    CHECK(days_in({2026, 0}) == 0);
}

TEST_CASE("a date's day of the week", "[panel]") {
    CHECK(weekday_of(2026, 12, 21) == 0); // a Monday
    CHECK(weekday_of(2026, 12, 20) == 6); // the Sunday before
    CHECK(weekday_of(2024, 2, 29) == 3);  // a Thursday
    CHECK(weekday_of(2000, 1, 1) == 5);   // a Saturday
    CHECK(weekday_of(1970, 1, 1) == 3);
}

TEST_CASE("a month is laid into weeks that begin where the user's weeks begin", "[panel]") {
    // December 2026 begins on a Tuesday
    const Grid monday = month_grid({2026, 12}, 0);
    CHECK(monday.days[0] == 0);
    CHECK(monday.days[1] == 1);
    CHECK(monday.days[31] == 31);
    CHECK(monday.days[32] == 0);
    CHECK(monday.weeks == 5);
    const Grid sunday = month_grid({2026, 12}, 6);
    CHECK(sunday.days[1] == 0);
    CHECK(sunday.days[2] == 1);
    CHECK(sunday.weeks == 5);
    // February 2026 begins on a Sunday: with weeks from Monday it needs five rows, from Sunday four
    CHECK(month_grid({2026, 2}, 0).weeks == 5);
    CHECK(month_grid({2026, 2}, 0).days[6] == 1);
    CHECK(month_grid({2026, 2}, 6).weeks == 4);
    CHECK(month_grid({2026, 2}, 6).days[0] == 1);
    // a month of 31 days that begins on the week's last day fills six rows
    CHECK(month_grid({2026, 8}, 6).weeks == 6); // August 2026 begins on a Saturday
    CHECK(month_grid({2026, 13}, 0).weeks == 0);
}

TEST_CASE("a slider follows the pointer along its track and stops at its ends", "[panel]") {
    CHECK(slider_percent(100, 100, 300) == 0);
    CHECK(slider_percent(300, 100, 300) == 100);
    CHECK(slider_percent(200, 100, 300) == 50);
    CHECK(slider_percent(50, 100, 300) == 0);
    CHECK(slider_percent(900, 100, 300) == 100);
    CHECK(slider_percent(101, 100, 300) == 1);
    CHECK(slider_percent(5, 10, 10) == 0); // no track
}

TEST_CASE("a Wi-Fi signal has none to three bars", "[panel]") {
    CHECK(signal_bars(0) == 0);
    CHECK(signal_bars(24) == 0);
    CHECK(signal_bars(25) == 1);
    CHECK(signal_bars(60) == 2);
    CHECK(signal_bars(75) == 3);
    CHECK(signal_bars(100) == 3);
}
