// What the card, the notification centre and main share.
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include <windows.h>

#include <wincpp/ui/ui.h>

namespace wincpp::notify {

/// %LOCALAPPDATA%\WinCpp\notifications.tsv; nothing when the folder is unknown.
std::optional<std::filesystem::path> history_file();
/// The file whose presence means "do not disturb".
std::optional<std::filesystem::path> quiet_flag();
bool quiet();

/// Local time as "2026-12-14 10:11"; `days_back` 1 is the same moment yesterday.
std::wstring stamp(int days_back = 0);
/// The same for a time in UTC.
std::wstring stamp_of(const FILETIME& at);

void open_target(HWND owner, const std::wstring& target);
/// Windows' "animation effects" setting.
bool motion();
/// The colour of a card on the window background.
ui::Colour card_colour();
bool inside(const RECT& r, POINT at) noexcept;
/// Asks for WM_MOUSELEAVE once the pointer is gone.
void track_leave(HWND h);
/// Several lines of text, broken at words, cut with an ellipsis; in the font selected into `dc`.
void paragraph(HDC dc, std::wstring_view s, RECT r, ui::Colour colour);

/// What show_card returns after a click on a card for another program: that program is told of it by who started us.
inline constexpr int kClicked = 10;
/// Shows the card in the screen corner and returns when it has gone. `app`: whose it is; empty for WinCpp's own.
int show_card(const std::wstring& title, const std::wstring& body, const std::optional<std::wstring>& open, const std::wstring& app = {});
/// The notifications Windows keeps of all other programs, as lines of the history file, oldest first; those from before
/// "clear all" are left out. Empty when Windows' list cannot be read.
std::wstring other_programs();
/// Leaves out of other_programs what is there now. Windows' own list stays as it is.
void forget_other_programs();
/// The name a program's file gives itself, or else the file's name.
std::wstring program_name(const std::wstring& path);
/// The window with the history.
int show_centre();

} // namespace wincpp::notify
