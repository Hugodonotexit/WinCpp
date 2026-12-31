// The file manager without Windows: the rows of a folder and their order, where a path leads up to, the pieces of
// the address bar, what may be a file's name, and the back/forward history of a window.
#pragma once
#include <wincpp/history.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/text.h>

namespace wincpp::files {

/// "This PC": the list of drives. It has no path, so it is the empty one.
inline constexpr std::wstring_view kThisPc = L"";

struct Entry {
    std::wstring name; // in "This PC": "C:\"
    bool folder = false, hidden = false;
    std::uint64_t size = 0;    // bytes; of a drive: its whole size
    std::uint64_t written = 0; // FILETIME; of a drive: its free bytes
    std::wstring detail;       // of a drive: its label and file system
    bool operator==(const Entry&) const = default;
};

enum class SortBy { name, date, type, size };
/// Folders first, whatever the order; names compare without case and with numbers by value ("2" before "10").
void sort_entries(std::vector<Entry>& entries, SortBy by, bool descending);
/// -1, 0, 1: without case, runs of digits by their value.
int compare_names(std::wstring_view a, std::wstring_view b) noexcept;
/// The rows to show: hidden ones only when asked, and only names that hold `filter` (any case) when one is typed.
std::vector<std::size_t> visible(std::span<const Entry> entries, bool show_hidden, std::wstring_view filter);

/// How a folder is shown. The settings file has them by name.
enum class View { huge, large, medium, small_icons, list, details };
inline constexpr View kViews[] = {View::huge, View::large, View::medium, View::small_icons, View::list, View::details};
std::string_view view_name(View view) noexcept;
View view_from(std::string_view name) noexcept; // details for an unknown one
/// The side of a file's picture, logical pixels.
int picture_size(View view) noexcept;
/// The next view with larger or smaller pictures, for Ctrl and the mouse wheel; the same one at an end.
View stepped(View view, bool larger) noexcept;
std::string_view sort_name(SortBy by) noexcept;
SortBy sort_from(std::string_view name) noexcept; // by name for an unknown one
/// The columns of the details: the name is always the first, the others are there or not, in their own order.
/// "date,type,size" as the settings file has it.
std::vector<SortBy> columns_from(std::string_view names);
std::string column_names(std::span<const SortBy> columns);
/// The row an arrow key leads to among `count` icons, `across` side by side: `by` is -1 or 1 for a step to the side,
/// -across or across for one up or down. It stays where it is at an edge.
std::size_t icon_step(std::size_t from, std::ptrdiff_t by, std::size_t count) noexcept;
/// A rectangle on the list, in the pixels of what it scrolls over.
struct Area {
    int left = 0, top = 0, right = 0, bottom = 0;
};
/// The rows that `box` touches, in order. The rows stand line after line, or column after column with `sideways`;
/// `place` says where one is. Only those near the box are asked for.
std::vector<std::size_t> rows_in(const Area& box, std::size_t count, bool sideways, const std::function<Area(std::size_t)>& place);
/// What is selected while a box is drawn: `before` and the rows in the box, with `turn` (Ctrl) those of the box
/// turned over instead. Both are in order.
std::vector<std::size_t> boxed(std::span<const std::size_t> before, std::span<const std::size_t> inside, bool turn);
/// The first row at or after `from` (and then from the top) whose name begins with `typed`, in any case.
std::optional<std::size_t> starts_with(std::span<const std::wstring_view> names, std::wstring_view typed, std::size_t from);

/// "txt" of "a.TXT", lower case; empty for a name without one and for ".gitignore".
std::wstring extension_of(std::wstring_view name);
/// The folder above: "C:\Users" of "C:\Users\me", "C:\" of "C:\Users", This PC of "C:\"; for a share
/// "\\server\share" of "\\server\share\dir", and This PC of the share itself. Nothing above This PC.
std::optional<std::wstring> parent_of(std::wstring_view path);
/// `folder` and `name` as one path.
std::wstring join(std::wstring_view folder, std::wstring_view name);
/// The last part, as a tab or title shows it: "me" of "C:\Users\me", "C:\" of "C:\".
std::wstring_view leaf_of(std::wstring_view path) noexcept;
/// What was typed or pasted into the address bar as a path: without quotes and spaces around it, with backslashes,
/// without a trailing one except after a drive, "c:" as "C:\". Nothing for what cannot be a full path.
std::optional<std::wstring> typed_path(std::wstring_view typed);

/// Why `name` cannot be a file's name; nothing when it can.
std::optional<Text> name_problem(std::wstring_view name);
/// `wanted`, or "wanted (2)", "wanted (3)"... : the first that does not exist. The number goes before the extension.
std::wstring free_name(std::wstring_view wanted, const std::function<bool(const std::wstring&)>& exists);

/// "1.5 MB"; empty for a folder.
std::wstring size_text(const Entry& entry);

/// Where a window has been.
/// What a tab is called: the folder's own name, a drive as "C:\\", and `this_pc` for the list of drives.
std::wstring tab_label(std::wstring_view path, std::wstring_view this_pc);
/// The tab that is active after tab `closed` of `count` is closed, counted among those that are left: the same
/// place on the strip, or the new last one.
std::size_t after_close(std::size_t active, std::size_t closed, std::size_t count) noexcept;

/// The tab under x on the strip, where each tab is `width` wide: the last one for anything further right.
std::size_t tab_at(int x, int width, std::size_t count) noexcept;
/// The active tab's new place after tab `from` was moved to place `to`: the same tab stays active.
std::size_t after_move(std::size_t active, std::size_t from, std::size_t to) noexcept;

/// The same folder under any case, with or without a backslash at its end.
bool same_folder(std::wstring_view a, std::wstring_view b) noexcept;
/// Whether a drop of these files on `folder` would leave everything where it is: all lie in it already, or it is one
/// of them.
bool drop_stays(std::span<const std::wstring> paths, std::wstring_view folder);
/// What a paste into `folder` has to ask about.
struct PasteSort {
    std::vector<std::wstring> free;  // no question: a taken name gets " - Copy" (a copy beside itself, a second one of a name)
    std::vector<std::wstring> taken; // the folder has another one of that name
    bool operator==(const PasteSort&) const = default;
};
/// `clashes`: whether the folder holds something else under the name that `path` could take the place of. Cut files
/// that lie in the folder already are in neither list.
PasteSort sort_paste(std::span<const std::wstring> paths, std::wstring_view folder, bool cut, const std::function<bool(const std::wstring& path, const std::wstring& name)>& clashes);
/// The names in `now` that were not in `before`, as far as they are in `awaited` (any case); all of them with `any`.
std::vector<std::wstring> arrivals(std::span<const Entry> before, std::span<const Entry> now, std::span<const std::wstring> awaited, bool any);
/// The way down to a folder for the tree: This PC, the drive or share, then each folder: "", "C:\\", "C:\\Users".
std::vector<std::wstring> chain(std::wstring_view path);
/// Files whose icon is their own and not their type's: programs, shortcuts, icons. `extension` as extension_of gives it.
bool own_icon(std::wstring_view extension) noexcept;

// ---- the side panel ----

/// The folders the user pinned to Quick access as they lie on disk: this line, then one full path a line.
inline constexpr std::string_view kBookmarksHead = "wincpp-bookmarks 1";
inline constexpr std::size_t kMaxBookmarks = 30;
/// Nothing for a file of another version: it is neither used nor written over.
std::optional<std::vector<std::wstring>> parse_bookmarks(std::string_view utf8);
std::string format_bookmarks(const std::vector<std::wstring>& folders);
/// False when it was there already, is no full path, or the list is full.
bool add_bookmark(std::vector<std::wstring>& folders, std::wstring_view folder);
bool remove_bookmark(std::vector<std::wstring>& folders, std::wstring_view folder);
/// A drive as the panel names it: "Data (D:)", with `unnamed` for a drive without a label.
std::wstring drive_title(std::wstring_view root, std::wstring_view label, std::wstring_view unnamed);
/// How full a drive is, 0 to 1; 0 for one whose size is not known.
double used_share(std::uint64_t total, std::uint64_t free_bytes) noexcept;

// ---- undo ----

/// One thing the file manager did to a file. `from` is where it was (empty for a new folder), `to` where it is now
/// (empty for a deleted one).
struct Done {
    /// overwrote: put in the place of another, or into a folder that was there. Taking it back would take the
    /// folder's own files along, and the old file is gone.
    enum class Kind { renamed, made, copied, moved, removed, overwrote } kind = Kind::made;
    std::wstring from, to;
    bool operator==(const Done&) const = default;
};
/// One thing to do to take a step back. rename: `path` gets the name `target`; move: `path` goes into the folder
/// `target`; remove: `path` goes to the Recycle Bin (so a copy the user has changed since is not lost).
struct Back {
    enum class Kind { rename, move, remove } kind = Kind::remove;
    std::wstring path, target;
    bool operator==(const Back&) const = default;
};
/// Whether the step can be taken back from here: a delete cannot, its files wait in the Recycle Bin, and neither can
/// a step that only overwrote.
bool can_undo(std::span<const Done> step) noexcept;
/// The way back, last thing first. Nothing for a step that cannot be undone or that names no usable path.
std::vector<Back> undo_of(std::span<const Done> step);

// ---- zip, through Windows' own tar.exe ----

/// "report" of "report.txt"; a name without an extension, and ".gitignore", stay whole.
std::wstring stem_of(std::wstring_view name);
/// What the archive of these names is called, without ".zip": one name gives its stem, several the folder's name.
std::wstring zip_stem(std::span<const std::wstring> names, std::wstring_view folder);
/// One argument of a command line, quoted the way Windows programs read it.
std::wstring quoted(std::wstring_view argument);

using History = wincpp::History<std::wstring>;

} // namespace wincpp::files
