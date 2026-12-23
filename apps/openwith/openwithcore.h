// What the picker decides without Windows: what it was asked to open, which links it lets go without a word, and
// what stands in the registry when a program is to open a kind of file from now on.
#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace wincpp::openwith {

/// The one argument: what Windows put in the place of "%1", with its quotes and the spaces around it taken off.
std::wstring argument(std::wstring_view line);
/// "scheme:rest", and not a drive ("C:\...").
bool is_link(std::wstring_view what) noexcept;
/// A link of Xbox Game Bar. Windows and games call it whether the app is there or not; without the app nobody
/// can answer it, and asking the person for a program helps nobody.
bool dead_link(std::wstring_view what) noexcept;
/// ".ext" of the file, as it is written; nothing for a name without one, or one the registry could not hold.
std::optional<std::wstring> extension_of(std::wstring_view path);

/// The class under which our choice for a kind of file is kept: "WinCpp.open.ext".
std::wstring class_of(std::wstring_view extension);
std::wstring command_of(std::wstring_view program);
/// Whether a program can be started as `"program" "file"`: an exe with its whole path, and no Store app, whose
/// folder nobody may start a program from.
bool startable(std::wstring_view program) noexcept;

} // namespace wincpp::openwith
