// The taskbar without Windows: which windows get a button, how wide the buttons are, which one the pointer is on,
// and the note of how the Windows taskbar was before ours took its place.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::taskbar {

/// What Windows says about a top-level window.
struct WindowFacts {
    bool visible = false;
    bool owned = false;       // has an owner window: a dialog of another window
    bool tool_window = false; // WS_EX_TOOLWINDOW
    bool app_window = false;  // WS_EX_APPWINDOW
    bool no_activate = false; // WS_EX_NOACTIVATE
    bool cloaked = false;     // on another virtual desktop, or a suspended Store app's frame
    bool has_title = false;
    std::wstring class_name;
};
/// The rule Windows' own taskbar and Alt+Tab follow: visible, not hidden away, and either marked as an app window or
/// an unowned window that is no tool window. Never the shell's own windows or ours.
bool has_button(const WindowFacts& w);

struct Layout {
    int start = 0;   // width of the start button
    int clock = 0;   // width of the clock
    int button = 0;  // width of one window button
    int shown = 0;   // how many window buttons fit
    int first = 0;   // x of the first window button
    int start_at = 0; // x of the start button
};
/// The same buttons standing in the middle of the bar, the start button before them, as Windows 11 has them;
/// never over the clock.
Layout centred(Layout layout, int width, int gap) noexcept;
/// `width` of the bar, `count` windows, all in pixels: buttons are `max_button` wide while they fit and shrink to
/// `min_button`; what still does not fit is left out (the last ones).
Layout lay_out(int width, int count, int start, int clock, int gap, int min_button, int max_button) noexcept;

enum class Part { none, start, window, clock };
struct Hit {
    Part part = Part::none;
    int window = 0;
    bool operator==(const Hit&) const = default;
};
Hit hit(const Layout& layout, int width, int gap, int x) noexcept;

/// How the Windows taskbar was before ours hid it. Written before the change, deleted after the way back: while the
/// file exists, the Windows taskbar is ours to put back.
struct Saved {
    bool autohide = false; // it was set to hide itself already
    bool operator==(const Saved&) const = default;
};
inline constexpr std::string_view kSavedHead = "wincpp-taskbar-state 1";
std::string format_saved(const Saved& saved);
/// Nothing for another version or a damaged note: then the default (always shown) is put back.
std::optional<Saved> parse_saved(std::string_view text);

// ---- full screen, and the Windows key ----

struct Box {
    long left = 0, top = 0, right = 0, bottom = 0;
};
/// A window that covers its whole screen (a film, a game): the bar hides while it is in front. A maximized window
/// does not: it ends where the bar begins.
bool fills(const Box& window, const Box& screen) noexcept;
/// How much of the screen's lower edge maximized windows leave free, in pixels of the screen: a bar's whole height,
/// or a hair under a dock, which floats over them. Never nothing: a maximized window that covers the whole screen can
/// be handed to the display by itself, past the desktop, and with some graphics drivers the mouse pointer stands
/// still then.
constexpr int kept_free(bool dock, int bar_height) noexcept {
    return dock ? 2 : bar_height;
}
/// A desktop covers its screen and is no film: Explorer's (Progman, WorkerW) and ours, whose windows on the
/// other screens have a class name of their own that begins like the main one's.
bool desktop_class(std::wstring_view name) noexcept;

/// A mark of some bytes: two pictures with the same mark are taken for the same picture. For telling whether the
/// screen behind a bar changed without keeping a copy of it. 0 for no bytes.
std::uint64_t mark_of(const std::uint8_t* bytes, std::size_t count) noexcept;

