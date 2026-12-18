// The notification history as text: one line per notification, tab-separated (time, title, text, what to open).
// No Windows calls here, so the tests cover all of it.
#pragma once
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::notify {

struct Request {
    std::wstring text;
    std::optional<std::wstring> open; // a file or link for the Open button
    bool operator==(const Request&) const = default;
};
/// The arguments after the title: the words of the text, then an optional `--open <target>`.
Request split_open(std::span<const std::wstring> args);

/// One history line with its line end; tabs and line ends inside the texts become spaces.
std::wstring line(std::wstring_view time, std::wstring_view title, std::wstring_view text, std::wstring_view open);

struct Entry {
    bool day = false; // a day heading: only `title` is used
    std::wstring time, title, text, open;
    bool operator==(const Entry&) const = default;
};

/// "2026-12-14" -> the text for today, the text for yesterday, or 14.12.2026.
std::wstring date_label(std::wstring_view date, std::wstring_view today, std::wstring_view yesterday, std::wstring_view today_text, std::wstring_view yesterday_text);

inline constexpr std::size_t kShown = 300;
/// The newest `kShown` lines of the history, newest first, a day heading before each day.
std::vector<Entry> entries(std::wstring_view all, std::wstring_view today, std::wstring_view yesterday, std::wstring_view today_text, std::wstring_view yesterday_text);

} // namespace wincpp::notify
