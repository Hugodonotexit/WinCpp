// The desktop's logic without Windows: which files show, where their icons stand and how that is remembered, which
// one is under the mouse or next for an arrow key, which part of the wallpaper fills a screen, and when the desktop
// may take the place of Explorer.
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::desktop {

struct Icon {
    std::wstring path;  // the file or folder
    std::wstring label; // its name as shown
    std::uint64_t size = 0;    // bytes; 0 for a folder
    std::uint64_t changed = 0; // when it was last written, as Windows counts time
    bool folder = false;
    bool operator==(const Icon&) const = default;
};

/// The name under an icon: a shortcut shows without ".lnk" / ".url" / ".pif", everything else as it is named.
std::wstring label_of(std::wstring_view file_name);
/// Whether the file is a shortcut, which shows the small arrow on its icon.
bool is_shortcut(std::wstring_view file_name);
/// The user's own desktop and the one shared by all users, as one desktop in name order (without case, numbers by
/// value). A name on both shows twice, as Explorer shows it.
std::vector<Icon> merge(std::vector<Icon> own, std::vector<Icon> shared);

/// What the desktop's View and Sort menus set. It is kept in a file of its own beside the places.
enum class IconSize { little, medium, big }; // "small" is a word of the Windows headers
enum class Sort { name, size, type, date };
struct View {
    IconSize size = IconSize::medium;
    Sort sort = Sort::name;
    bool icons = true; // off: the desktop shows its wallpaper only
    bool operator==(const View&) const = default;
};
inline constexpr std::string_view kViewHead = "wincpp-desktop-view 1\n";
/// The file: the head, then "size small|medium|large", "sort name|size|type|date", "icons on|off".
std::string format_view(const View& view);
/// Nothing for a file of another version. A line that says nothing known leaves that setting as it starts.
std::optional<View> parse_view(std::string_view bytes);
/// The picture's edge and the cell around it, at 96 dots per inch.
struct Measures {
    int icon = 48, cell_w = 96, cell_h = 108;
};
Measures measures(IconSize size) noexcept;
/// Puts icons that merge() ordered by name into the chosen order: by size the smallest first, by type folders
/// first and then by extension, by date the newest first. Equal ones stay in name order.
void sort(std::vector<Icon>& icons, Sort by);

/// Icons stand in the cells of a grid: columns from the left, rows from the top.
struct Grid {
    int cell_w = 1, cell_h = 1, margin = 0;
    int rows = 1, columns = 1;
};
Grid grid(int width, int height, int cell_w, int cell_h, int margin) noexcept;
struct Cell {
    int column = 0, row = 0;
    bool operator==(const Cell&) const = default;
    auto operator<=>(const Cell&) const = default;
};
struct Spot {
    int x = 0, y = 0; // the cell's top left corner
    bool operator==(const Spot&) const = default;
};
Spot spot_of(const Grid& grid, Cell cell) noexcept;
/// The cell at a point; nothing for the margin and for what lies past the last row or column.
std::optional<Cell> cell_at(const Grid& grid, int x, int y) noexcept;

/// Every screen has a grid of its own; screen 0 is the main one. A place is a cell of one of them.
struct Place {
    int screen = 0;
    Cell cell;
    bool operator==(const Place&) const = default;
    auto operator<=>(const Place&) const = default;
};
/// Where the user put icons, by the file's path with A to Z in lower case (place_key).
using Places = std::map<std::wstring, Place>;
std::wstring place_key(std::wstring_view path);
/// The places are kept for each arrangement of screens by itself: what was laid out on two screens, or in the
/// small preview window, says nothing about one big screen. The key names the grids: "26x12 20x9".
using Layouts = std::map<std::string, Places>;
std::string layout_key(std::span<const Grid> grids);

inline constexpr std::string_view kPlacesHead = "wincpp-desktop-places 1\n";
inline constexpr std::size_t kMaxPlaces = 2000, kMaxLayouts = 16;
/// The file: the head, then for each arrangement a line "screens <key>" and a line "<screen> <column> <row><tab><path>"
/// for each icon.
std::string format_places(const Layouts& layouts);
/// Nothing for a file of another version. Lines that are no place are dropped: those icons then stand in order.
std::optional<Layouts> parse_places(std::string_view bytes);
/// Room for one more arrangement: while there are more than kMaxLayouts, one that is not `keep` goes.
void trim_layouts(Layouts& layouts, const std::string& keep);

/// The place of each icon: its remembered one while that screen is there, the cell lies inside its grid and no icon
/// before it took it; the others fill the free cells of the main screen column by column, and go on to the right
/// when it is full, never onto another icon. Without a grid nothing is placed.
std::vector<Place> arrange(const std::vector<Icon>& icons, const Places& places, std::span<const Grid> grids);
/// The icon on a place, -1 for none.
int icon_on(const std::vector<Place>& where, Place place) noexcept;
/// The places to remember after icon `moved` was dropped on `to`: every icon keeps the place it has now, the moved
/// one gets the new one, and an icon that stood there takes the moved one's old place.
Places after_drop(const std::vector<Icon>& icons, const std::vector<Place>& where, std::size_t moved, Place to);

/// The places to remember after files arrived where the user let them go: the icons `arrived` stand from `at` on, down
/// the column and then in the next ones, on cells nobody has; every other icon keeps the place `stood` has for it.
Places after_arrival(const std::vector<Icon>& icons, const Places& stood, std::span<const std::size_t> arrived, Place at, std::span<const Grid> grids);
/// A file got another path: its icon keeps its place, in every arrangement of screens.
void rename_place(Layouts& layouts, std::wstring_view from, std::wstring_view to);

enum class Move { up, down, left, right, first, last };
/// Where an arrow key takes the selection: the nearest icon in that direction on the selected icon's screen. Up and
/// down stay in the column; left and right go to the nearest column that has an icon, to the icon nearest in row.
/// With nothing selected (-1) every key goes to the icon nearest the top left of `screen`, the one the keys were
/// typed on. -1 when that screen has no icon; a key that has nowhere to go leaves the selection where it is.
int moved(const std::vector<Place>& where, int selected, Move move, int screen) noexcept;

/// The wallpaper "filled": scaled to `w` x `h`, of which the window shows the part that starts at `x`, `y`. The
/// picture keeps its shape and leaves no bare edge; what does not fit is cut in equal parts from both sides.
struct Cover {
    int w = 0, h = 0, x = 0, y = 0;
    bool operator==(const Cover&) const = default;
};
Cover cover(int picture_w, int picture_h, int width, int height) noexcept;

// ---- in place of Explorer (wincpp-shell) ----

/// What wincpp-shell does next after sign-in. Explorer is ended only once the WinCpp taskbar stands in place of the
/// Windows one and the WinCpp desktop covers the screen: without them the user would have nothing to reach a
/// program with.
enum class ShellStep { wait, take_over, give_up };
/// `seconds` since the start. After half a minute without both, Explorer stays the shell.
ShellStep shell_step(bool taskbar_up, bool desktop_up, int seconds) noexcept;
/// The guard's question, asked every two seconds: must Explorer be started? Yes when Explorer is not the shell and
/// our taskbar or desktop has been missing for `missing_checks` looks in a row (one that restarts is not missing).
bool must_restore(bool explorer_is_shell, int missing_checks) noexcept;
inline constexpr int kShellWaitSeconds = 30, kMissingChecks = 3;
/// wincpp-shell runs twice, each copy watching the other: "--guard <process id>" is the second one's command line.
/// The id; nothing for anything else.
std::optional<unsigned long> guarded_process(std::wstring_view arguments) noexcept;

// ---- as the shell Windows starts at sign-in ----

/// The program a Winlogon "Shell" value starts: without quotes and options, and only the first where commas
/// separate several. A path with spaces need not be quoted there: it then ends with its ".exe".
std::wstring shell_program(std::wstring_view value);
/// Whether this start of the shell is the one of a sign-in, where the programs Explorer would start are still to be
/// started: Windows starts its shell from userinit.exe, which is gone a moment later, and after a crash from
/// winlogon.exe. `marked`: an earlier start in this session has been there. `parent`: the exe name of the process
/// that started this one, nothing when it runs no more.
bool signin_start(bool marked, std::optional<std::wstring_view> parent) noexcept;
/// Task Manager's switch for a startup program, as it lies under "StartupApproved": off when the first byte is odd
/// (03, 07); on for 02, 06 and where there is no value.
bool startup_off(std::span<const std::uint8_t> approved) noexcept;
struct StartEntry {
    std::wstring name;    // the registry value's name, or the file's name in a Startup folder
    std::wstring command; // the command line, or the file's whole path
    bool operator==(const StartEntry&) const = default;
};
/// The entries of one list that are to be started: not those whose name (any case) is in `off`, none without a
/// command, and no command (any case) twice, also not across lists: `seen` carries them from call to call. The same
/// program stands in the 64-bit and the 32-bit list at times.
std::vector<StartEntry> startup_wanted(std::vector<StartEntry> entries, std::span<const std::wstring> off, std::vector<std::wstring>& seen);
/// The shell starts a taskbar or desktop of ours that went away again, this often between two calm stretches;
/// after that the session goes to Explorer.
inline constexpr int kShellRestarts = 5;
bool may_restart(int restarts) noexcept;

} // namespace wincpp::desktop
