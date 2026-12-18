#include <catch2/catch_test_macros.hpp>

#include <wincpp/utf16.h>

#include "helpers.h"
#include "reg.h"

using namespace wincpp;
using namespace wincpp::regedit;

namespace {

/// The test key's path as the editor spells it.
std::wstring long_path(const test::TempKey& key) {
    REQUIRE(key.path.starts_with(L"HKCU\\"));
    return L"HKEY_CURRENT_USER" + key.path.substr(4);
}

} // namespace

TEST_CASE("typed values read back as they were typed", "[regedit]") {
    const std::pair<DWORD, const wchar_t*> cases[] = {{REG_SZ, L"a b"}, {REG_EXPAND_SZ, L"%TEMP%\\x"}, {REG_MULTI_SZ, L"a|b"}, {REG_MULTI_SZ, L""},
        {REG_DWORD, L"0x1f"}, {REG_QWORD, L"0xffffffffff"}, {REG_BINARY, L"00 ff 10"}, {REG_SZ, L""}, {REG_BINARY, L""}, {REG_NONE, L"de ad"}};
    for (const auto& [type, typed] : cases) {
        INFO(to_utf8(typed));
        const auto data = parse(type, typed);
        REQUIRE(data);
        CHECK(show(type, *data) == typed);
    }
    CHECK(parse(REG_DWORD, L"10") == Bytes{10, 0, 0, 0});
    CHECK(parse(REG_DWORD, L" 0xFF ") == Bytes{255, 0, 0, 0});
    CHECK(parse(REG_SZ, L"A") == Bytes{0x41, 0, 0, 0});
    CHECK(parse(REG_MULTI_SZ, L"a|b") == Bytes{0x61, 0, 0, 0, 0x62, 0, 0, 0, 0, 0});
    CHECK(parse(REG_BINARY, L"0aFF\r\n10") == Bytes{0x0a, 0xff, 0x10});
}

TEST_CASE("what is not a value of the type is refused", "[regedit]") {
    CHECK_FALSE(parse(REG_DWORD, L"0x100000000"));
    CHECK_FALSE(parse(REG_DWORD, L""));
    CHECK_FALSE(parse(REG_DWORD, L"-1"));
    CHECK_FALSE(parse(REG_DWORD, L"12a"));
    CHECK_FALSE(parse(REG_DWORD, L"0x"));
    CHECK_FALSE(parse(REG_QWORD, L"18446744073709551616")); // one more than fits
    CHECK(parse(REG_QWORD, L"18446744073709551615"));
    CHECK_FALSE(parse(REG_BINARY, L"abc"));
    CHECK_FALSE(parse(REG_BINARY, L"\u0451\u0451"));
    CHECK_FALSE(parse(REG_BINARY, L"0x10"));
}

TEST_CASE("data of an unexpected size is shown as bytes, not guessed", "[regedit]") {
    CHECK(show(REG_DWORD, Bytes{1, 2, 3}) == L"01 02 03");
    CHECK(show(REG_QWORD, Bytes{1, 2, 3, 4}) == L"01 02 03 04");
    CHECK(show(REG_SZ, Bytes{0x41, 0, 0x42}).size() == 1); // an odd last byte is dropped
    CHECK(show(REG_SZ, Bytes{0x41, 0, 0, 0, 0x42, 0}) == L"A"); // ends at the first end mark
    CHECK(show(REG_MULTI_SZ, Bytes{}) == L"");
    CHECK(show(REG_BINARY, Bytes{}) == L"");
    CHECK(type_name(REG_QWORD) == L"REG_QWORD");
    CHECK(type_name(99) == L"?");
    CHECK(empty_value(REG_DWORD).size() == 4);
    CHECK(empty_value(REG_BINARY).empty());
    CHECK(show(REG_SZ, empty_value(REG_SZ)).empty());
}

TEST_CASE("roots and their first level are never removed", "[regedit]") {
    CHECK_FALSE(may_remove(L"HKEY_LOCAL_MACHINE"));
    CHECK_FALSE(may_remove(L"HKEY_LOCAL_MACHINE\\SOFTWARE"));
    CHECK(may_remove(L"HKEY_LOCAL_MACHINE\\SOFTWARE\\X"));
    CHECK(leaf(L"HKEY_CURRENT_USER\\Software\\X") == L"X");
    CHECK(leaf(L"HKEY_USERS") == L"HKEY_USERS");
    CHECK(valid_key_name(L"New Key #1"));
    CHECK_FALSE(valid_key_name(L""));
    CHECK_FALSE(valid_key_name(L"a\\b"));
    CHECK_FALSE(valid_key_name(std::wstring(256, L'x')));
    CHECK(delete_key(L"HKEY_CURRENT_USER\\Software") == ERROR_ACCESS_DENIED); // refused before the registry is asked
    CHECK(rename_key(L"HKEY_CURRENT_USER\\Software", L"x") == ERROR_ACCESS_DENIED);
}

TEST_CASE("the security functions get their own spelling of a key", "[regedit]") {
    CHECK(security_object(L"HKEY_LOCAL_MACHINE\\SOFTWARE\\X") == L"MACHINE\\SOFTWARE\\X");
    CHECK(security_object(L"HKEY_CURRENT_USER") == L"CURRENT_USER");
    CHECK(security_object(L"HKEY_CLASSES_ROOT\\.txt") == L"CLASSES_ROOT\\.txt");
    CHECK(security_object(L"HKEY_USERS\\S-1-5-18") == L"USERS\\S-1-5-18");
}

