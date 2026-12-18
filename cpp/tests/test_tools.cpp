// The event viewer's and the device manager's rules.
#include <catch2/catch_test_macros.hpp>

#include "eventxml.h"
#include "devrules.h"

using namespace wincpp;

TEST_CASE("fields are read out of an event's XML", "[events]") {
    const std::wstring_view x = L"<Event><System><Provider Name='Service Control Manager' Guid='{1}'/><EventID Qualifiers='1'>7036</EventID>"
                                L"<LevelName>no</LevelName><Level>4</Level><TimeCreated SystemTime=\"2026-12-14T10:11:12.5Z\"/><Empty/></System></Event>";
    CHECK(events::field(x, L"Provider", L"Name") == L"Service Control Manager");
    CHECK(events::field(x, L"Provider", L"Guid") == L"{1}");
    CHECK(events::field(x, L"EventID") == L"7036");
    CHECK(events::field(x, L"Level") == L"4"); // not the text of <LevelName>
    CHECK(events::field(x, L"TimeCreated", L"SystemTime") == L"2026-12-14T10:11:12.5Z");
    CHECK_FALSE(events::field(x, L"Task"));
    CHECK_FALSE(events::field(x, L"Provider", L"Missing"));
    CHECK_FALSE(events::field(x, L"Provider", L"ame")); // a whole attribute name only
    CHECK_FALSE(events::field(x, L"Empty"));
}

TEST_CASE("cut-off XML gives nothing instead of reading past its end", "[events]") {
    CHECK_FALSE(events::field(L"<Level", L"Level"));
    CHECK_FALSE(events::field(L"<Provider Name='abc", L"Provider", L"Name"));
    CHECK_FALSE(events::field(L"<Provider Name=", L"Provider", L"Name"));
    CHECK_FALSE(events::field(L"<Provider Name=x>", L"Provider", L"Name"));
    CHECK(events::field(L"<Level>3", L"Level") == L"3");
    CHECK_FALSE(events::field(L"", L"Level"));
}

TEST_CASE("an event's time is read as six numbers", "[events]") {
    CHECK(events::parse_time(L"2026-12-14T10:11:12.5Z") == events::Utc{2026, 12, 14, 10, 11, 12});
    CHECK(events::parse_time(L"2026-01-02T03:04:05Z") == events::Utc{2026, 1, 2, 3, 4, 5});
    CHECK(events::parse_time(L"2026-12-14T10:11:12.1234567Z") == events::Utc{2026, 12, 14, 10, 11, 12});
    CHECK_FALSE(events::parse_time(L""));
    CHECK_FALSE(events::parse_time(L"2026-12-14"));
    CHECK_FALSE(events::parse_time(L"2026-13-14T10:11:12Z"));
    CHECK_FALSE(events::parse_time(L"2026-12-14T24:11:12Z"));
    CHECK_FALSE(events::parse_time(L"yesterday"));
    CHECK_FALSE(events::parse_time(L"99999999999999999999-1-1T1:1:1Z"));
}

TEST_CASE("levels and the text search", "[events]") {
    CHECK(events::level_of(L"1") == events::Level::critical);
    CHECK(events::level_of(L"2") == events::Level::error);
    CHECK(events::level_of(L"3") == events::Level::warning);
    CHECK(events::level_of(L"0") == events::Level::information);
    CHECK(events::level_of(L"") == events::Level::information);
    CHECK(events::level_of(L"5") == events::Level::verbose);
    const std::wstring xml = events::lower(L"<Data>Диск C: Almost FULL</Data>");
    CHECK(events::matches(xml, events::lower(L"almost full")));
    CHECK(events::matches(xml, events::lower(L"ДИСК")));
    CHECK(events::matches(xml, L""));
    CHECK_FALSE(events::matches(xml, L"empty"));
}

TEST_CASE("devices Windows depends on are neither disabled nor removed", "[devices]") {
    CHECK(devices::is_protected(L"DiskDrive"));
    CHECK(devices::is_protected(L"display"));
    CHECK(devices::is_protected(L"HIDClass"));
    CHECK_FALSE(devices::is_protected(L"Net"));
    CHECK_FALSE(devices::is_protected(L""));
    CHECK_FALSE(devices::may_disable(L"Keyboard"));
    CHECK(devices::may_disable(L"Bluetooth"));
    CHECK_FALSE(devices::may_uninstall(L"Mouse", false));
    CHECK(devices::may_uninstall(L"Mouse", true)); // a leftover entry of a mouse that is gone
    CHECK(devices::may_uninstall(L"USB", false));
}

TEST_CASE("a device's label marks problems and absence", "[devices]") {
    CHECK(devices::label(L"Camera", false, 0, L"not connected") == L"Camera");
    CHECK(devices::label(L"Camera", false, 28, L"not connected") == L"\u26A0 Camera");
    CHECK(devices::label(L"Camera", true, 28, L"not connected") == L"Camera (not connected)");
}
