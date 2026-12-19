// What the file manager does to files, all through the shell's own file operation: it shows Windows' progress and
// conflict dialogs, deletes into the Recycle Bin, and every step can be undone with Ctrl+Z in any Explorer window.
#pragma once
#include <span>
#include <string>

#include <windows.h>

namespace wincpp::files::ops {

/// Into the Recycle Bin, or for good with `permanent` (Windows asks first). False when nothing was done.
bool remove(HWND owner, std::span<const std::wstring> paths, bool permanent);
bool rename(HWND owner, const std::wstring& path, const std::wstring& new_name);
bool new_folder(HWND owner, const std::wstring& folder, const std::wstring& name);
/// Puts the files on the clipboard the way Explorer does, so either program pastes what the other copied.
bool to_clipboard(std::span<const std::wstring> paths, bool cut);
/// Whether the clipboard holds files.
bool can_paste();
/// Copies the clipboard's files into `folder`, or moves them when they were cut.
bool paste(HWND owner, const std::wstring& folder);
void properties(HWND owner, const std::wstring& path);

} // namespace wincpp::files::ops