/// Win+R and Win+I belong to Explorer; as the taskbar we answer them ourselves. The keyboard hook asks this for
/// every key. It must stay tiny: all typing of the session passes through it.
enum class KeyAction { none, run, settings, start, snip, files, clip, desktop, minimize_all, restore_all, others_down, notices, number, number_new };
struct KeyState {
    bool win = false;  // a Windows key is down
    bool used = false; // it was used for one of ours: its release must not open Start
    bool alone = false; // no other key went down since: its release opens our Start menu in place of Windows'
    unsigned held = 0; // the letter that is down, so that holding it acts once
};
struct KeyResult {
    KeyAction action = KeyAction::none;
    bool swallow = false;  // the key goes no further
    bool mask_win = false; // send a key that means nothing before this Windows key release
    unsigned number = 0;   // of KeyAction::number and number_new: which button of the bar, the first is 0
    bool operator==(const KeyResult&) const = default;
};
/// The keys that act on windows and that nobody answers without Explorer's taskbar.
struct ShellKeys {
    bool numbers = false; // Win+1 to Win+9: the button of that place, with Shift another window of its program
    bool windows = false; // Win+D, Win+M, Win+Shift+M, Win+Home, and Win+S and Win+Q, which open the search of the Start menu
    bool notices = false; // Win+N: the list of notifications
};
/// `other_modifiers`: Ctrl, Shift or Alt is down (Win+Shift+R is not ours). `can_run`, `can_settings`: our program
/// for it is installed; without it the key is Windows' as before. A Windows key pressed and released by itself
/// opens our Start menu (KeyAction::start) and is masked, so that Windows' own stays shut. `shift_alone`: of the
/// three only Shift is down; Win+Shift+S is the screen snip, which Explorer answers while it is the shell.
KeyResult on_key(KeyState& state, unsigned vk, bool down, bool other_modifiers, bool can_run, bool can_settings, bool shift_alone = false,
    bool can_files = false, bool can_clip = false, ShellKeys shell = {}) noexcept; // Win+E: our file manager, Win+V: our clipboard list, when installed

// ---- pinned programs ----

/// The user's pins as they lie on disk: this line, then one full path of a program a line, in the bar's order.
inline constexpr std::string_view kPinsHead = "wincpp-pins 1";
inline constexpr std::size_t kMaxPins = 40;
/// Nothing for a file of another version: it is neither used nor written over.
std::optional<std::vector<std::wstring>> parse_pins(std::string_view utf8);
std::string format_pins(const std::vector<std::wstring>& pins);
/// A program can be pinned by its exe: a full path on a drive ending in ".exe". Not the host that shows every Store
/// app's window: a pin of it would stand for all of them.
bool can_pin(std::wstring_view exe);
bool same_program(std::wstring_view a, std::wstring_view b) noexcept;
/// False when it was there already, cannot be pinned, or the bar is full.
bool pin(std::vector<std::wstring>& pins, std::wstring_view exe);
/// Takes the pin at `from` out and puts it where the one at `to` stands; those between move up by one. False, and
/// nothing changed, when either is no pin or both are the same.
bool move_pin(std::vector<std::wstring>& pins, std::size_t from, std::size_t to);
bool unpin(std::vector<std::wstring>& pins, std::wstring_view exe);
/// The bar of a user who has not pinned anything yet: our programs that stand for Windows' own, then what was
/// pinned to the Windows taskbar. Explorer is left out when a program of ours is there to stand for it.
std::vector<std::wstring> first_pins(const std::vector<std::wstring>& ours, const std::vector<std::wstring>& windows);

/// One button of the bar: a program that runs, with its first window and its further ones (and the pin it belongs
/// to, if any), or a pin whose program does not run.
struct Item {
    int pin = -1, window = -1;
    std::vector<int> others; // the program's windows after the first, in their order
    bool operator==(const Item&) const = default;
};
/// Pins first, in their order: each stands for all windows of its program while it runs, as itself otherwise. Then
/// the programs that are not pinned, by their first window, each with all its windows. `window_programs` holds each
/// window's exe; a window whose exe is unknown (empty) has a button of its own.
std::vector<Item> arrange(const std::vector<std::wstring>& pins, const std::vector<std::wstring>& window_programs);

// ---- the notification area ----
// Programs hand their icons to the window of class "Shell_TrayWnd" with WM_COPYDATA. The bytes come from any
// program of the session, so they are read as untrusted input: fixed offsets, checked lengths, capped counts.

