#include <catch2/catch_test_macros.hpp>

#include "media.h"

using namespace wincpp::player;
using std::filesystem::path;

TEST_CASE("SubRip subtitles are read", "[player]") {
    const auto cues = srt(L"1\r\n00:00:01,500 --> 00:00:02,000\r\n<i>Привет</i>\r\n{\\an8}мир\r\n\r\nbroken\r\n\r\n2\r\n01:00:00.000 --> 01:00:01.000 X1:10\r\nb");
    const std::vector<Cue> expected = {{15 * kTicks / 10, 2 * kTicks, L"Привет\r\nмир"}, {3600 * kTicks, 3601 * kTicks, L"b"}};
    CHECK(cues == expected);
    CHECK(cue_at(cues, 0).empty());
    CHECK(cue_at(cues, 15 * kTicks / 10) == L"Привет\r\nмир");
    CHECK(cue_at(cues, 2 * kTicks).empty()); // the end is not part of the cue
    CHECK(cue_at(cues, 3600 * kTicks + 1) == L"b");
}

TEST_CASE("what is not a subtitle time gives no cue", "[player]") {
    CHECK(srt(L"").empty());
    CHECK(srt(L"9999999999999999999:00:00,000 --> 1,0").empty());
    CHECK(srt(L"99999999999999:00:00,000 --> 99999999999999:00:01,000\nx").empty()); // too far to count in ticks
    CHECK(srt(L"00:00:01 --> 00:00:02\nx").empty());       // no milliseconds
    CHECK(srt(L"00:00:01,5 --> 00:00:02,000\nx").empty()); // three digits, not one
    CHECK(srt(L"a:b:c,000 --> 00:00:02,000\nx").empty());
    CHECK(srt(L"00:00:01,000 -->\nx").empty());
    CHECK(srt(L"--> \n\n-->").empty());
    const auto bare = srt(L"00:00:01,000 --> 00:00:02,000"); // a cue may have no text
    REQUIRE(bare.size() == 1);
    CHECK(bare[0].text.empty());
    CHECK(srt(L"5,000 --> 1:05,250\nx") == std::vector<Cue>{{5 * kTicks, 65 * kTicks + kTicks / 4, L"x"}});
}

TEST_CASE("a playlist wraps around and an .m3u list is read", "[player]") {
    const std::vector<path> all = {L"b.MP3", L"a.mp4", L"c.txt"};
    CHECK(neighbour(all, L"b.MP3", 1) == path(L"a.mp4"));
    CHECK(neighbour(all, L"a.mp4", -1) == path(L"b.MP3"));
    CHECK(neighbour(all, L"b.MP3", -1) == path(L"c.txt"));
    CHECK(neighbour(all, L"c.txt", 1) == path(L"b.MP3"));
    CHECK(neighbour(all, L"c.txt", 7) == path(L"b.MP3"));
    CHECK_FALSE(neighbour(all, L"z", 1));
    CHECK_FALSE(neighbour({}, L"z", 1));
    const std::vector<path> expected = {path(L"d") / L"a.mp3", path(L"C:\\music\\b.flac")};
    CHECK(m3u(L"#EXTM3U\r\n  a.mp3\r\nhttp://x/y\r\n\r\nC:\\music\\b.flac\r\n", L"d") == expected);
    CHECK(m3u(L"", L"d").empty());
}

TEST_CASE("media files are known by their extension", "[player]") {
    CHECK(is_media(L"a.MP3"));
    CHECK(is_media(L"C:\\x\\film.mkv"));
    CHECK_FALSE(is_media(L"notes.txt"));
    CHECK_FALSE(is_media(L"mp3"));
    CHECK_FALSE(is_media(L"list.m3u"));
    CHECK(is_playlist(L"list.M3U8"));
    CHECK_FALSE(is_playlist(L"a.mp3"));
}

TEST_CASE("times are shown as a clock", "[player]") {
    CHECK(clock(3723 * kTicks) == L"1:02:03");
    CHECK(clock(65 * kTicks) == L"1:05");
    CHECK(clock(0) == L"0:00");
    CHECK(clock(-5) == L"0:00");
    CHECK(clock(kTicks - 1) == L"0:00");
}
