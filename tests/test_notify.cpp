#include <catch2/catch_test_macros.hpp>

#include "history.h"

using namespace wincpp::notify;

namespace {

Entry day(const wchar_t* label) {
    Entry e;
    e.day = true;
    e.title = label;
    return e;
}

Entry note(const wchar_t* time, const wchar_t* title, const wchar_t* text, const wchar_t* open) {
    Entry e;
    e.time = time;
    e.title = title;
    e.text = text;
    e.open = open;
    return e;
}

} // namespace

TEST_CASE("a history line stays one line", "[notify]") {
    CHECK(line(L"t", L"a\tb", L"c\r\nd", L"") == L"t\ta b\tc  d\t\n");
    CHECK(line(L"t", L"a", L"b", L"C:\\x y") == L"t\ta\tb\tC:\\x y\n");
}

TEST_CASE("the text is the words before --open", "[notify]") {
    const std::vector<std::wstring> with = {L"a", L"b", L"--open", L"c:/x", L"ignored"};
    CHECK(split_open(with) == Request{L"a b", L"c:/x"});
    const std::vector<std::wstring> cut = {L"a", L"--open"};
    CHECK(split_open(cut) == Request{L"a", std::nullopt});
    const std::vector<std::wstring> plain = {L"only", L"text"};
    CHECK(split_open(plain) == Request{L"only text", std::nullopt});
    CHECK(split_open({}) == Request{L"", std::nullopt});
}

TEST_CASE("the history is grouped by day, newest first", "[notify]") {
    const std::wstring all = L"2026-12-12 10:00\tOld\tx\r\n\r\n2026-12-13 09:00\tY\ty\tC:\\a\n2026-12-14 08:00\tNew\tz\t\n2026-12-14 08:30\tNewer\t\t\n";
    const std::vector<Entry> expected = {day(L"Today"), note(L"08:30", L"Newer", L"", L""), note(L"08:00", L"New", L"z", L""), day(L"Yesterday"),
        note(L"09:00", L"Y", L"y", L"C:\\a"), day(L"12.12.2026"), note(L"10:00", L"Old", L"x", L"")};
    CHECK(entries(all, L"2026-12-14", L"2026-12-13", L"Today", L"Yesterday") == expected);
    CHECK(entries(L"", L"a", L"b", L"T", L"Y").empty());
    CHECK(entries(L"\n\n  \n", L"a", L"b", L"T", L"Y").empty());
}

TEST_CASE("damaged history lines are shown as far as they go", "[notify]") {
    const auto got = entries(L"short\n2026-12-14 08:00\tonly a title", L"2026-12-14", L"", L"Today", L"Yesterday");
    const std::vector<Entry> expected = {day(L"Today"), note(L"08:00", L"only a title", L"", L""), day(L"short"), note(L"short", L"", L"", L"")};
    CHECK(got == expected);
    // a tab inside the last field belongs to it
    CHECK(entries(L"2026-12-14 08:00\ta\tb\tc\td", L"", L"", L"T", L"Y").back().open == L"c\td");
}

TEST_CASE("only the newest notifications are listed", "[notify]") {
    std::wstring all;
    for (int i = 0; i < 400; ++i) {
        all += line(L"2026-12-14 08:00", std::to_wstring(i), L"", L"");
    }
    const auto got = entries(all, L"2026-12-14", L"", L"Today", L"Yesterday");
    REQUIRE(got.size() == kShown + 1); // one day heading
    CHECK(got[1].title == L"399");
    CHECK(got.back().title == L"100");
}

TEST_CASE("dates are labelled", "[notify]") {
    CHECK(date_label(L"2026-12-14", L"2026-12-14", L"2026-12-13", L"Today", L"Yesterday") == L"Today");
    CHECK(date_label(L"2026-12-13", L"2026-12-14", L"2026-12-13", L"Today", L"Yesterday") == L"Yesterday");
    CHECK(date_label(L"2026-01-02", L"2026-12-14", L"2026-12-13", L"Today", L"Yesterday") == L"02.01.2026");
    CHECK(date_label(L"garbage", L"a", L"b", L"T", L"Y") == L"garbage");
}

TEST_CASE("notifications of other programs stand between ours, by time", "[notify]") {
    CHECK(headed(L"Mail", L"Hello") == L"Mail \u00b7 Hello");
    CHECK(headed(L"Mail", L"") == L"Mail");
    CHECK(headed(L"Mail", L"Mail") == L"Mail");
    CHECK(headed(L"", L"Hello") == L"Hello");
    const std::wstring own = L"2026-12-14 10:00\ta\t\t\n2026-12-14 12:00\tc\t\t\n";
    CHECK(merged(own, L"2026-12-14 11:00\tb\t\t\n2026-12-14 12:00\td\t\t\n") == L"2026-12-14 10:00\ta\t\t\n2026-12-14 11:00\tb\t\t\n2026-12-14 12:00\tc\t\t\n2026-12-14 12:00\td\t\t\n");
    CHECK(merged(own, L"") == own);
    CHECK(merged(L"", L"").empty());
}

TEST_CASE("the words of a Windows notification are read from its XML", "[notify]") {
    CHECK(toast_text(L"<toast><visual><binding template=\"ToastGeneric\"><text>New mail</text><text hint-maxLines=\"2\">Tea &amp; cake &lt;3</text><text>today</text></binding></visual></toast>")
          == Toast{L"New mail", L"Tea & cake <3 today"});
    CHECK(toast_text(L"<binding><text/><text placement=\"attribution\">via Web</text><text>One</text></binding><binding><text>Two</text></binding>") == Toast{L"One", L""});
    CHECK(toast_text(L"<binding><textbox>no</textbox><text><![CDATA[a < b]]></text></binding>") == Toast{L"a < b", L""});
    CHECK(toast_text(L"") == Toast{});
    CHECK(toast_text(L"no markup at all") == Toast{});
    CHECK(toast_text(L"<binding><text") == Toast{});
    CHECK(toast_text(L"<binding><text>cut sho") == Toast{L"cut sho", L""});
}
