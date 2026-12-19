// The texts the mods' widgets show on the taskbar. The search card, which runs the mods, writes them to one small
// file and tells the bars; a bar reads the file. Two programs share this format, so it lives here with its version.
#pragma once
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::barwidgets {

inline constexpr std::string_view kHead = "wincpp-bar-widgets 1\n";
inline constexpr std::size_t kMaxWidgets = 8, kMaxText = 60; // bytes of UTF-8 per widget
/// The registered window message a bar is posted when the file changed.
inline constexpr wchar_t kMessage[] = L"WinCppBarWidgetsChanged";
/// The file's name in %LOCALAPPDATA%\WinCpp.
inline constexpr wchar_t kFile[] = L"bar-widgets.txt";

/// One line per widget. Texts are cut to kMaxText, line breaks in them become spaces, empty ones are left out.
std::string format(std::span<const std::string> texts);
/// Nothing for a file of another version: the bar then shows no widgets instead of guessing. Lines past the limits
/// are dropped: the file can be written by anything that runs as the user.
std::optional<std::vector<std::string>> parse(std::string_view bytes);

} // namespace wincpp::barwidgets
