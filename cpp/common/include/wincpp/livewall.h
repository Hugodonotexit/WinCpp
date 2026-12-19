// The video wallpaper: what wincpp-settings writes into the settings file and wincpp-desktop plays, and the
// rules of showing it that need no Windows.
//   [desktop]
//   video=C:\Videos\waves.mp4      empty or missing: the picture of Windows stays
//   video_fit=0                    1: the whole picture with bars; 0: it fills the screen and is cropped
//   video_pause=1                  stop while a full-screen window covers the screen
//   video_speed=100                percent, 25 to 200
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include <wincpp/config.h>

namespace wincpp::livewall {

struct Choice {
    std::wstring video; // empty: none
    bool fit = false;
    bool pause = true;
    int speed = 100;
    bool operator==(const Choice&) const = default;
};
inline constexpr int kSpeeds[] = {50, 75, 100, 125, 150, 200};

/// A value that cannot be read is the default one.
Choice read(const Config& config);
void write(Config& config, const Choice& choice);
/// Is it a file offered as a video wallpaper (by its extension)?
bool is_video(const std::filesystem::path& file);

struct Box {
    int x = 0, y = 0, w = 0, h = 0;
    bool operator==(const Box&) const = default;
};
/// The part of a `picture_w` x `picture_h` frame that fills `w` x `h` without stretching: the middle of it.
Box fill_crop(int picture_w, int picture_h, int w, int h) noexcept;
/// Where the whole frame goes in a `w` x `h` window, as large as fits, in the middle.
Box fit_inside(int picture_w, int picture_h, int w, int h) noexcept;
/// The size frames are decoded at: enough to cover a `w` x `h` screen, never above `limit` on the longer side,
/// both numbers even (decoders want that). Zero for a video without a size.
Box decode_size(int picture_w, int picture_h, int w, int h, int limit = 3840) noexcept;

inline constexpr std::int64_t kTicks = 10'000'000; // times are in 100 ns
inline constexpr int kMaxRate = 30;                // frames shown a second; a faster video is thinned out
/// Whether the frame of time `at` is shown, after one of time `shown`. A time that went back is a new round.
bool frame_due(std::int64_t at, std::int64_t shown) noexcept;
/// When the frame of time `at` is due, in ticks since the round began, at `speed` percent.
std::int64_t due_after(std::int64_t at, int speed) noexcept;
/// A window with these edges hides the whole screen with those.
bool covers(const Box& window, const Box& screen) noexcept;

} // namespace wincpp::livewall
