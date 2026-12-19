// The index server of one NTFS drive: reads every file name once (or loads the saved index), follows the drive's
// change journal, and answers searches over the pipe. Needs administrator rights for the volume handle.
#pragma once
#include <string_view>

namespace wincpp::search {

/// Runs until the pipe breaks or the process is ended. Returns the exit code.
int serve(wchar_t drive, std::wstring_view allow_sid);

/// The same for every fixed NTFS drive at once, each on its own pipe; this is what the installed task runs.
/// Returns when all of them have ended.
int serve_all(std::wstring_view allow_sid);

} // namespace wincpp::search
