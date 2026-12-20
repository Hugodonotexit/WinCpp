#include <catch2/catch_test_macros.hpp>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/text.h>

#include "helpers.h"

using namespace wincpp;

TEST_CASE("settings are read and written back", "[config]") {
    const auto config = Config::parse("version=1\ntop = yes\n\n; a comment\n[general]\nlanguage = ru\r\n[bar]\nheight=32\n", L"test");
    REQUIRE(config);
    CHECK(config.value().get("general", "language") == "ru");
    CHECK(config.value().get("bar", "height") == "32");
    CHECK(config.value().get("", "top") == "yes");
    CHECK_FALSE(config.value().get("general", "height").has_value());
    CHECK(config.value().serialize() == "version=1\ntop=yes\n\n[general]\nlanguage=ru\n\n[bar]\nheight=32\n");
    // what was written is read back the same
    const auto again = Config::parse(config.value().serialize(), L"test");
    REQUIRE(again);
    CHECK(again.value().serialize() == config.value().serialize());
}

TEST_CASE("an empty settings file is an empty config", "[config]") {
    const auto config = Config::parse("", L"test");
    REQUIRE(config);
    CHECK(config.value().serialize() == "version=1\n");
}

TEST_CASE("set replaces a value and keeps it on one line", "[config]") {
    Config config;
    config.set("general", "language", "en");
    config.set("general", "language", "r\nu");
    CHECK(config.get("general", "language") == "r u");
}

TEST_CASE("a settings file of another version is refused", "[config]") {
    set_lang(Lang::en);
    const auto newer = Config::parse("version=2\n[general]\nlanguage=ru\n", L"c.ini");
    REQUIRE_FALSE(newer);
    CHECK(newer.error().message == L"c.ini: the settings file has format version 2, this WinCpp knows version 1");
    CHECK_FALSE(Config::parse("[general]\nlanguage=ru\n", L"c.ini")); // no version
    CHECK_FALSE(Config::parse("language=ru\nversion=1\n", L"c.ini")); // the version is not first
    CHECK_FALSE(Config::parse("version=one\n", L"c.ini"));
}

TEST_CASE("a damaged line is reported with its number", "[config]") {
    set_lang(Lang::en);
    const auto bad = Config::parse("version=1\n[general]\nno equals sign\n", L"c.ini");
    REQUIRE_FALSE(bad);
    CHECK(bad.error().message == L"c.ini: line 3 of the settings file is not valid");
    CHECK_FALSE(Config::parse("version=1\n[general\n", L"c.ini"));
    CHECK_FALSE(Config::parse("version=1\n=value\n", L"c.ini"));
}

TEST_CASE("the settings file is saved and loaded", "[config]") {
    const test::TempDir dir;
    const auto file = dir.path / L"sub" / L"config.ini";
    const auto missing = load_config(file);
    REQUIRE(missing);
    CHECK(missing.value().serialize() == "version=1\n");

    Config config;
    config.set("general", "language", "ru");
    REQUIRE(save_config(file, config));
    const auto loaded = load_config(file);
    REQUIRE(loaded);
    CHECK(loaded.value().get("general", "language") == "ru");
    CHECK_FALSE(std::filesystem::exists(dir.path / L"sub" / L"config.ini.tmp"));
}

TEST_CASE("whole files are read and replaced", "[files]") {
    const test::TempDir dir;
    const auto file = dir.path / L"a.bin";
    const auto none = read_file(file);
    REQUIRE(none);
    CHECK_FALSE(none.value().has_value());
    const std::string bytes("one\0two", 7);
    REQUIRE(write_file_atomic(file, bytes));
    REQUIRE(write_file_atomic(file, bytes + "!"));
    const auto text = read_file(file);
    REQUIRE(text);
    CHECK(text.value() == bytes + "!");
}