struct TrayIcon {
    std::uint32_t window = 0, id = 0; // the owner's window (handles fit 32 bits) and its own number for the icon
    std::uint32_t callback = 0;       // the message the owner wants for mouse events
    std::uint32_t icon = 0;           // the owner's icon handle
    std::uint32_t version = 0;        // 4: the owner wants the newer shape of mouse messages
    bool hidden = false;
    std::wstring tip;
    bool operator==(const TrayIcon&) const = default;
};
enum class TrayOp { add, modify, remove, set_version };
struct TrayMessage {
    TrayOp op = TrayOp::add;
    bool has_callback = false, has_icon = false, has_tip = false, has_state = false;
    TrayIcon icon;
    bool has_balloon = false; // a notification to show; without a text the program takes its last one back
    std::wstring balloon_title, balloon_text;
};
/// One argument of a command line, quoted so that a C program reads it back as it is, whatever is in it.
std::wstring quoted(std::wstring_view argument);
inline constexpr std::size_t kMaxTrayIcons = 64, kTrayBytes = 8 + 152 + 256; // signature, message, and the icon data up to its state
/// Nothing for bytes that are no tray message.
std::optional<TrayMessage> parse_tray(std::string_view bytes);
/// False when the message changed nothing that shows (an unknown icon, a full area).
bool apply_tray(std::vector<TrayIcon>& icons, const TrayMessage& message);

struct TrayClick {
    std::uint32_t message = 0;
    std::uint64_t wparam = 0, lparam = 0;
    bool operator==(const TrayClick&) const = default;
};
/// What the owner is sent for a mouse message at screen position x, y: the old shape (its id, the mouse message)
/// or, for version 4, the position and the message with the id.
TrayClick tray_click(const TrayIcon& icon, std::uint32_t mouse_message, int x, int y) noexcept;

/// The right side of the bar, from its left edge: the texts of extensions (`widgets`: how wide each is), tray icons, the input language (`input` wide; 0 for none), then
/// network, volume, battery, then the clock.
enum class Side { none, tray, network, volume, battery, clock, input, widget };
struct SideHit {
    Side side = Side::none;
    int tray = 0; // which icon, or which widget
    bool operator==(const SideHit&) const = default;
};
int side_width(int tray_icons, bool battery, int icon, int status, int battery_width, int clock, int input = 0, std::span<const int> widgets = {}) noexcept;
SideHit side_hit(int x, int tray_icons, bool battery, int icon, int status, int battery_width, int clock, int input = 0, std::span<const int> widgets = {}) noexcept;

/// The two short lines that stand for what the keyboard types: the language as Windows abbreviates it ("ENG"), and
/// under it the country ("US"), which tells two layouts of one language apart. For Chinese, Japanese and Korean
/// the second line says instead whether the input method writes that script now or Latin letters.
struct InputLabel {
    std::wstring top, bottom;
    bool operator==(const InputLabel&) const = default;
};
/// `language`: three letters in any case; `primary`: the language's number without its country (4 Chinese,
/// 0x11 Japanese, 0x12 Korean).
InputLabel input_label(std::wstring_view language, std::wstring_view country, unsigned primary, bool native);

// ---- the Start menu ----

struct Program {
    std::wstring name; // as shown
    std::wstring path; // the shortcut
    bool operator==(const Program&) const = default;
};
/// What a Start-menu shortcut is called: its file name without ".lnk", ".url" or ".appref-ms".
std::wstring program_name(std::wstring_view file_name);
/// Whether a shortcut belongs in the list. Uninstallers, read-me files, help and links to web sites fill the Start
/// menu folders and are never what somebody opens the menu for.
bool start_worthy(std::wstring_view file_name);
/// The user's own programs and those of all users as one list by name (without case); of two with one name the
/// user's own stays.
std::vector<Program> arrange_programs(std::vector<Program> own, std::vector<Program> shared);
/// The programs whose name holds every typed word, as places in `programs`: names that begin with the text first,
/// each group in the list's order. Everything for no text.
std::vector<std::size_t> find_programs(const std::vector<Program>& programs, std::wstring_view typed);
/// The heading a program stands under in "All apps": the first letter of its name as a capital, without its accent
/// ("élan" under E). '#' for a digit or a sign, a Korean syllable's first consonant, and one heading for all names
/// that begin with a Chinese character: each of those would be a heading of its own.
inline constexpr wchar_t kSignHeading = L'#', kIdeographHeading = L'\x5B57';
wchar_t heading_of(std::wstring_view name);
/// One row of the list: a heading, or a program as a place in what is shown.
struct ListRow {
    wchar_t heading = 0; // 0: a program
    std::size_t shown = 0;
    bool operator==(const ListRow&) const = default;
};
/// Puts `shown` (places in `programs`) in the order of the headings, signs first, and gives the rows with a
/// heading before each group.
std::vector<ListRow> under_headings(const std::vector<Program>& programs, std::vector<std::size_t>& shown);
/// The rows without headings, as they show while something is typed.
std::vector<ListRow> plain_rows(std::size_t count);

