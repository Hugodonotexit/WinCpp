#include <catch2/catch_test_macros.hpp>

#include <wincpp/livewall.h>

using namespace wincpp;
using namespace wincpp::livewall;

TEST_CASE("video wallpaper: the choice survives the settings file", "[livewall]") {
    Config config;
    CHECK(read(config) == Choice{});
    const Choice choice{L"C:\\Videos\\\x432 = b.mp4", true, false, 150};
    write(config, choice);
    const auto again = Config::parse(config.serialize(), L"test");
    REQUIRE(again);
    CHECK(read(again.value()) == choice);
    config.set("desktop", "video_speed", "900");
    CHECK(read(config).speed == 200);
    config.set("desktop", "video_speed", "fast");
    CHECK(read(config).speed == 100);
    config.set("desktop", "video_pause", "");
    CHECK(read(config).pause); // only a clear "0" turns it off
}

TEST_CASE("video wallpaper: a video is known by its extension", "[livewall]") {
    CHECK(is_video(L"C:\\a\\waves.MP4"));
    CHECK(is_video(L"clip.webm"));
    CHECK(!is_video(L"picture.jpg"));
    CHECK(!is_video(L"mp4"));
}

TEST_CASE("video wallpaper: filling keeps the middle, fitting keeps everything", "[livewall]") {
    CHECK(fill_crop(400, 100, 16, 9) == Box{111, 0, 177, 100});   // wider than the screen: the sides go
    CHECK(fill_crop(100, 400, 100, 100) == Box{0, 150, 100, 100}); // taller: top and bottom go
    CHECK(fill_crop(1920, 1080, 2560, 1440) == Box{0, 0, 1920, 1080});
    CHECK(fill_crop(0, 100, 10, 10) == Box{});
    CHECK(fit_inside(1920, 1080, 1000, 1000) == Box{0, 219, 1000, 562});
    CHECK(fit_inside(100, 400, 200, 200) == Box{75, 0, 50, 200});
    CHECK(fit_inside(100, 100, 0, 10) == Box{});
}

TEST_CASE("video wallpaper: frames are decoded just large enough for the screen", "[livewall]") {
    CHECK(decode_size(3840, 2160, 1920, 1080) == Box{0, 0, 1920, 1080});
    CHECK(decode_size(1280, 720, 2560, 1440) == Box{0, 0, 2560, 1440});
    CHECK(decode_size(1000, 1000, 1920, 1080) == Box{0, 0, 1920, 1920}); // covers: the wider need decides
    CHECK(decode_size(1920, 1080, 7680, 4320) == Box{0, 0, 3840, 2160}); // the limit
    CHECK(decode_size(1001, 563, 1001, 563) == Box{0, 0, 1000, 562});    // even numbers
    CHECK(decode_size(0, 0, 1920, 1080) == Box{});
}

TEST_CASE("video wallpaper: at most thirty frames a second, at the chosen speed", "[livewall]") {
    CHECK(frame_due(kTicks / 30, 0));
    CHECK(!frame_due(kTicks / 60, 0));  // a 60 Hz video: every second frame
    CHECK(frame_due(0, 5 * kTicks));    // the video began again
    CHECK(due_after(kTicks, 100) == kTicks);
    CHECK(due_after(kTicks, 200) == kTicks / 2);
    CHECK(due_after(kTicks, 50) == 2 * kTicks);
    CHECK(due_after(kTicks, 0) == 4 * kTicks); // an impossible speed is the slowest allowed
    CHECK(due_after(-5, 100) == 0);
}

TEST_CASE("video wallpaper: a window that hides the whole screen stops the video", "[livewall]") {
    const Box screen{0, 0, 2560, 1440};
    CHECK(covers({0, 0, 2560, 1440}, screen));
    CHECK(covers({-8, -8, 2576, 1456}, screen)); // a maximized window's frame hangs over
    CHECK(!covers({0, 0, 2560, 1400}, screen));
    CHECK(!covers({2560, 0, 1920, 1080}, screen)); // on the next screen
    CHECK(!covers({0, 0, 10, 10}, Box{}));
}
