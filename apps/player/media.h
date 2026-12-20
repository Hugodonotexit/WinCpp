// The player's parts that need no Media Foundation: subtitles, playlists, the clock.
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::player {

inline constexpr std::int64_t kTicks = 10'000'000; // the player's times are in 100 ns

struct Cue {
    std::int64_t start = 0, end = 0; // ticks
    std::wstring text;
    bool operator==(const Cue&) const = default;
};
/// SubRip. Blocks without a readable time line are skipped; <i> and {\an8} tags are dropped.
std::vector<Cue> srt(std::wstring_view text);
/// The subtitle to show at `position`; empty between cues.
std::wstring_view cue_at(std::span<const Cue> cues, std::int64_t position) noexcept;

/// The entries of an .m3u list; relative ones start at the list's folder. Links are left out.
std::vector<std::filesystem::path> m3u(std::wstring_view text, const std::filesystem::path& dir);

/// Is it a file the player offers to play (by its extension)?
bool is_media(const std::filesystem::path& file);
bool is_playlist(const std::filesystem::path& file);

/// The neighbour of `current` in the playlist, wrapping around; nothing when it is not in the list.
std::optional<std::filesystem::path> neighbour(std::span<const std::filesystem::path> files, const std::filesystem::path& current, int step);

/// 3723 s -> "1:02:03", 65 s -> "1:05".
std::wstring clock(std::int64_t ticks);

inline constexpr float kRates[] = {0.5F, 0.75F, 1.0F, 1.25F, 1.5F, 2.0F};

} // namespace wincpp::player
