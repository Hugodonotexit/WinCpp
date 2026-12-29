// The settings window without Windows: what a page is made of, which page an address means, and where each row
// lies on screen.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <wincpp/history.h>

namespace wincpp::settings {

enum class RowKind {
    header, // a title above a group of rows; not clickable
    info,   // a name and its value
    toggle, // a switch
    choice, // a value that a click offers to change
    action, // a click does something; the value is shown dim
    slider, // a level from nothing to full, dragged
};

struct Row {
    RowKind kind = RowKind::info;
    std::wstring label, value;
    bool on = false;      // toggle
    bool enabled = true;  // a row that is off is drawn dim and takes no click
    unsigned id = 0;      // what a click reports; 0 for rows without one
    float level = 0;      // slider: 0..1
    std::wstring verb{};  // action: what the button at the row's end says
    void* icon = nullptr; // an HICON before the name, owned by the window
    wchar_t picture = 0;  // where there is no icon: a glyph of the icon font in its place
    std::optional<float> fill{}; // info: how full something is, 0..1, drawn as a bar
    bool title = false;   // header: the page's name, written large
    int below = 0;        // room under it before the next row, logical pixels; less than nothing closes the gap
    // set by as_cards(), for the Windows 11 styles
    std::wstring hint{};  // a line of explanation under the name
    bool combo = false;   // choice: the click opens a list, so the value is drawn as a drop-down box
    std::optional<unsigned long> swatch{}; // a colour (COLORREF) shown before the value in that box
    int height = 0;       // logical pixels; 0: what its kind has
    float step = 0.02F;   // slider: what an arrow key moves it by
    bool joins_above = false, joins_below = false; // one card with its neighbour, a line between them
};

inline bool clickable(const Row& row) noexcept {
    return row.enabled && row.id != 0 && (row.kind == RowKind::toggle || row.kind == RowKind::choice || row.kind == RowKind::action || row.kind == RowKind::slider);
}

/// The areas come first, as Windows 11 has them, then the pages inside them. An area can have settings of its own
/// under the list of its pages.
enum class Page {
    system, devices, network, personalization, programs, accounts, time, gaming, access, privacy, update,
    display, sound, notify, power, storage, multitask, recovery, about, bluetooth, mouse, keyboard, printers, wifi, taskbar, menu, apps, add, defaults, startup, security, extensions,
};
inline constexpr std::size_t kAreaCount = 11, kPageCount = 32;
/// The area a page is in; an area is in itself.
Page area_of(Page page) noexcept;
/// The pages of an area, in the order to list them; none for an area that is one page, and for a page in one.
std::span<const Page> pages_in(Page area) noexcept;

/// The page a command-line argument means: a page's name ("apps") or one of Windows' ms-settings: addresses.
/// Anything unknown, and nothing at all, is the Personalization page.
Page page_for(std::wstring_view argument);
/// Whether the program was started without naming a page: it then opens on the home grid.
bool wants_home(std::wstring_view argument) noexcept;

/// Where the window is: a page, or nothing for the home grid.
using Place = std::optional<Page>;
using History = wincpp::History<Place>;

/// A switch kept as a registry number: on when the number equals `on_when`; a missing value counts as `fallback`.
bool toggle_on(std::optional<std::uint32_t> stored, std::uint32_t on_when, std::uint32_t fallback) noexcept;
/// The number to store for the other position of a switch whose positions are 0 and 1.
std::uint32_t toggle_value(bool on, std::uint32_t on_when) noexcept;

/// What the search box looks through: a setting's name, and the name of its page (or a line about it).
struct Setting {
    std::wstring name, place;
    Page page = Page::display;
};
/// The settings whose name and place hold every typed word, in any case and with or without accents. Names that
/// begin with what was typed come first, then those that hold it all, then the rest; else in their own order.
std::vector<std::size_t> find_settings(std::span<const Setting> all, std::wstring_view typed);

/// The level of a slider whose track runs from `left` to `right` when the pointer is at `x`: 0..1.
float slider_level(int x, int left, int right) noexcept;

// ---- power and storage ----

enum class Battery { none, plugged_in, on_battery };
struct BatteryInfo {
    Battery state = Battery::none;
    int percent = 0;
    bool operator==(const BatteryInfo&) const = default;
};
/// From the three bytes of Windows' SYSTEM_POWER_STATUS: ACLineStatus, BatteryFlag, BatteryLifePercent.
BatteryInfo battery_info(unsigned ac_line, unsigned flag, unsigned percent) noexcept;

/// The screen-off and sleep times offered, in seconds; 0 is never.
inline constexpr std::uint32_t kTimeouts[] = {60, 120, 180, 300, 600, 900, 1200, 1800, 3600, 7200, 0};
/// Which of kTimeouts a time is; nothing for a time set elsewhere to something else.
std::optional<std::size_t> timeout_index(std::uint32_t seconds) noexcept;
/// A time as a count and its unit: minutes below an hour, else hours. 0 seconds is {0, false}: never.
struct Duration {
    std::uint32_t count = 0;
    bool hours = false;
    bool operator==(const Duration&) const = default;
};
Duration duration_of(std::uint32_t seconds) noexcept;

/// "512 MB", "120.5 GB", "1.82 TB".
std::wstring format_size(std::uint64_t bytes, wchar_t point);

/// Whether a temporary file may be cleaned up: last written more than a day ago. Times are FILETIME ticks (100 ns).
bool temp_file_is_old(std::uint64_t written, std::uint64_t now) noexcept;

// ---- layout, in logical pixels ----

int row_height(const Row& row) noexcept;
/// The rows as Windows 11 lays them out: high cards with the detail of an action or a found place under its name,
/// and facts that follow each other joined into one card.
std::vector<Row> as_cards(std::vector<Row> rows);
/// Where the cards run in a view that wide: at most 1000 wide, in its middle. Left edge and right edge.
std::pair<int, int> cards_span(int width) noexcept;
/// The height of all rows together.
int content_height(std::span<const Row> rows) noexcept;
/// The rows with the page's name as their first header, for the styles that write it large: put before the
/// rows unless their own first header already says it.
std::vector<Row> with_title(std::vector<Row> rows, std::wstring_view title);
/// `more` put into `rows`: the rows under a header that `rows` has too go to the end of that group, the other groups
/// follow after everything.
std::vector<Row> with_groups(std::vector<Row> rows, std::vector<Row> more);
/// A scroll position that keeps the rows in view.
int clamp_scroll(int scroll, int content, int view) noexcept;
/// The top of row `index` from the top of the content.
int row_top(std::span<const Row> rows, std::size_t index) noexcept;
/// The row at `y` from the top of the content; nothing between rows or outside them.
std::optional<std::size_t> row_at(std::span<const Row> rows, int y) noexcept;
/// Where a row of the list `before` stands in the list that takes its place: of rows with one name the one under the
/// same header that says the same. Nothing when it is gone or cannot be told.
std::optional<std::size_t> row_again(std::span<const Row> before, std::size_t index, std::span<const Row> after) noexcept;
/// How far the new list is scrolled so that the first row in view stays where it is; a list at its top stays there.
int scroll_again(std::span<const Row> before, int scroll, std::span<const Row> after) noexcept;
/// The next clickable row from `from` in direction +1 or -1, for the arrow keys; `from` itself when there is none.
std::optional<std::size_t> next_clickable(std::span<const Row> rows, std::optional<std::size_t> from, int direction) noexcept;

// ---- what Windows Update did ----

struct PastUpdate {
    std::wstring title, date;
    bool ok = false;
    int times = 1; // how many entries of the record this one stands for
};
/// The name of an update as people know it: a Store app is recorded as "9WZDNCRFJ3TJ-4DF9E0F8.Netflix".
std::wstring update_title(std::wstring_view title);
/// At most `most` entries, newest first; entries that differ only in the version (Defender's daily definitions)
/// become one with the newest date.
std::vector<PastUpdate> fold_updates(const std::vector<PastUpdate>& updates, std::size_t most);

// ---- the home grid, in logical pixels ----

inline constexpr int kHomeMargin = 24, kHomeGap = 12, kHomeTop = 72, kHomeTileHeight = 124, kHomeFactHeight = 64;
struct TileBox {
    int x = 0, y = 0, w = 0, h = 0;
    bool operator==(const TileBox&) const = default;
};
/// One to four columns, by the room there is.
std::size_t home_columns(int width) noexcept;
/// Where each of `count` tiles lies in a view of that width, row by row.
std::vector<TileBox> home_layout(std::size_t count, int width, int top = kHomeTop);
/// The strip of facts (this PC, network, ...) and the tiles under it. Without room for both, the strip is left out.
struct HomePlan {
    std::vector<TileBox> facts, tiles;
};
HomePlan home_plan(std::size_t facts, std::size_t tiles, int width, int height);
std::optional<std::size_t> home_at(std::span<const TileBox> boxes, int x, int y) noexcept;
enum class HomeKey { left, right, up, down };
/// The tile an arrow key leads to; the first one when none is picked yet. Stays put at an edge.
std::optional<std::size_t> home_move(std::optional<std::size_t> from, HomeKey key, std::size_t columns, std::size_t count) noexcept;

} // namespace wincpp::settings