TEST_CASE("the search walks keys in order and hands a key's values out before going deeper", "[regedit]") {
    const Search::Subkeys keys = [](const std::wstring& p) -> std::vector<std::wstring> {
        if (p == L"R") { return {L"hit", L"b"}; }
        if (p == L"R\\b") { return {L"HIT2"}; }
        return {};
    };
    const Search::Values values = [](const std::wstring& p) -> std::vector<std::pair<std::wstring, std::wstring>> {
        if (p == L"R\\b") { return {{L"x", L"a Hit here"}, {L"no", L""}, {L"A-hit", L""}}; }
        return {};
    };
    Search search(L"HIT", {L"R"});
    const std::atomic<bool> go{false};
    std::vector<Hit> all;
    while (auto hit = search.step(keys, values, go)) {
        all.push_back(*hit);
    }
    const std::vector<Hit> expected = {{L"R\\b", L"A-hit"}, {L"R\\b", L"x"}, {L"R\\b\\HIT2", std::nullopt}, {L"R\\hit", std::nullopt}};
    CHECK(all == expected);
    CHECK_FALSE(search.step(keys, values, go)); // the end stays the end
}

TEST_CASE("a stopped search keeps its place", "[regedit]") {
    const Search::Subkeys keys = [](const std::wstring& p) -> std::vector<std::wstring> { return p == L"R" ? std::vector<std::wstring>{L"a", L"hit"} : std::vector<std::wstring>{}; };
    const Search::Values none = [](const std::wstring&) { return std::vector<std::pair<std::wstring, std::wstring>>{}; };
    Search search(L"hit", {L"R"});
    std::atomic<bool> stop{true};
    CHECK_FALSE(search.step(keys, none, stop));
    stop = false;
    const auto hit = search.step(keys, none, stop);
    REQUIRE(hit);
    CHECK(hit->first == L"R\\hit");
}

TEST_CASE("keys and values are made, listed, renamed and deleted in a key of the test's own", "[regedit][system]") {
    const test::TempKey key;
    const std::wstring root = long_path(key);

    bool created = false;
    REQUIRE(create_key(root, L"Zeta", created) == ERROR_SUCCESS);
    CHECK(created);
    REQUIRE(create_key(root, L"alpha", created) == ERROR_SUCCESS);
    REQUIRE(create_key(root, L"alpha", created) == ERROR_SUCCESS);
    CHECK_FALSE(created); // it was there
    CHECK(create_key(root, L"a\\b", created) == ERROR_INVALID_NAME);
    CHECK(subkeys(root) == std::vector<std::wstring>{L"alpha", L"Zeta"}); // sorted without regard to case

    const std::wstring alpha = root + L"\\alpha";
    REQUIRE(set_value(alpha, L"Text", REG_SZ, *parse(REG_SZ, L"hello")) == ERROR_SUCCESS);
    REQUIRE(set_value(alpha, L"", REG_DWORD, *parse(REG_DWORD, L"7")) == ERROR_SUCCESS); // the default value
    REQUIRE(set_value(alpha, L"big", REG_BINARY, Bytes(20'000, 0xAB)) == ERROR_SUCCESS); // more than the first buffer
    auto all = values(alpha);
    REQUIRE(all.size() == 3);
    CHECK(all[0].name.empty());
    CHECK(show(all[0].type, all[0].data) == L"0x7");
    CHECK(all[1].name == L"big");
    CHECK(all[1].data.size() == 20'000);
    CHECK(show(all[2].type, all[2].data) == L"hello");

    REQUIRE(rename_value(alpha, all[2], L"Renamed") == ERROR_SUCCESS);
    REQUIRE(delete_value(alpha, L"big") == ERROR_SUCCESS);
    all = values(alpha);
    REQUIRE(all.size() == 2);
    CHECK(all[1].name == L"Renamed");
    CHECK(show(all[1].type, all[1].data) == L"hello");

    REQUIRE(create_key(alpha, L"deep", created) == ERROR_SUCCESS);
    REQUIRE(rename_key(alpha, L"beta") == ERROR_SUCCESS);
    CHECK(subkeys(root) == std::vector<std::wstring>{L"beta", L"Zeta"});
    CHECK(subkeys(root + L"\\beta") == std::vector<std::wstring>{L"deep"});
    REQUIRE(delete_key(root + L"\\beta") == ERROR_SUCCESS); // with what is in it
    CHECK(subkeys(root) == std::vector<std::wstring>{L"Zeta"});

    CHECK(subkeys(root + L"\\no such key").empty());
    CHECK(values(L"NOT_A_ROOT\\x").empty());
    CHECK(set_value(root + L"\\no such key", L"v", REG_SZ, {}) == ERROR_FILE_NOT_FOUND);
}

TEST_CASE("a key's permissions list its accounts", "[regedit][system]") {
    const test::TempKey key;
    std::wstring listed;
    REQUIRE(list_permissions(long_path(key), listed) == ERROR_SUCCESS);
    CHECK_FALSE(listed.empty());
    CHECK(listed.find(L'\n') != std::wstring::npos);
    std::wstring nothing;
    CHECK(list_permissions(long_path(key) + L"\\no such key", nothing) != ERROR_SUCCESS);
}