/// The paths started from the Start menu, newest first, as they lie on disk: a line that names the format, then one
/// path a line. Nothing for a file of another version: it is neither shown nor written over.
inline constexpr std::string_view kRecentHead = "wincpp-history 1";
inline constexpr std::size_t kMaxRecent = 40;
std::optional<std::vector<std::wstring>> parse_recent(std::string_view text);
std::string format_recent(const std::vector<std::wstring>& list);
/// Moves `path` to the top (no doubles, any case) and keeps at most `kMaxRecent`.
void remember(std::vector<std::wstring>& list, std::wstring_view path);
/// The recent programs as places in `programs`, newest first and at most `most`: one that is not there any more is
/// left out, and stays in the file, as a Store app may only not have been read yet.
std::vector<std::size_t> recent_programs(const std::vector<Program>& programs, const std::vector<std::wstring>& list, std::size_t most);

/// Where the menu opens: over the bar's left end when the bar lies in the lower half of its screen, under it
/// otherwise, and never past the screen's edges.
/// The Start menu's grid of recent programs: which of `count` cells, `columns` in a row and each `cell_w` by
/// `cell_h`, is at the point; none in the empty rest of the last row or outside.
std::optional<std::size_t> grid_at(int x, int y, int cell_w, int cell_h, std::size_t columns, std::size_t count) noexcept;
/// Where an arrow key goes from cell `at` of the grid. Left and right stop at the ends; up from the first row
/// and down from the last leave the grid: nothing. Down onto the empty rest of the last row is its last cell.
enum class Step { left, right, up, down };
std::optional<std::size_t> grid_step(std::size_t at, Step step, std::size_t columns, std::size_t count) noexcept;
/// How many rows the grid takes: at most `most`.
std::size_t grid_rows(std::size_t count, std::size_t columns, std::size_t most) noexcept;

/// The box of the Start menu: one line of text and the place in it where typing goes.
struct Line {
    std::wstring text;
    std::size_t caret = 0; // before the character of this number; text.size() is the end
    bool operator==(const Line&) const = default;
};
enum class LineKey { left, right, word_left, word_right, home, end, back, del, word_back };
/// What a key does to the line. A character of two halves is stepped over and deleted as one. False when
/// nothing changed.
bool line_key(Line& line, LineKey key);
/// Puts `typed` in at the caret: up to its first line break, without control characters, and only as much as
/// keeps the line within `most`. False when nothing went in.
bool line_insert(Line& line, std::wstring_view typed, std::size_t most);

/// With `middle` the menu stands centred on that x of the screen instead of at the bar's left end.
Box menu_place(const Box& bar, const Box& screen, int width, int height, std::optional<long> middle = std::nullopt) noexcept;

/// The bar as a floating dock: inside the strip it reserves, centred, as wide as its buttons want but no wider than
/// the strip less a gap at each end, and lifted off the screen's edge by that gap.
Box dock_place(const Box& strip, int wanted_width, int gap) noexcept;

/// When to look for a process of Windows that is to stay off (its Start menu, its search), which is ended when it is
/// there. Windows starts it again some two seconds later, and gives up once it was ended soon after its start a few
/// times (up to six were seen): so a look every second for
/// a while after the start and after each end, and a rare one otherwise. A program that keeps asking for it wins:
/// after `kMost` ends within `kSpan` there is no look until the span is over. Times are seconds since the start.
class KeepOff {
public:
    static constexpr long long kClose = 30, kRare = 10, kSpan = 600;
    static constexpr int kMost = 20;
    [[nodiscard]] bool due(long long now) const noexcept;
    void ended(long long now) noexcept;

private:
    long long last_ = 0;  // the start, or the last end
    long long first_ = 0; // the first end of the span
    int ends_ = 0;        // in the span
};

/// The command line of the watchdog: "--watch <process id>". Nothing for anything else.
std::optional<unsigned long> watched_process(std::wstring_view arguments);

} // namespace wincpp::taskbar
