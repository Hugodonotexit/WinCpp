// What the file manager does to files, all through the shell's own file operation: it shows Windows' progress and
// conflict dialogs, deletes into the Recycle Bin, and every step can be undone with Ctrl+Z in any Explorer window.
#pragma once
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <windows.h>
#include <unknwn.h>

#include <wincpp/ui/ui.h>

#include "newkinds.h"

namespace wincpp::files::ops {

/// Into the Recycle Bin, or for good with `permanent` (Windows asks first). False when nothing was done.
bool remove(HWND owner, std::span<const std::wstring> paths, bool permanent);
bool rename(HWND owner, const std::wstring& path, const std::wstring& new_name);
bool new_folder(HWND owner, const std::wstring& folder, const std::wstring& name);
/// Puts the files on the clipboard the way Explorer does, so either program pastes what the other copied.
bool to_clipboard(std::span<const std::wstring> paths, bool cut);
/// Whether the clipboard holds files.
bool can_paste();
/// The files on the clipboard that were cut, here or in Explorer, and wait to be pasted. Nothing at all while another
/// program holds the clipboard: ask again.
std::optional<std::vector<std::wstring>> cut_files();
/// Takes cut files off the clipboard: they stay where they are.
void forget_cut();
/// One file or folder a paste put into the folder. `over`: in the place of another, or into a folder of that name.
struct Pasted {
    std::wstring from, to;
    bool moved = false, over = false;
};
/// Copies the clipboard's files into `folder`, or moves them when they were cut. Where the folder has another file of
/// a name it asks: rename the new one, overwrite, or skip. `done`, when given, gets what arrived there, for undo.
bool paste(HWND owner, const std::wstring& folder, std::vector<Pasted>* done = nullptr);
/// Moves one file or folder into `folder`.
bool move_into(HWND owner, const std::wstring& path, const std::wstring& folder);
void properties(HWND owner, const std::wstring& path);
/// What the "New" menu offers: a folder, a shortcut, a text file, then what the programs on this PC registered.
std::vector<NewKind> new_kinds();
/// Its lines; the first of `kinds` gets the id `first`.
std::vector<ui::MenuLine> new_lines(std::span<const NewKind> kinds, UINT first);
/// Asks for a name, starting from a free one, and makes it in `folder`. The value is its path. For a shortcut
/// Windows' own assistant opens instead, which asks for everything: nothing is known of it here.
/// `ask` false: under that free name at once, for a caller that lets the user name it where it stands.
std::optional<std::wstring> make_new(HWND owner, const std::wstring& folder, const NewKind& kind, bool ask = true);
/// While this lives, the threads on which the shell copies and moves dropped files keep the program alive: at its end
/// it waits for them. Without it, closing the window would cut a copy off.
class LetFinish {
  public:
    LetFinish();
    ~LetFinish();
    LetFinish(const LetFinish&) = delete;
    LetFinish& operator=(const LetFinish&) = delete;

  private:
    LONG count_ = 0;
    IUnknown* ours_ = nullptr;
};
/// Windows Terminal in the folder, or the command prompt where there is none.
void open_terminal(HWND owner, const std::wstring& folder);
/// Windows' own menu for the files, with everything other programs added to it, at a screen position; all of
/// `paths` lie in one folder. True when a command of it was run.
bool shell_menu(HWND owner, std::span<const std::wstring> paths, POINT at);
/// Windows' menu for the empty space of a folder: its New menu with every kind of file, and what programs added.
bool folder_menu(HWND owner, const std::wstring& folder, POINT at);
/// Windows' "Open with" dialog for a file.
/// A list of the programs Windows knows for the file's kind, at the pointer; the last line lets the user pick any
/// program in a file-manager window of ours (`wincpp-files --pick`). Not Windows' "Open with" dialog.
void open_with(HWND owner, const std::wstring& path);
/// The option of wincpp-files that makes its window a picker: `--pick "<file>"`, into which it writes the path of the
/// program the user opened, as UTF-8.
inline constexpr std::wstring_view kPickOption = L"--pick ";
/// Drags the files out of the window, to any program that takes files. Returns when the button is released.
void drag(HWND owner, std::span<const std::wstring> paths);
/// Where files may be dropped in a window. The points are on the screen.
struct DropSite {
    /// The folder under the pointer, asked again as it moves: the place to show a mark too. Empty: no drop there.
    /// kBinTarget stands for the Recycle Bin.
    std::function<std::wstring(POINT)> folder;
    /// The pointer is gone, or the files were dropped: any mark goes.
    std::function<void()> left;
    /// Files were let go; what the shell does with them comes after. `stays`: they are in that folder already (or it
    /// is one of them), so the shell is not asked and nothing is moved. `paths` is empty for what are no files yet.
    std::function<void(std::span<const std::wstring> paths, const std::wstring& folder, POINT at, bool stays)> dropped;
};
inline constexpr std::wstring_view kBinTarget = L"::{645FF040-5081-101B-9F08-00AA002F954E}";
/// Lets files be dropped on `window`: they go to the folder the site names, through the shell's own drop handling
/// (copy, move with Shift, a menu for the right button, its progress and conflict dialogs).
void accept_drops(HWND window, DropSite site);
void refuse_drops(HWND window);

} // namespace wincpp::files::ops
