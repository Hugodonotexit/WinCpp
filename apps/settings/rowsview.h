// The right side of the settings window: the rows of a page, drawn in the current style, scrolled with the wheel,
// moved through with the arrow keys. A click or Enter/Space on a row posts kRowClicked to the parent.
#pragma once
#include <vector>

#include <windows.h>

#include "setmodel.h"

namespace wincpp::settings {

/// Posted to the parent: wParam is the row's id.
inline constexpr UINT kRowClicked = WM_APP + 20;

/// Posted to the parent while a slider row is dragged or moved with the arrow keys: wParam is the row's id,
/// lParam its new level in thousandths.
inline constexpr UINT kRowSlid = WM_APP + 21;

/// Whether a slider is being dragged right now: its row must not be replaced under the pointer.
bool sliding();

/// One per program, as a child of `parent`.
HWND create_rows_view(HWND parent);
/// Shows these rows. `keep_place` leaves the scroll position and the picked row (the same page, new values).
void set_rows(HWND view, std::vector<Row> rows, bool keep_place);

/// Picks the row of that name, as the arrow keys would, and brings it on screen.
void pick_row(HWND view, std::wstring_view name);

} // namespace wincpp::settings
