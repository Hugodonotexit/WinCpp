#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include "clipcore.h"

using namespace wincpp::clip;

namespace {

Entry text(std::wstring s, bool pinned = false) {
    return {std::move(s), {}, 0, 0, pinned};
}

/// A packed DIB: a 40-byte header and `rows` of pixels.
std::vector<std::uint8_t> dib(std::int32_t width, std::int32_t height, std::uint16_t depth, std::size_t pixel_bytes, std::uint32_t compression = 0) {
    std::vector<std::uint8_t> out(40 + pixel_bytes);
    const std::uint32_t size = 40;
    const std::uint16_t planes = 1;
    std::memcpy(out.data(), &size, 4);
    std::memcpy(out.data() + 4, &width, 4);
    std::memcpy(out.data() + 8, &height, 4);
    std::memcpy(out.data() + 12, &planes, 2);
    std::memcpy(out.data() + 14, &depth, 2);
    std::memcpy(out.data() + 16, &compression, 4);
    return out;
}

} // namespace

TEST_CASE("the newest copy is first, and the same copy again moves up", "[clip]") {
    History h;
    CHECK(h.add(text(L"one")));
    CHECK(h.add(text(L"two")));
    CHECK(h.add(text(L"one")));
    REQUIRE(h.entries().size() == 2);
    CHECK(h.entries()[0].text == L"one");
    CHECK(h.entries()[1].text == L"two");
    CHECK(!h.add(text(L""))); // nothing to keep
    CHECK(h.entries().size() == 2);
}

TEST_CASE("a pinned copy stays pinned when it is copied again, and survives clearing", "[clip]") {
    History h;
    h.add(text(L"keep"));
    h.toggle_pin(0);
    h.add(text(L"other"));
    h.add(text(L"keep"));
    REQUIRE(h.entries().size() == 2);
    CHECK(h.entries()[0].text == L"keep");
    CHECK(h.entries()[0].pinned);
    h.clear();
    REQUIRE(h.entries().size() == 1);
    CHECK(h.entries()[0].text == L"keep");
    h.remove(0);
    CHECK(h.entries().empty());
    h.remove(5); // not there: nothing happens
    h.toggle_pin(5);
}

TEST_CASE("the list is held to its limits, the oldest unpinned going first", "[clip]") {
    History h;
    h.add(text(L"first"));
    h.toggle_pin(0);
    for (std::size_t i = 0; i < kMostEntries + 5; ++i) {
        h.add(text(L"copy " + std::to_wstring(i)));
    }
    REQUIRE(h.entries().size() == kMostEntries);
    CHECK(h.entries().front().text == L"copy " + std::to_wstring(kMostEntries + 4));
    CHECK(h.entries().back().text == L"first"); // pinned: it stays though it is the oldest
    CHECK(h.entries()[kMostEntries - 2].text == L"copy 6");

    History big;
    Entry picture;
    picture.image.assign(kMostOne, 1);
    CHECK(big.add(picture));
    picture.image.push_back(1); // one byte too heavy
    CHECK(!big.add(picture));
    for (std::uint8_t i = 2; i < 8; ++i) {
        Entry next;
        next.image.assign(kMostOne, i);
        big.add(next);
    }
    CHECK(big.entries().size() == kMostBytes / kMostOne); // four of 24 MB fit into 96
    CHECK(big.entries().front().image.front() == 7);
}

TEST_CASE("a row shows the beginning of a text on one line", "[clip]") {
    CHECK(preview(L"hello", 20) == L"hello");
    CHECK(preview(L"  two\r\n\tlines  here \n", 40) == L"two lines here");
    CHECK(preview(L"abcdefghij", 5) == L"abcde\x2026");
    CHECK(preview(L"abc def", 4) == L"abc\x2026"); // no room for the space and a letter
    CHECK(preview(L"", 10).empty());
    CHECK(preview(L" \n ", 10).empty());
}

TEST_CASE("a copy its program marks as private is not kept", "[clip]") {
    const std::uint32_t no = 0, yes = 1;
    CHECK(may_keep(false, nullptr));
    CHECK(!may_keep(true, nullptr));
    CHECK(!may_keep(false, &no));
    CHECK(may_keep(false, &yes));
    CHECK(!may_keep(true, &yes));
}

TEST_CASE("a picture from the clipboard is read only when its rows are all there", "[clip]") {
    CHECK(read_dib(dib(4, 2, 32, 32)) == Dib{4, 2, 40});
    CHECK(read_dib(dib(4, -2, 32, 32)) == Dib{4, 2, 40}); // rows from the top
    CHECK(read_dib(dib(3, 2, 24, 24)) == Dib{3, 2, 40});  // rows are padded to four bytes: 12 each
    CHECK(!read_dib(dib(3, 2, 24, 23)));                   // one byte short
    CHECK(!read_dib(dib(4, 2, 32, 31)));
    CHECK(!read_dib(dib(0, 2, 32, 32)));
    CHECK(!read_dib(dib(4, 0, 32, 32)));
    CHECK(!read_dib(dib(100000, 100000, 32, 32))); // a header that promises far more than is there
    CHECK(!read_dib(dib(4, 2, 32, 32, 1)));        // compressed: not read
    CHECK(!read_dib(dib(4, 2, 7, 32)));            // no such depth
    CHECK(read_dib(dib(4, 2, 32, 32 + 12, 3)) == Dib{4, 2, 52}); // colour masks after the header
    CHECK(read_dib(dib(2, 2, 8, 256 * 4 + 8)) == Dib{2, 2, 40 + 1024}); // a colour table before the rows
    CHECK(!read_dib(dib(2, 2, 8, 8)));                                  // the table alone would not fit
    const std::vector<std::uint8_t> small(39);
    CHECK(!read_dib(small));
    std::vector<std::uint8_t> lying = dib(4, 2, 32, 32);
    const std::uint32_t header = 4000;
    std::memcpy(lying.data(), &header, 4);
    CHECK(!read_dib(lying));
}
