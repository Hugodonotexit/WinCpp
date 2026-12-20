// What the file manager does to files, all through the shell's own file operation: it shows Windows' progress and
// conflict dialogs, deletes into the Recycle Bin, and every step can be undone with Ctrl+Z in any Explorer window.
#pragma once
#include <functional>
#include <span>
#include <string>
#include <vector>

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
/// One file or folder a paste put into the folder.
struct Pasted {
    std::wstring from, to;
    bool moved = false;
};
/// Copies the clipboard's files into `folder`, or moves them when they were cut. `done`, when given, gets what
/// arrived there, for undo.
bool paste(HWND owner, const std::wstring& folder, std::vector<Pasted>* done = nullptr);
/// Moves one file or folder into `folder`.
bool move_into(HWND owner, const std::wstring& path, const std::wstring& folder);
void properties(HWND owner, const std::wstring& path);
/// Windows' "Open with" dialog for a file.
void open_with(HWND owner, const std::wstring& path);
/// Drags the files out of the window, to any program that takes files. Returns when the button is released.
void drag(HWND owner, std::span<const std::wstring> paths);
/// Lets files be dropped on `window`: they go to the folder `folder` names at that moment, through the shell's own
/// drop handling (copy, move with Shift, its progress and conflict dialogs). An empty folder takes no drop.
void accept_drops(HWND window, std::function<std::wstring()> folder);
void refuse_drops(HWND window);

} // namespace wincpp::files::ops
