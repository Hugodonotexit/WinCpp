// The Performance page: a column of cards (processor, memory, each disk, each network card, graphics card) and
// the last minute of the chosen one as a graph with its figures.
#pragma once
#include <windows.h>

#include "sampler.h"

namespace wincpp::taskmgr {

/// The page as a hidden child of `parent`; there is one per program.
HWND create_perf_view(HWND parent, wchar_t decimal_point);
/// Adds a second to every graph. Called also while the page is hidden, so that it opens with a full minute.
void perf_view_add(HWND view, const PerfSample& sample);

} // namespace wincpp::taskmgr
