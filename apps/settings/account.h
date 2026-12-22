// Who is signed in, as Windows 11 shows it over its list of pages: the account's picture and name.
#pragma once
#include <windows.h>

namespace wincpp::settings {

/// Draws the picture as a circle of the box's height at its left edge and the name beside it. Without a picture
/// the circle holds the icon font's person. Both are read once, at the first call.
void draw_account(HDC dc, const RECT& box);

} // namespace wincpp::settings
