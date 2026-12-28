// The start of the settings window: a grid of tiles, one per page, that rise into place when it opens. A click or
// Enter/Space on a tile posts kTilePicked to the parent.
#pragma once
#include <string>
#include <vector>

#include <windows.h>

namespace wincpp::settings {

/// Posted to the parent: wParam is the id of the tile or the fact.
inline constexpr UINT kTilePicked = WM_APP + 22;

struct Tile {
    std::wstring glyph, title, hint; // the glyph is from Segoe MDL2 Assets
    unsigned id = 0;
};

/// One per program, as a hidden child of `parent`.
HWND create_home_view(HWND parent);
/// The heading and the tiles; also after the language changed.
void set_tiles(HWND view, std::wstring heading, std::vector<Tile> tiles);
/// The strip over the tiles: `title` is what it is about, `hint` what is known. Shown where there is room for it.
void set_facts(HWND view, std::vector<Tile> facts);
/// Shows the grid, with its opening motion, or hides it.
void show_home(HWND view, bool on);

} // namespace wincpp::settings
