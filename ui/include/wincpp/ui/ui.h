// The few Win32 wrappers every windowed tool needs: a window, native controls, a menu, drawing helpers.
// theme.cpp paints all of it in the current style, so the tools themselves know nothing about colours.
#pragma once
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>
#include <commctrl.h>

#include <wil/resource.h>

#include <wincpp/ui/style.h>

namespace wincpp::ui {

/// Logical (96 dpi) pixels to physical.
int px(int v) noexcept;

std::wstring text(HWND h);
void set_text(HWND h, std::wstring_view s);
int msg_box(HWND owner, std::wstring_view s, UINT flags);
void info(HWND owner, std::wstring_view s);
bool confirm(HWND owner, std::wstring_view s);

wil::unique_hfont make_font(std::wstring_view face, int pt, int weight = FW_NORMAL);
/// The interface font of the current style. Owned by the library; replaced when the style changes.
HFONT ui_font();
/// The first text measured in a font costs the program some milliseconds, whichever of its threads asks. A program
/// that wants its window soon calls this on a thread of its own while it makes the window: `font` from ui_font(),
/// asked for on the windows' thread, and a text in the user's language, whose script may need a font of its own.
void warm_font(HFONT font, std::wstring_view sample);

inline constexpr DWORD kMainStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;

/// A top-level window of `width` x `height` logical pixels, centred; controls are made in WM_CREATE. Null on failure.
// The program's own icon (resource 1, see cmake/wincpp.cmake), or the plain Windows one.
HICON app_icon();
HWND window(const wchar_t* class_name, std::wstring_view title, int width, int height, WNDPROC proc, DWORD style = kMainStyle, DWORD ex = 0);

/// A key that is sent to the main window as WM_COMMAND wherever the focus is.
struct Key {
    bool ctrl;
    WORD vk;
    UINT command;
    bool alt = false; // with Alt held, and without Ctrl
};
/// Themes and shows the window and pumps messages until it is closed. The value is the exit code.
int run(HWND main, std::span<const Key> keys = {});

HWND ctl(HWND parent, const wchar_t* class_name, std::wstring_view label, DWORD style, DWORD ex, UINT id);
void place(HWND h, int x, int y, int cx, int cy);
SIZE client(HWND h);

struct MenuItem {
    UINT id; // 0 = separator
    std::wstring label; // "Name\tShortcut"
};
struct Menu {
    std::wstring title;
    std::vector<MenuItem> items;
};
void set_menu(HWND h, std::span<const Menu> menus);
/// Puts a ready menu of make_menu() into the window as its bar, in the style's colours. The bar it replaces is not destroyed.
void show_menu(HWND h, HMENU menu);
/// A list to pick one of, as a popup menu at a screen position; `current` is ticked. The value is the index
/// picked, nothing when the menu was closed without a pick. For lists made when they are asked for.
std::optional<std::size_t> pick(HWND owner, std::span<const std::wstring> items, std::optional<std::size_t> current, int x, int y);
/// One line of a popup menu with groups: a command, a line between groups (no label), or the head of a submenu
/// (`more`). `id` is what choose() gives back, never 0 for a command.
struct MenuLine {
    std::wstring label;
    UINT id = 0;
    bool ticked = false;
    std::vector<MenuLine> more;
};
/// Shows the menu at a screen position. The id picked; 0 when the menu was closed without a pick.
UINT choose(HWND owner, std::span<const MenuLine> items, int x, int y);
/// The same menu bar without a window: for menus that open from buttons. The owner must be hooked (hook_theme) first.
HMENU make_menu(std::span<const Menu> menus);
/// Opens a popup menu of make_menu() at a screen position; the commands go to `owner`.
void popup(HMENU menu, HWND owner, int x, int y);

/// How the theme paints a push button.
/// `tab` is a document tab with a close cross; `page` looks the same without it, for the pages of one window.
/// `page`: one of a row of pages; `nav`: one of a list of pages, one under the other.
/// `command`: one of a bar of commands, a picture with its name beside it.
enum class Kind { normal = 0, tab = 1, flat = 2, flat_strip = 3, accent = 4, page = 5, nav = 6, command = 7 };
void set_kind(HWND button, Kind kind);
/// A picture of the icon font before the button's text (nav buttons show it).
void set_glyph(HWND button, wchar_t glyph);
/// A colour of its own for that picture, on a nav button in the Windows 11 styles.
void set_glyph_colour(HWND button, Colour colour);
/// How wide a command button wants to be: its picture, its name and the room around them.
int command_width(HWND button);
/// A line of help that shows when the pointer rests on the control.
void set_tip(HWND control, std::wstring_view tip);
/// Marks a button as the chosen one of its group (the current tab, the current mode).
void set_active(HWND button, bool active);

// ---- theme ----
/// Call once the controls exist: colours the window, its title bar, menu and controls, and keeps them in the style.
void attach_theme(HWND main);
/// Before a menu is set: Windows measures its items right away.
void hook_theme(HWND main);
/// For a hooked window that paints every pixel itself (through paint_buffered): its background is not filled
/// first. Filled, the style's colour would show for a moment before each paint, as a flicker.
void paints_itself(HWND main);
/// For a program that runs all day and mostly waits: hands the memory it has not used lately back to Windows. What
/// it needs again comes back by itself on first use. Nothing happens while the pointer is on one of the program's
/// windows or one of them is in front: then it is in use. What the program has reserved stays as it is; most of
/// that belongs to the graphics driver, which reserves tens of megabytes for any program that draws with the card.
void rest_memory();
/// The darker band behind tabs.
Colour strip_colour();
/// The inside of a text box in the Windows 11 styles.
Colour text_box_colour();
/// A scroll bar of our own for a list, tree or text box: thin, thicker under the pointer. Windows' bar is cut out of
/// the control's shape and a small window of the control's parent stands in its place. `on` false: Windows' bar
/// again. The theme does this for the controls of a themed window by itself.
void own_scroll(HWND control, bool on);
/// The Windows 11 styles, unless WINCPP_SCROLL=windows.
bool own_scroll_wanted(Style style);
/// Whether windows with a title bar get Mica in it: the Windows 11 styles, unless WINCPP_MICA=off.
bool mica_wanted(Style style);
/// The title bar takes the strip's colour: for windows whose tabs sit right under it.
void strip_caption(HWND main);

// ---- motion (off when Windows' "animation effects" is off) ----
/// Call just before the window is shown: it rises and fades in.
void animate_open(HWND h);
/// The hover level 0..1 of a control, moving towards `hot`.
float hover_level(HWND h, bool hot);

// ---- list view (report mode) and tree view ----
struct Column {
    std::wstring name;
    int width; // logical pixels
    bool right = false; // numbers: aligned to the right
};
HWND list(HWND parent, UINT id, std::span<const Column> columns);
/// A list that holds no rows itself: it asks for each visible cell with LVN_GETDISPINFOW. For tables that change
/// every second; refresh one with set_row_count.
HWND virtual_list(HWND parent, UINT id, std::span<const Column> columns);
/// How many rows a virtual list has now; the visible ones are asked for again. Selection and scroll position stay.
void set_row_count(HWND list, std::size_t rows);
/// The sort arrow in the header of `column`; no arrow anywhere else.
void show_sort(HWND list, int column, bool descending);
void add_row(HWND list, std::span<const std::wstring> cells);
/// The mark behind a row or an icon of a list: chosen, or under the pointer in the Windows 11 look. `bar` puts the
/// short line of the accent colour at its start.
void list_mark(HDC dc, HWND list, int item, const RECT& where, bool chosen, bool bar);
void clear_list(HWND list);
std::optional<std::size_t> selected_row(HWND list);
void select_row(HWND list, std::size_t row);

HWND tree(HWND parent, UINT id);
/// Adds a node; `has_children` shows the [+] before they are loaded. A null `parent` is the top level.
HTREEITEM add_node(HWND tree, HTREEITEM parent, std::wstring_view label, LPARAM param, bool has_children);
/// TVGN_CARET, TVGN_PARENT, TVGN_CHILD, TVGN_NEXT, TVGN_ROOT from `item`.
HTREEITEM tree_next(HWND tree, UINT relation, HTREEITEM item);
std::wstring node_text(HWND tree, HTREEITEM item);
void set_node_text(HWND tree, HTREEITEM item, std::wstring_view label);
std::optional<LPARAM> node_param(HWND tree, HTREEITEM item);
void expand_node(HWND tree, HTREEITEM item);

// ---- dialogs ----
/// "{what}: error {code}" in a message box.
void os_error(HWND owner, std::wstring_view what, unsigned long code);
/// `filter` as "Text|*.txt|All|*.*|". No value when the user cancelled.
std::optional<std::filesystem::path> open_file(HWND owner, std::wstring_view filter);
std::optional<std::filesystem::path> save_file(HWND owner, const std::filesystem::path& initial, std::wstring_view filter);
/// A modal one-line input box. No value when cancelled.
std::optional<std::wstring> prompt(HWND owner, std::wstring_view title, std::wstring_view initial);
/// A question with an answer on each button, one under the other, and Cancel below them. The first one has the
/// keyboard. The value is the answer's index; nothing when it was cancelled.
std::optional<std::size_t> ask(HWND owner, std::wstring_view title, std::wstring_view question, std::span<const std::wstring> answers);
/// Which items hold every typed word, in any case and with or without accents, in their own order.
std::vector<std::size_t> matching(std::span<const std::wstring> items, std::wstring_view typed);
/// A list too long for pick(): a modal dialog with the list and a box that narrows it to what is typed. The value
/// is the index picked, nothing when cancelled.
std::optional<std::size_t> pick_from_list(HWND owner, std::wstring_view title, std::span<const std::wstring> items, std::optional<std::size_t> current);
/// One line of a form.
struct Field {
    enum class Kind { text, secret, choice } kind = Kind::text;
    std::wstring label;
    std::wstring value;                // text, secret (shown as dots)
    std::vector<std::wstring> options; // choice
    std::size_t chosen = 0;            // choice
};
/// A modal dialog of labelled fields with OK and Cancel. True on OK, with the fields as the user left them.
bool form(HWND owner, std::wstring_view title, std::span<Field> fields);
/// Restores a minimized window and brings it to the front.
void bring_forward(HWND h);

// ---- drawing ----
/// The width of `s` in the font selected into `dc`.
int text_width(HDC dc, std::wstring_view s);
void fill(HDC dc, const RECT& r, Colour colour);
/// A rounded rectangle; `radius` is the corner's diameter, as RoundRect takes it.
void round_rect(HDC dc, const RECT& r, int radius, Colour back, std::optional<Colour> border = std::nullopt);
/// One line of text in the font selected into `dc`.
void label(HDC dc, std::wstring_view s, RECT r, Colour colour, UINT format);
/// The icon font of this Windows: Segoe Fluent Icons, or Segoe MDL2 Assets before Windows 11.
std::wstring_view icon_face();
/// One icon-font glyph (Segoe MDL2 Assets) centred in `r`.
void glyph(HDC dc, std::wstring_view g, RECT r, Colour colour, int pt);
/// WM_PAINT of a whole window through a back buffer; `draw` paints in client coordinates.
void paint_buffered(HWND h, const std::function<void(HDC, const RECT&)>& draw);

} // namespace wincpp::ui
