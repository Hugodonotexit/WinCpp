#include <catch2/catch_test_macros.hpp>

#include <string>

#include <wincpp/content.h>
#include <wincpp/fingerprint.h>
#include <wincpp/index.h>

using namespace wincpp;

TEST_CASE("a fingerprint never hides a phrase that is in the text", "[fingerprint]") {
    const std::string text = "the quick brown fox jumps over the lazy dog; \xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xD0\xBC\xD0\xB8\xD1\x80";
    const std::string set = fingerprint::make(text);
    CHECK(set.size() == fingerprint::kMinBytes);
    for (std::size_t from = 0; from < text.size(); ++from) {
        for (std::size_t length = 1; from + length <= text.size() && length < 12; ++length) {
            CHECK(fingerprint::may_hold(set, text.substr(from, length)));
        }
    }
    CHECK(!fingerprint::may_hold(set, "zebra"));
    CHECK(!fingerprint::may_hold(set, "quick red"));
    CHECK(fingerprint::may_hold(set, "zz")); // too short to judge: the file is read
    CHECK(fingerprint::may_hold("", "zebra")); // no set of a right size: read
    CHECK(fingerprint::may_hold(std::string(33, '\0'), "zebra"));
    CHECK(!fingerprint::may_hold(fingerprint::make(""), "zebra")); // an empty text holds nothing

    // a long text gets a larger set, up to the cap, and still rules most things out
    std::string big;
    for (int i = 0; i < 4000; ++i) {
        big += "line " + std::to_string(i) + " of some ordinary text\n";
    }
    const std::string big_set = fingerprint::make(big);
    CHECK(big_set.size() == fingerprint::kMaxBytes);
    CHECK(fingerprint::may_hold(big_set, "line 3999 of some"));
    CHECK(!fingerprint::may_hold(big_set, "quarterly zebra report"));
}

TEST_CASE("what holds() finds is always in the searchable text", "[fingerprint]") {
    const std::string utf16 = std::string("\xFF\xFE", 2) + std::string("H\0e\0l\0l\0o\0 \0W\0o\0r\0l\0d\0", 22);
    const std::string cp1251 = "\xCF\xF0\xE8\xE2\xE5\xF2, report"; // "Привет" in Windows-1251
    const std::string utf8 = "Caf\xC3\x89 M\xC3\x9CNCHEN notes";
    const std::string binary = std::string("MZ\0\0hello", 9);
    struct Case {
        const std::string* bytes;
        const char* phrase;
        bool there;
    };
    for (const Case& one : {Case{&utf16, "hello w", true}, Case{&utf16, "zebra", false}, Case{&cp1251, "report", true}, Case{&cp1251, "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82", true},
             Case{&utf8, "caf\xC3\xA9 m\xC3\xBCnchen", true}, Case{&utf8, "notes", true}, Case{&binary, "hello", false}}) {
        INFO(one.phrase);
        CHECK(content::holds(*one.bytes, one.phrase) == one.there);
        const std::string text = content::searchable(*one.bytes);
        CHECK((text.find(one.phrase) != std::string::npos) == one.there);
        if (one.there) {
            CHECK(fingerprint::may_hold(fingerprint::make(text), one.phrase));
        }
    }
    CHECK(content::searchable(binary).empty());
    CHECK(content::searchable("").empty());
    CHECK(content::searchable("Plain ASCII") == "plain ascii");
}

TEST_CASE("the fingerprint file reads back, and a damaged or foreign one does no harm", "[fingerprint]") {
    fingerprint::Store store;
    store["c:\\users\\me\\a.txt"] = {12, 34, fingerprint::make("hello world")};
    store["c:\\users\\me\\\xD1\x84.md"] = {0xFFFFFFFFFFULL, 0x1DB0000000000000ULL, fingerprint::make(std::string(5000, 'x'))};
    const std::string bytes = fingerprint::format(store);
    CHECK(fingerprint::parse(bytes) == store);
    CHECK(fingerprint::parse(std::string(fingerprint::kHead)) == fingerprint::Store{});
    CHECK(!fingerprint::parse(""));
    CHECK(!fingerprint::parse("wincpp-fingerprints 2\n"));
    CHECK(!fingerprint::parse("something else"));
    // every cut leaves only whole entries
    for (std::size_t cut = fingerprint::kHead.size(); cut < bytes.size(); ++cut) {
        const auto part = fingerprint::parse(bytes.substr(0, cut));
        REQUIRE(part);
        for (const auto& [path, entry] : *part) {
            CHECK(store.at(path) == entry);
        }
    }
    // an entry with a set of a wrong size is not written, and one read from a file stops the reading
    store["bad"] = {1, 1, std::string(33, 'x')};
    CHECK(fingerprint::parse(fingerprint::format(store))->size() == 2);
    std::string broken = bytes;
    broken[fingerprint::kHead.size()] = '\0';
    broken[fingerprint::kHead.size() + 1] = '\0'; // a path of no length
    CHECK(fingerprint::parse(broken)->empty());
}
