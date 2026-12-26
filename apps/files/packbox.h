// The window that shows how far an archive is while it is packed or unpacked, with a button that stops it. One at a time.
#pragma once
#include <memory>
#include <string>

#include <windows.h>

#include "zipfile.h"

namespace wincpp::files::packbox {

/// Shows it when the work takes longer than a moment. `heading` says what is being done.
void open(std::wstring heading, std::shared_ptr<zip::Progress> progress);
/// Shows it now: the window it was started from is closing.
void show_now();
/// The work ended. True when the user was looking at it.
bool close();

} // namespace wincpp::files::packbox
