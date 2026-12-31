// wincpp-files: the file manager. One folder as a list with icons; an address box, a filter, back/forward/up;
// at the left the places every user has, the folders the user pinned, the drives with their free space, and the tree;
// open, cut, copy, paste, rename, delete into the Recycle Bin and properties, all through the shell's own file
// operation. A folder is read on a worker thread and read again when something in it changes. Six views, one list
// control: the icon views draw their own cells, with the pictures from pictures.cpp. Files are dragged to and from the
// list, the folders in it, the side panel, the tree and the tiles of "This PC"; what arrives is selected.
// shortcut: the view, the order and the columns are the same for every folder; icons by file type (an .exe shows the generic program icon).
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include <windows.h>

#include <commctrl.h>
#include <commoncontrols.h>
#include <imm.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <winnetwk.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/mft.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/place.h>
#include <wincpp/ui/ui.h>

#include <shlwapi.h>

#include "bin.h"
#include "extcore.h"
#include "filecore.h"
#include "fileops.h"
#include "packbox.h"
#include "pictures.h"
#include "zipfile.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace fm = wincpp::files;

namespace {

constexpr UINT kLoaded = WM_APP + 1;  // from the reader: wParam is the request's number
constexpr UINT kPacked = WM_APP + 4; // packing or unpacking ended: lParam is a Packed, ours to delete
constexpr UINT kSide = WM_APP + 3;    // from the side worker: answers wait in g.side_done
constexpr UINT kPlaces = WM_APP + 5;  // from the thread that reads the known folders: they wait in g.early
constexpr UINT kPictures = WM_APP + 6; // from the thread that makes the pictures of the icon views
constexpr UINT kChanged = WM_APP + 2; // from the watcher: wParam is the number of the folder it watches
constexpr UINT kNamed = WM_APP + 7;   // the box for a name lost the focus: lParam is that box
constexpr UINT_PTR kChangeTimer = 1;
constexpr UINT_PTR kCutTimer = 3;  // the clipboard was in use when it was to be read
constexpr UINT_PTR kLateTimer = 2; // once, after the window was drawn: what nobody needs before that
constexpr UINT kBackId = 1, kForwardId = 2, kUpId = 3, kAddressId = 4, kFilterId = 5, kListId = 6, kStatusId = 7, kTreeId = 8, kMoreId = 9, kPlacesId = 10, kHomeId = 11, kNamingId = 12, kPlusId = 2999, kFirstTabId = 3000;
enum Command : UINT {
    kNewFolder = 1001, kNewWindow, kClose, kCut, kCopy, kPaste, kSelectAll, kRename, kDelete, kDeleteForGood, kHidden, kRefresh, kBack, kForward, kUp, kThisPc, kHome,
    kOpen, kCopyPath, kProperties, kNewTab, kCloseTab, kNextTab, kOpenWith, kUndo, kZip, kUnzip, kPin, kRestore, kEmptyBin,
    kExtensions, kSortMenu, kViewMenu, kAscending, kDescending, kFitColumn, kFitAll, kNewMenu, kTerminal,
    kViewFirst = 1100, // one for each of fm::kViews
    kSortFirst = 1110, // one for each of fm::SortBy
    kColumnFirst = 1120,
    kKindFirst = 1200, // one for each of the "New" menu, only while that menu is open
    kExtFirst = 1400,  // one for each command of an extension, only while the menu is open
};

/// The commands of the bar under the address, in the Windows 11 look. The other looks have the menu bar instead.
struct Tool {
    UINT id;
    wchar_t glyph;
    Text name;
};
constexpr Tool kTools[] = {{kNewMenu, L'\xE710', Text::desk_new}, {kCut, L'\xE8C6', Text::fm_m_cut}, {kCopy, L'\xE8C8', Text::fm_m_copy},
    {kPaste, L'\xE77F', Text::fm_m_paste}, {kRename, L'\xE8AC', Text::fm_m_rename}, {kDelete, L'\xE74D', Text::fm_m_delete}};

constexpr Text kViewTexts[] = {Text::fm_v_huge, Text::fm_v_large, Text::fm_v_medium, Text::fm_v_small, Text::fm_v_list, Text::fm_v_details}; // as fm::kViews
constexpr Text kColumnTexts[] = {Text::fm_col_name, Text::fm_col_date, Text::fm_col_type, Text::fm_col_size}; // as fm::SortBy
constexpr int kColumnWidths[] = {320, 150, 170, 200};

struct Folder {
    unsigned number = 0;
    std::wstring path;
    std::vector<fm::Entry> entries;
    DWORD error = 0;
    std::vector<fm::bin::Item> bin; // of the Recycle Bin: what the entries stand for
};

/// The Recycle Bin as the place of a tab. No path has this name.
constexpr std::wstring_view kBinPlace = L"::bin";
constexpr std::size_t kDeleteTool = 5; // of kTools

bool is_bin(std::wstring_view place) {
    return place == kBinPlace;
}

/// A folder of the tree.
struct Node {
    std::wstring path;
    HTREEITEM item = nullptr;
    enum class Read { no, asked, done } read = Read::no;
};

/// A drive as the side panel shows it.
struct Disk {
    std::wstring root, label; // "C:\"; of a network drive without a label: the share it stands for
    std::uint64_t size = 0, free_bytes = 0;
    bool network = false;
};

/// A row of the side panel.
struct SideRow {
    enum class Kind { header, place, bin, disk, map } kind = Kind::place;
    std::wstring label, path; // path: where a click goes, of a place or a disk
    wchar_t glyph = 0;
    std::size_t disk = 0; // of g.disks
    bool pinned = false;  // one of the user's own: it can be removed
    int top = 0, height = 0;
};

/// Small things read beside the list, off the window's thread: a tree node's folders, a file's own icon, the drives.
struct SideJob {
    bool icon = false;
    std::size_t node = 0;
    std::wstring path;
    bool hidden = false; // list hidden folders too
    bool disks = false;
    bool quick = false; // disks: without a question to the network drives
};
struct SideDone {
    bool icon = false;
    std::size_t node = 0;
    std::wstring path;
    std::vector<std::wstring> folders;
    int image = 0;
    bool disks = false;
    std::vector<Disk> found;
};

struct State {
    HWND main = nullptr, back = nullptr, forward = nullptr, up = nullptr, address = nullptr, filter = nullptr, list = nullptr, status = nullptr;
    std::vector<fm::History> tabs{fm::History(std::wstring(fm::kThisPc))}; // each tab is a folder with its own way back
    std::size_t tab = 0;
    std::vector<HWND> tab_buttons;
    HWND plus = nullptr, tree = nullptr, refresh = nullptr, more = nullptr, places = nullptr;
    std::vector<SideRow> places_known, side_rows; // the folders every user has; the panel's rows
    std::vector<std::wstring> bookmarks;          // the folders the user pinned
    bool bookmarks_readable = true;               // false: a file of another version lies there, and is left alone
    std::vector<Disk> disks;
    std::optional<std::size_t> side_hot;
    HWND home = nullptr; // "This PC" as tiles: the user's folders and the drives, in the list's place
    std::optional<std::size_t> home_hot, home_chosen;
    int home_scroll = 0;
    int side_scroll = 0;
    wil::unique_hfont small_font;
    HWND tools[std::size(kTools)] = {};
    HWND bin_tools[2] = {};            // Restore and Empty: on the bar of commands while the Recycle Bin is shown
    HMENU menu = nullptr;                          // the menu bar of the looks that have one
    HMENU more_menus[std::size(kTools) + 1] = {}; // of the "more" button, by how many commands the bar shows
    std::size_t shown_tools = std::size(kTools);
    bool bar = false;                          // the bar of commands is shown, not the menu
    std::vector<std::pair<HWND, HIMC>> input;  // the input method of each control, kept until the window is drawn
    std::vector<Node> nodes; // of the tree, by the node's number
    bool follow = false;     // the tree is still on its way down to the folder shown: a node is being read
    std::optional<std::size_t> drag_tab; // the tab under the pressed button
    bool dragged = false;                // it was moved: the release is no click
    std::map<std::wstring, int> own_icons; // by path, for files whose icon is their own; -1 while it is looked up
    std::vector<fm::Entry> entries; // of the folder shown
    std::vector<std::size_t> rows;  // list row -> entry
    std::wstring shown;             // the folder the entries belong to; empty: "This PC"; kBinPlace: the Recycle Bin
    std::vector<fm::bin::Item> bin; // what lies in the Recycle Bin, while it is shown
    std::vector<std::wstring> select; // selected and scrolled to once the folder is read: the file the window was started for, a new one
    bool name_next = false;           // and the first of them gets its name typed right away
    struct {                          // files on their way into the folder shown, dropped there
        std::wstring folder;
        std::vector<std::wstring> names, arrived;
        ULONGLONG since = 0;
    } awaited;
    std::unordered_set<std::wstring> cut; // files that were cut and not pasted yet, in lower case: they are pale
    int drop_row = -1; // the folder of the list under files that are dragged
    std::wstring pick;              // started with --pick: the file the picked program's path is written into
    fm::SortBy sort_by = fm::SortBy::name;
    bool descending = false, show_hidden = false, extensions = true;
    fm::View view = fm::View::details;
    std::vector<fm::SortBy> columns = {fm::SortBy::name, fm::SortBy::date, fm::SortBy::type, fm::SortBy::size}; // of the details, as they stand
    int widths[4] = {};      // of every column, also of one that is not shown; pixels, 0: as it comes
    int header_column = 0;   // the one its menu is open for
    HIMAGELIST small_icons = nullptr; // the system's, for the rows
    HWND view_tools[2] = {};          // Sort and View, on the bar of commands
    std::map<std::wstring, bool> known_types; // by extension: Windows knows a program or a name for it
    unsigned asked = 0; // the number of the newest request
    std::map<std::wstring, int> icons;         // by extension; "\\" is a folder
    std::map<std::wstring, std::wstring> types; // by extension

    std::mutex lock; // what follows is shared with the reader
    std::condition_variable_any wake;
    std::optional<std::pair<unsigned, std::wstring>> request;
    std::optional<Folder> answer;
    std::condition_variable_any side_wake;
    std::deque<SideJob> side_jobs;
    std::vector<SideDone> side_done;
    std::vector<SideRow> early; // places_known on its way: read while the window is made
    bool early_done = false;
    HWND early_to = nullptr;    // the window that waits for them, where it was the quicker
    std::jthread reader, watcher, side;
};
State g;

/// A folder of a disk is shown: not the drives of "This PC" and not the Recycle Bin.
bool in_folder_now() {
    return !g.shown.empty() && !is_bin(g.shown);
}

std::wstring date_text(std::uint64_t time) {
    if (time == 0) {
        return {};
    }
    const FILETIME utc = {static_cast<DWORD>(time), static_cast<DWORD>(time >> 32)};
    SYSTEMTIME universal = {}, local = {};
    if (!FileTimeToSystemTime(&utc, &universal) || !SystemTimeToTzSpecificLocalTime(nullptr, &universal, &local)) {
        return {};
    }
    wchar_t date[64] = {}, clock[64] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, clock, 64);
    return std::wstring(date) + L" " + clock;
}

/// A thing of the Recycle Bin as a row: the name it had, when it went (in the date's place), where it was.
fm::Entry bin_entry(const fm::bin::Item& item) {
    const std::filesystem::path original(item.what.original);
    fm::Entry entry;
    entry.name = original.filename().wstring();
    entry.folder = item.folder;
    entry.size = item.what.size;
    entry.written = item.what.deleted;
    entry.detail = original.parent_path().wstring();
    return entry;
}

// ---- the reader: a folder on a slow disk or a sleeping network share must not freeze the window ----

/// "This PC" as a folder. A network drive is not asked for its size: one that sleeps would hold up the reader, and
/// with it the next folder. The tiles over this list have the sizes from read_disks().
std::vector<fm::Entry> read_drives() {
    std::vector<fm::Entry> out;
    const DWORD drives = GetLogicalDrives();
    for (wchar_t letter = L'A'; letter <= L'Z'; ++letter) {
        if ((drives & (1U << (letter - L'A'))) == 0) {
            continue;
        }
        fm::Entry drive;
        drive.name = std::wstring(1, letter) + L":\\";
        drive.folder = true;
        if (GetDriveTypeW(drive.name.c_str()) == DRIVE_REMOTE) {
            out.push_back(std::move(drive));
            continue;
        }
        ULARGE_INTEGER free_bytes = {}, total = {};
        if (GetDiskFreeSpaceExW(drive.name.c_str(), &free_bytes, &total, nullptr)) {
            drive.size = total.QuadPart;
            drive.written = free_bytes.QuadPart;
        }
        wchar_t label[MAX_PATH + 1] = {}, system[MAX_PATH + 1] = {};
        if (GetVolumeInformationW(drive.name.c_str(), label, MAX_PATH, nullptr, nullptr, nullptr, system, MAX_PATH)) {
            drive.detail = label[0] != L'\0' ? std::wstring(label) + L" (" + system + L")" : std::wstring(system);
        }
        out.push_back(std::move(drive));
    }
    return out;
}

/// The drives for the side panel. A sleeping network drive can take seconds: never on the window's thread. `quick`
/// leaves the network drives unasked, for the first look at the others.
std::vector<Disk> read_disks(bool quick) {
    std::vector<Disk> out;
    const DWORD drives = GetLogicalDrives();
    for (wchar_t letter = L'A'; letter <= L'Z'; ++letter) {
        Disk disk;
        disk.root = std::wstring(1, letter) + L":\\";
        const UINT type = GetDriveTypeW(disk.root.c_str());
        if ((drives & (1U << (letter - L'A'))) == 0 || type == DRIVE_NO_ROOT_DIR) {
            continue;
        }
        disk.network = type == DRIVE_REMOTE;
        const bool ask = !quick || !disk.network;
        ULARGE_INTEGER free_bytes = {}, total = {};
        if (ask && GetDiskFreeSpaceExW(disk.root.c_str(), &free_bytes, &total, nullptr)) {
            disk.size = total.QuadPart;
            disk.free_bytes = free_bytes.QuadPart;
        }
        wchar_t label[MAX_PATH + 1] = {};
        if (ask && GetVolumeInformationW(disk.root.c_str(), label, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0)) {
            disk.label = label;
        }
        if (disk.network && disk.label.empty()) {
            wchar_t share[MAX_PATH] = {};
            DWORD size = MAX_PATH;
            if (WNetGetConnectionW(disk.root.substr(0, 2).c_str(), share, &size) == NO_ERROR) {
                disk.label = share;
            }
        }
        out.push_back(std::move(disk));
    }
    return out;
}

Folder read_folder(unsigned number, const std::wstring& path) {
    Folder out{number, path, {}, 0, {}};
    if (path.empty()) {
        out.entries = read_drives();
        return out;
    }
    if (is_bin(path)) {
        for (const std::filesystem::path& folder : fm::bin::folders()) {
            std::vector<fm::bin::Item> found = fm::bin::list(folder);
            std::move(found.begin(), found.end(), std::back_inserter(out.bin));
        }
        for (const fm::bin::Item& item : out.bin) {
            out.entries.push_back(bin_entry(item));
        }
        return out;
    }
    WIN32_FIND_DATAW data = {};
    const wil::unique_hfind find(FindFirstFileExW(fm::join(path, L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH));
    if (!find) {
        out.error = GetLastError();
        if (out.error == ERROR_FILE_NOT_FOUND) {
            out.error = 0; // an empty root
        }
        return out;
    }
    do {
        const std::wstring_view name = data.cFileName;
        if (name == L"." || name == L"..") {
            continue;
        }
        fm::Entry entry;
        entry.name = name;
        entry.folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        entry.hidden = (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        entry.size = entry.folder ? 0 : (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        entry.written = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
        out.entries.push_back(std::move(entry));
    } while (FindNextFileW(find.get(), &data));
    return out;
}

void read(std::stop_token stop) {
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr); // no "insert a disk" box for an empty card reader
    for (;;) {
        std::pair<unsigned, std::wstring> job;
        {
            std::unique_lock guard(g.lock);
            if (!g.wake.wait(guard, stop, [] { return g.request.has_value(); })) {
                return;
            }
            job = std::move(*g.request);
            g.request.reset();
        }
        Folder folder = read_folder(job.first, job.second);
        {
            const std::lock_guard guard(g.lock);
            g.answer = std::move(folder);
        }
        PostMessageW(g.main, kLoaded, job.first, 0);
    }
}

/// Tells the window when something in `path` changed, until it is stopped.
void watch(std::stop_token stop, std::wstring path, unsigned number) {
    const wil::unique_hfind_change change(FindFirstChangeNotificationW(path.c_str(), FALSE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_ATTRIBUTES));
    const wil::unique_event_nothrow end(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!change || !end) {
        return;
    }
    const std::stop_callback on_stop(stop, [&end] { SetEvent(end.get()); });
    const HANDLE both[] = {change.get(), end.get()};
    while (WaitForMultipleObjects(2, both, FALSE, INFINITE) == WAIT_OBJECT_0) {
        PostMessageW(g.main, kChanged, number, 0);
        if (!FindNextChangeNotification(change.get())) {
            return;
        }
    }
}

// ---- what a row shows ----

/// The file's name, without its extension where those are not wanted and Windows knows what kind of file it is.
std::wstring shown_name(const fm::Entry& entry) {
    if (g.extensions || entry.folder || g.shown.empty()) {
        return entry.name;
    }
    const std::wstring extension = fm::extension_of(entry.name);
    if (extension.empty()) {
        return entry.name;
    }
    auto found = g.known_types.find(extension);
    if (found == g.known_types.end()) {
        wil::unique_hkey key;
        found = g.known_types.emplace(extension, RegOpenKeyExW(HKEY_CLASSES_ROOT, (L"." + extension).c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS).first;
    }
    return found->second ? fm::stem_of(entry.name) : entry.name;
}

void side_ask(SideJob job);

/// The icon and the type's name come from the extension; a program or a shortcut gets its own a moment later.
void describe(const fm::Entry& entry, int& icon, std::wstring* type) {
    const bool drive = g.shown.empty();
    const std::wstring key = drive ? entry.name : entry.folder ? std::wstring(L"\\") : fm::extension_of(entry.name);
    auto found = g.icons.find(key);
    if (found == g.icons.end()) {
        SHFILEINFOW info = {};
        if (drive) {
            SHGetFileInfoW(entry.name.c_str(), 0, &info, sizeof(info), SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_TYPENAME);
        } else {
            const std::wstring sample = entry.folder ? std::wstring(L"folder") : L"x." + key;
            SHGetFileInfoW(sample.c_str(), entry.folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES);
        }
        found = g.icons.emplace(key, info.iIcon).first;
        g.types.emplace(key, info.szTypeName);
    }
    icon = found->second;
    if (!drive && !is_bin(g.shown) && !entry.folder && fm::own_icon(key)) { // in the bin the file has another name
        // a program, a shortcut: its own icon, looked up beside the list; its type's icon until then
        const std::wstring path = fm::join(g.shown, entry.name);
        const auto own = g.own_icons.find(path);
        if (own == g.own_icons.end()) {
            g.own_icons.emplace(path, -1);
            side_ask({true, 0, path, false});
        } else if (own->second >= 0) {
            icon = own->second;
        }
    }
    if (type != nullptr) {
        *type = g.types[key];
    }
}

std::wstring cell(const fm::Entry& entry, int column) {
    const bool drive = g.shown.empty(), bin = is_bin(g.shown);
    switch (column) {
    case 0:
        return shown_name(entry);
    case 1:
        return drive ? std::wstring() : date_text(entry.written);
    case 2: {
        if ((drive || bin) && !entry.detail.empty()) {
            return entry.detail;
        }
        int icon = 0;
        std::wstring type;
        describe(entry, icon, &type);
        return type;
    }
    default:
        if (drive) {
            return entry.size == 0 ? std::wstring() : tf<Text::fm_free_of>(mft::human_size(entry.written), mft::human_size(entry.size));
        }
        return bin ? mft::human_size(entry.size) : fm::size_text(entry); // the bin knows what a folder held
    }
}

const fm::Entry* entry_at(std::size_t row) {
    return row < g.rows.size() && g.rows[row] < g.entries.size() ? &g.entries[g.rows[row]] : nullptr;
}

std::vector<std::size_t> selected_rows() {
    std::vector<std::size_t> out;
    for (int row = ListView_GetNextItem(g.list, -1, LVNI_SELECTED); row >= 0; row = ListView_GetNextItem(g.list, row, LVNI_SELECTED)) {
        out.push_back(static_cast<std::size_t>(row));
    }
    return out;
}

std::vector<std::wstring> selected_paths() {
    std::vector<std::wstring> out;
    if (is_bin(g.shown)) {
        return out; // what lies there has no path of its own to open, copy or drag
    }
    for (const std::size_t row : selected_rows()) {
        if (const fm::Entry* entry = entry_at(row)) {
            out.push_back(fm::join(g.shown, entry->name));
        }
    }
    return out;
}

/// The menu of the "more" button: the commands the bar has no room for, then those that never have a button.
HMENU more_menu() {
    const std::size_t shown = std::min(g.shown_tools, std::size(kTools));
    HMENU& made = g.more_menus[shown];
    if (made == nullptr) {
        Menu rest;
        for (std::size_t i = shown; i < std::size(kTools); ++i) {
            rest.items.push_back({kTools[i].id, std::wstring(t(kTools[i].name))});
        }
        if (!rest.items.empty()) {
            rest.items.push_back({0, {}});
        }
        for (const MenuItem& item : {MenuItem{kNewTab, std::wstring(t(Text::fm_m_new_tab)) + L"\tCtrl+T"}, MenuItem{kCloseTab, std::wstring(t(Text::fm_m_close_tab)) + L"\tCtrl+W"},
                 MenuItem{kNewWindow, std::wstring(t(Text::fm_m_new_window)) + L"\tCtrl+N"}, MenuItem{0, {}}, MenuItem{kSelectAll, std::wstring(t(Text::fm_m_select_all)) + L"\tCtrl+A"},
                 MenuItem{kCopyPath, std::wstring(t(Text::fm_m_copy_path)) + L"\tCtrl+Shift+C"}, MenuItem{kProperties, std::wstring(t(Text::fm_m_properties)) + L"\tAlt+Enter"},
                 MenuItem{0, {}}, MenuItem{kHidden, std::wstring(t(Text::fm_m_hidden))}, MenuItem{kExtensions, std::wstring(t(Text::fm_v_extensions))}, MenuItem{0, {}}, MenuItem{kThisPc, std::wstring(t(Text::fm_this_pc))},
                 MenuItem{kHome, std::wstring(t(Text::fm_m_home))}}) {
            rest.items.push_back(item);
        }
        made = GetSubMenu(make_menu(std::span<const Menu>(&rest, 1)), 0); // the bar around it lives as long as the program
    }
    for (std::size_t i = shown; i < std::size(kTools); ++i) {
        EnableMenuItem(made, kTools[i].id, MF_BYCOMMAND | (IsWindowEnabled(g.tools[i]) != FALSE ? MF_ENABLED : MF_GRAYED));
    }
    CheckMenuItem(made, kHidden, MF_BYCOMMAND | (g.show_hidden ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(made, kExtensions, MF_BYCOMMAND | (g.extensions ? MF_CHECKED : MF_UNCHECKED));
    return made;
}

/// A command that cannot act on what is selected is greyed in the bar.
void show_tools(std::size_t picked) {
    const bool in_folder = in_folder_now(), bin = is_bin(g.shown); // "This PC" lists drives: nothing there is cut, renamed or deleted
    EnableWindow(g.bin_tools[0], bin && picked > 0);
    EnableWindow(g.bin_tools[1], bin && !g.bin.empty());
    for (std::size_t i = 0; i < std::size(kTools); ++i) {
        const UINT id = kTools[i].id;
        const bool can = bin ? id == kDelete && picked > 0 : in_folder && (id == kNewMenu || id == kPaste || (id == kRename ? picked == 1 : picked > 0));
        if (g.tools[i] != nullptr && (IsWindowEnabled(g.tools[i]) != FALSE) != can) {
            EnableWindow(g.tools[i], can);
        }
    }
}

void show_status() {
    const std::vector<std::size_t> picked = selected_rows();
    show_tools(picked.size());
    if (picked.empty()) {
        set_text(g.status, tf<Text::fm_items>(g.rows.size()));
        return;
    }
    std::uint64_t bytes = 0;
    bool folders = false;
    for (const std::size_t row : picked) {
        if (const fm::Entry* entry = entry_at(row)) {
            bytes += entry->size;
            folders = folders || entry->folder;
        }
    }
    // a folder's size is not known without walking it, so no sum is claimed for a selection that holds one
    set_text(g.status, (folders && !is_bin(g.shown)) || g.shown.empty() ? tf<Text::fm_selected>(picked.size()) : tf<Text::fm_selected_size>(picked.size(), mft::human_size(bytes)));
}

/// Sorts and filters what is loaded and shows it; the rows named in `keep` stay selected.
void end_box();
void follow_name();

void show_rows(const std::vector<std::wstring>& keep) {
    end_box(); // the rows it chose from get other numbers
    fm::sort_entries(g.entries, g.sort_by, g.descending);
    if (is_bin(g.shown) && g.sort_by == fm::SortBy::type) { // that column is where the thing was, in the bin
        std::stable_sort(g.entries.begin(), g.entries.end(), [](const fm::Entry& a, const fm::Entry& b) {
            const int order = fm::compare_names(a.detail, b.detail);
            return g.descending ? order > 0 : order < 0;
        });
    }
    g.rows = fm::visible(g.entries, g.show_hidden || g.shown.empty(), text(g.filter));
    ListView_SetItemState(g.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    set_row_count(g.list, g.rows.size());
    bool first = true;
    for (std::size_t row = 0; row < g.rows.size() && !keep.empty(); ++row) {
        if (std::find(keep.begin(), keep.end(), g.entries[g.rows[row]].name) != keep.end()) {
            ListView_SetItemState(g.list, static_cast<int>(row), LVIS_SELECTED | (first ? LVIS_FOCUSED : 0), LVIS_SELECTED | LVIS_FOCUSED);
            first = false;
        }
    }
    const auto sorted = std::find(g.columns.begin(), g.columns.end(), g.sort_by);
    show_sort(g.list, sorted != g.columns.end() ? static_cast<int>(sorted - g.columns.begin()) : -1, g.descending);
    InvalidateRect(g.list, nullptr, FALSE);
    show_status();
    follow_name();
}

// ---- going places ----

void ask(const std::wstring& path) {
    {
        const std::lock_guard guard(g.lock);
        g.request.emplace(++g.asked, path);
    }
    g.wake.notify_one();
}

void show_tabs();
void reload();

/// What a tab is called by its place.
std::wstring place_name(const std::wstring& path) {
    return is_bin(path) ? std::wstring(t(Text::fm_side_bin)) : fm::tab_label(path, t(Text::fm_this_pc));
}

void show_place() {
    const std::wstring& path = g.tabs[g.tab].current();
    set_text(g.address, path.empty() || is_bin(path) ? place_name(path) : path);
    set_text(g.main, std::wstring(path.empty() || is_bin(path) ? place_name(path) : std::wstring(fm::leaf_of(path))) + L" - " + std::wstring(t(g.pick.empty() ? Text::fm_title : Text::fm_pick_title))); // a picker says what it waits for
    EnableWindow(g.back, g.tabs[g.tab].can_back());
    EnableWindow(g.forward, g.tabs[g.tab].can_forward());
    EnableWindow(g.up, !is_bin(path) && fm::parent_of(path).has_value());
    show_tabs();
}

// ---- the folder tree ----

/// The folders in `path`, in the list's order.
std::vector<std::wstring> subfolders(const std::wstring& path, bool hidden_too) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW data = {};
    const wil::unique_hfind find(FindFirstFileExW(fm::join(path, L"*").c_str(), FindExInfoBasic, &data, FindExSearchLimitToDirectories, nullptr, FIND_FIRST_EX_LARGE_FETCH));
    for (bool more = find.is_valid(); more && out.size() < 2000; more = FindNextFileW(find.get(), &data) != FALSE) {
        const std::wstring_view name = data.cFileName;
        const bool hidden = (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 && name != L"." && name != L".." && (hidden_too || !hidden)) {
            out.emplace_back(name);
        }
    }
    std::sort(out.begin(), out.end(), [](const std::wstring& a, const std::wstring& b) { return fm::compare_names(a, b) < 0; });
    return out;
}

/// The side worker: a sleeping network share or a slow disk delays a tree node or an icon, never the window.
void side_work(std::stop_token stop) {
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED); // the shell's icon lookup wants it
    for (;;) {
        SideJob job;
        {
            std::unique_lock guard(g.lock);
            if (!g.side_wake.wait(guard, stop, [] { return !g.side_jobs.empty(); })) {
                return;
            }
            job = std::move(g.side_jobs.front());
            g.side_jobs.pop_front();
        }
        SideDone done{job.icon, job.node, job.path, {}, 0};
        if (job.disks) {
            done.disks = true;
            done.found = read_disks(job.quick);
        } else if (job.icon) {
            SHFILEINFOW info = {};
            SHGetFileInfoW(job.path.c_str(), 0, &info, sizeof(info), SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
            done.image = info.iIcon;
        } else {
            done.folders = subfolders(job.path, job.hidden);
        }
        {
            const std::lock_guard guard(g.lock);
            g.side_done.push_back(std::move(done));
        }
        PostMessageW(g.main, kSide, 0, 0);
    }
}

void side_ask(SideJob job) {
    {
        const std::lock_guard guard(g.lock);
        if (g.side_jobs.size() >= 4000) {
            return; // a folder of thousands of programs scrolled through: the rest keep their type's icon
        }
        g.side_jobs.push_back(std::move(job));
    }
    g.side_wake.notify_one();
}

HTREEITEM tree_node(HTREEITEM parent, std::wstring_view label, std::wstring path) {
    g.nodes.push_back({std::move(path), nullptr, Node::Read::no});
    const HTREEITEM item = add_node(g.tree, parent, label, static_cast<LPARAM>(g.nodes.size() - 1), true);
    g.nodes.back().item = item;
    return item;
}

void fill_tree() {
    const HTREEITEM pc = tree_node(nullptr, t(Text::fm_this_pc), std::wstring(fm::kThisPc));
    g.nodes.back().read = Node::Read::done;
    const DWORD drives = GetLogicalDrives(); // the letters only: a question to a sleeping network drive would hold up the window
    for (wchar_t letter = L'A'; letter <= L'Z'; ++letter) {
        if ((drives & (1U << (letter - L'A'))) != 0) {
            const std::wstring root = std::wstring(1, letter) + L":\\";
            tree_node(pc, root, root);
        }
    }
    expand_node(g.tree, pc);
}

Node* node_of(HTREEITEM item) {
    const auto number = node_param(g.tree, item);
    return number && static_cast<std::size_t>(*number) < g.nodes.size() ? &g.nodes[static_cast<std::size_t>(*number)] : nullptr;
}

/// A node opens for the first time: its folders are asked for.
void open_node(HTREEITEM item) {
    Node* node = node_of(item);
    if (node == nullptr || node->read != Node::Read::no) {
        return;
    }
    node->read = Node::Read::asked;
    side_ask({false, static_cast<std::size_t>(node - g.nodes.data()), node->path, g.show_hidden});
}

/// Moves the tree's selection to the folder shown, opening the way down. Where a node on the way is not read yet,
/// it is asked for and the walk goes on when its answer comes.
void follow_tree() {
    g.follow = false;
    if (is_bin(g.shown)) {
        return; // no folder of the tree
    }
    const std::vector<std::wstring> way = fm::chain(g.shown);
    HTREEITEM item = tree_next(g.tree, TVGN_ROOT, nullptr);
    for (std::size_t i = 1; i < way.size() && item != nullptr; ++i) {
        Node* node = node_of(item);
        if (node == nullptr) {
            break;
        }
        if (node->read != Node::Read::done) {
            open_node(item);
            g.follow = true;
            break;
        }
        HTREEITEM child = tree_next(g.tree, TVGN_CHILD, item);
        while (child != nullptr) {
            const Node* below = node_of(child);
            if (below != nullptr && fm::same_folder(below->path, way[i])) {
                break;
            }
            child = tree_next(g.tree, TVGN_NEXT, child);
        }
        if (child == nullptr) {
            break; // a hidden folder, or one made a moment ago: the nearest folder above it stands for it
        }
        item = child;
    }
    if (item != nullptr && tree_next(g.tree, TVGN_CARET, nullptr) != item) {
        SendMessageW(g.tree, TVM_SELECTITEM, TVGN_CARET, reinterpret_cast<LPARAM>(item)); // by the program: the list is not sent anywhere
        SendMessageW(g.tree, TVM_ENSUREVISIBLE, 0, reinterpret_cast<LPARAM>(item));
    }
}

void show_side();

/// What the side worker finished.
void take_side() {
    std::vector<SideDone> done;
    {
        const std::lock_guard guard(g.lock);
        done.swap(g.side_done);
    }
    bool icons = false, nodes = false;
    for (SideDone& one : done) {
        if (one.disks) {
            g.disks = std::move(one.found);
            show_side();
            InvalidateRect(g.home, nullptr, FALSE);
            continue;
        }
        if (one.icon) {
            if (const auto found = g.own_icons.find(one.path); found != g.own_icons.end()) { // not of a folder left since
                found->second = one.image;
                icons = true;
            }
            continue;
        }
        if (one.node >= g.nodes.size() || g.nodes[one.node].read != Node::Read::asked) {
            continue;
        }
        const HTREEITEM item = g.nodes[one.node].item;
        const std::wstring path = g.nodes[one.node].path;
        g.nodes[one.node].read = Node::Read::done;
        for (const std::wstring& name : one.folders) {
            tree_node(item, name, fm::join(path, name)); // may move g.nodes: nothing of it is held here
        }
        if (one.folders.empty()) {
            TVITEMW none = {};
            none.mask = TVIF_CHILDREN;
            none.hItem = item;
            SendMessageW(g.tree, TVM_SETITEMW, 0, reinterpret_cast<LPARAM>(&none)); // no plus sign on an empty folder
        } else {
            expand_node(g.tree, item);
        }
        nodes = true;
    }
    if (icons) {
        InvalidateRect(g.list, nullptr, FALSE);
    }
    if (nodes && g.follow) {
        follow_tree();
    }
}

void layout() {
    SendMessageW(g.main, WM_SIZE, 0, 0);
}

int tab_width() {
    const int count = static_cast<int>(g.tab_buttons.size());
    return count > 0 ? std::clamp((static_cast<int>(client(g.main).cx) - px(30) - px(12)) / count, px(60), px(200)) : 0;
}

void show_tabs();

/// A tab button that is dragged along the strip takes its tab with it.
LRESULT CALLBACK tab_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_LBUTTONDOWN) {
        const auto at = std::find(g.tab_buttons.begin(), g.tab_buttons.end(), h);
        g.drag_tab = at != g.tab_buttons.end() ? std::optional<std::size_t>(static_cast<std::size_t>(at - g.tab_buttons.begin())) : std::nullopt;
        g.dragged = false;
    } else if (msg == WM_MOUSEMOVE && (wp & MK_LBUTTON) != 0 && g.drag_tab && *g.drag_tab < g.tabs.size()) {
        POINT at{};
        GetCursorPos(&at);
        ScreenToClient(g.main, &at);
        const std::size_t from = *g.drag_tab, to = fm::tab_at(at.x - px(4), tab_width(), g.tabs.size());
        if (to != from) {
            fm::History moved = std::move(g.tabs[from]);
            g.tabs.erase(g.tabs.begin() + static_cast<std::ptrdiff_t>(from));
            g.tabs.insert(g.tabs.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));
            g.tab = fm::after_move(g.tab, from, to);
            g.drag_tab = to;
            g.dragged = true;
            show_tabs(); // the buttons stay where they are; their labels move
        }
    } else if (msg == WM_LBUTTONUP && g.dragged) {
        g.drag_tab.reset();
        g.dragged = false;
        ReleaseCapture();
        SendMessageW(h, BM_SETSTATE, FALSE, 0);
        return 0; // the end of a drag is not a click on whatever tab lies under this button now
    } else if (msg == WM_LBUTTONUP || msg == WM_CAPTURECHANGED) {
        g.drag_tab.reset();
    }
    return DefSubclassProc(h, msg, wp, lp);
}

/// The tab buttons as the tabs are now.
void show_tabs() {
    while (g.tab_buttons.size() > g.tabs.size()) {
        DestroyWindow(g.tab_buttons.back());
        g.tab_buttons.pop_back();
    }
    while (g.tab_buttons.size() < g.tabs.size()) {
        const HWND button = ctl(g.main, L"BUTTON", L"", BS_PUSHBUTTON, 0, kFirstTabId + static_cast<UINT>(g.tab_buttons.size()));
        set_kind(button, Kind::page);
        SetWindowSubclass(button, tab_proc, 1, 0);
        g.tab_buttons.push_back(button);
    }
    for (std::size_t i = 0; i < g.tabs.size(); ++i) {
        set_text(g.tab_buttons[i], place_name(g.tabs[i].current()));
        set_active(g.tab_buttons[i], i == g.tab);
    }
    layout();
}

void switch_tab(std::size_t to) {
    if (to >= g.tabs.size()) {
        return;
    }
    g.tab = to;
    set_text(g.filter, L"");
    show_place();
    reload();
}

void go(const std::wstring& path) {
    g.tabs[g.tab].go(path);
    set_text(g.filter, L"");
    show_place();
    ask(path);
}

void reload() {
    ask(g.tabs[g.tab].current());
}

void ask_disks();
void show_content();

/// What a column is called; in the Recycle Bin two are something else.
Text column_text(fm::SortBy which) {
    if (is_bin(g.shown) && which == fm::SortBy::date) {
        return Text::fm_bin_col_deleted;
    }
    return is_bin(g.shown) && which == fm::SortBy::type ? Text::fm_bin_col_from : kColumnTexts[static_cast<std::size_t>(which)];
}

/// The Recycle Bin has other columns than a folder: when the thing went, and where it was.
void show_columns() {
    for (int i = 0; i < static_cast<int>(g.columns.size()); ++i) {
        std::wstring name(t(column_text(g.columns[static_cast<std::size_t>(i)])));
        LVCOLUMNW column = {};
        column.mask = LVCF_TEXT;
        column.pszText = name.data();
        ListView_SetColumn(g.list, i, &column);
    }
}

// ---- views, sorting and columns ----

std::vector<std::wstring> selected_shown() {
    std::vector<std::wstring> out;
    for (const std::size_t row : selected_rows()) {
        if (const fm::Entry* entry = entry_at(row)) {
            out.push_back(entry->name);
        }
    }
    return out;
}

/// WINCPP_FILES_VIEW=large: that view for this process only, and nothing is written into the settings file.
std::optional<fm::View> view_to_look_at() {
    wchar_t name[16] = {};
    const DWORD n = GetEnvironmentVariableW(L"WINCPP_FILES_VIEW", name, static_cast<DWORD>(std::size(name)));
    return n > 0 && n < std::size(name) ? std::optional<fm::View>(fm::view_from(to_utf8(name))) : std::nullopt;
}

/// How the user wants folders shown, from the settings file.
void load_view() {
    const auto config = load_config(config_path());
    if (!config) {
        return;
    }
    const auto read_one = [&config](const char* key) { return config.value().get("files", key); };
    if (const auto view = read_one("view")) {
        g.view = fm::view_from(*view);
    }
    if (const auto by = read_one("sort")) {
        g.sort_by = fm::sort_from(*by);
    }
    g.descending = read_one("descending") == "on";
    g.show_hidden = read_one("hidden") == "on";
    g.extensions = read_one("extensions") != "off";
    if (const auto columns = read_one("columns")) {
        g.columns = fm::columns_from(*columns);
    }
    if (const auto look = view_to_look_at()) {
        g.view = *look;
    }
}

void save_view() {
    if (view_to_look_at()) {
        return;
    }
    auto config = load_config(config_path());
    if (!config) {
        return; // a settings file of another version is not written over: the choice holds for this window
    }
    const auto on = [](bool is) { return is ? "on" : "off"; };
    config.value().set("files", "view", fm::view_name(g.view));
    config.value().set("files", "sort", fm::sort_name(g.sort_by));
    config.value().set("files", "descending", on(g.descending));
    config.value().set("files", "hidden", on(g.show_hidden));
    config.value().set("files", "extensions", on(g.extensions));
    config.value().set("files", "columns", fm::column_names(g.columns));
    (void)save_config(config_path(), config.value());
}

/// The ticks of the menu bar, for the looks that have one.
void mark_menu() {
    const auto mark = [](UINT id, bool on) { CheckMenuItem(g.menu, id, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED)); };
    mark(kHidden, g.show_hidden);
    mark(kExtensions, g.extensions);
    for (const fm::View view : fm::kViews) {
        mark(kViewFirst + static_cast<UINT>(view), view == g.view);
    }
    for (UINT i = 0; i < std::size(kColumnTexts); ++i) {
        mark(kSortFirst + i, static_cast<fm::SortBy>(i) == g.sort_by);
    }
    mark(kAscending, !g.descending);
    mark(kDescending, g.descending);
}

bool icon_view() {
    return g.view == fm::View::huge || g.view == fm::View::large || g.view == fm::View::medium;
}

int line_height() {
    TEXTMETRICW metrics = {};
    const wil::unique_hdc_window dc(wil::window_dc(GetDC(g.list), g.list));
    const auto before = wil::SelectObject(dc.get(), ui_font());
    GetTextMetricsW(dc.get(), &metrics);
    return static_cast<int>(metrics.tmHeight);
}

/// The room of one icon with two lines of its name.
SIZE icon_room() {
    const int side = px(fm::picture_size(g.view));
    return {side + px(g.view == fm::View::medium ? 56 : 32), side + px(24) + 2 * line_height()};
}

/// The list in the view chosen. We draw every row and icon ourselves (lists.cpp, draw_icon): in the views without
/// columns the list only needs to know how much room one takes, from an empty image list of that size.
void show_view() {
    static wil::unique_himagelist room;
    const bool details = g.view == fm::View::details;
    const DWORD type = details ? LVS_REPORT : icon_view() ? LVS_ICON : g.view == fm::View::list ? LVS_LIST : LVS_SMALLICON;
    const LONG_PTR style = GetWindowLongPtrW(g.list, GWL_STYLE) & ~static_cast<LONG_PTR>(LVS_TYPEMASK | LVS_OWNERDRAWFIXED);
    wil::unique_himagelist before = std::move(room);
    if (!details) {
        room.reset(ImageList_Create(icon_view() ? px(fm::picture_size(g.view)) : px(24), icon_view() ? px(fm::picture_size(g.view)) : px(is_fluent(current_style()) ? 30 : 20), ILC_COLOR32, 1, 1));
    }
    SetWindowLongPtrW(g.list, GWL_STYLE, style | static_cast<LONG_PTR>(type | (details ? LVS_OWNERDRAWFIXED : 0)));
    ListView_SetImageList(g.list, icon_view() ? room.get() : nullptr, LVSIL_NORMAL);
    ListView_SetImageList(g.list, details ? g.small_icons : room.get(), LVSIL_SMALL);
    if (icon_view()) {
        const SIZE cell = icon_room();
        ListView_SetIconSpacing(g.list, cell.cx, cell.cy);
    } else if (!details) {
        ListView_SetColumnWidth(g.list, 0, px(260));
    }
    SetWindowPos(g.list, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    if (details) { // it asks for the height of a row only when its size changes
        RECT r = {};
        GetWindowRect(g.list, &r);
        SetWindowPos(g.list, nullptr, 0, 0, r.right - r.left + 1, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowPos(g.list, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    InvalidateRect(g.list, nullptr, TRUE);
}

void set_view(fm::View view) {
    if (view == g.view) {
        return;
    }
    const std::vector<std::wstring> keep = selected_shown();
    g.view = view;
    show_view();
    show_rows(keep);
    const int chosen = ListView_GetNextItem(g.list, -1, LVNI_SELECTED);
    ListView_EnsureVisible(g.list, std::max(chosen, 0), FALSE);
    mark_menu();
    save_view();
}

void sort_rows(fm::SortBy by, bool descending) {
    const std::vector<std::wstring> keep = selected_shown();
    g.sort_by = by;
    g.descending = descending;
    show_rows(keep);
    mark_menu();
    save_view();
}

/// Keeps how wide the user made the columns.
void keep_widths() {
    for (std::size_t i = 0; i < g.columns.size(); ++i) {
        g.widths[static_cast<std::size_t>(g.columns[i])] = ListView_GetColumnWidth(g.list, static_cast<int>(i));
    }
}

/// The list gets the columns of g.columns.
void make_columns() {
    // the first one stays: the list view keeps its place for the icon and the name
    while (ListView_DeleteColumn(g.list, 1) != FALSE) {
    }
    for (std::size_t i = 1; i < g.columns.size(); ++i) {
        const auto of = static_cast<std::size_t>(g.columns[i]);
        LVCOLUMNW column = {};
        column.mask = LVCF_WIDTH | LVCF_FMT;
        column.fmt = g.columns[i] == fm::SortBy::size ? LVCFMT_RIGHT : LVCFMT_LEFT;
        column.cx = g.widths[of] > 0 ? g.widths[of] : px(kColumnWidths[of]);
        ListView_InsertColumn(g.list, static_cast<int>(i), &column);
    }
    show_columns();
}

void switch_column(fm::SortBy which) {
    keep_widths();
    if (const auto at = std::find(g.columns.begin(), g.columns.end(), which); at != g.columns.end()) {
        g.columns.erase(at);
    } else {
        g.columns.push_back(which);
        std::sort(g.columns.begin(), g.columns.end());
    }
    make_columns();
    show_rows(selected_shown());
    save_view();
}

/// As wide as its longest text; of a very long folder the first rows are measured.
void fit_column(std::size_t at) {
    if (at >= g.columns.size()) {
        return;
    }
    const wil::unique_hdc_window dc(wil::window_dc(GetDC(g.list), g.list));
    const auto before = wil::SelectObject(dc.get(), ui_font());
    int widest = text_width(dc.get(), t(column_text(g.columns[at]))) + px(30); // and the arrow
    for (std::size_t row = 0; row < std::min<std::size_t>(g.rows.size(), 3000); ++row) {
        if (const fm::Entry* entry = entry_at(row)) {
            widest = std::max(widest, text_width(dc.get(), cell(*entry, static_cast<int>(g.columns[at]))) + px(at == 0 ? 48 : 22));
        }
    }
    ListView_SetColumnWidth(g.list, static_cast<int>(at), std::min(widest, px(900)));
    InvalidateRect(g.list, nullptr, FALSE);
}

std::vector<MenuLine> sort_lines() {
    std::vector<MenuLine> out;
    for (UINT i = 0; i < std::size(kColumnTexts); ++i) {
        out.push_back({std::wstring(t(column_text(static_cast<fm::SortBy>(i)))), kSortFirst + i, static_cast<fm::SortBy>(i) == g.sort_by, {}});
    }
    out.push_back({});
    out.push_back({std::wstring(t(Text::fm_sort_up)), kAscending, !g.descending, {}});
    out.push_back({std::wstring(t(Text::fm_sort_down)), kDescending, g.descending, {}});
    return out;
}

std::vector<MenuLine> view_lines() {
    std::vector<MenuLine> out;
    for (const fm::View view : fm::kViews) {
        out.push_back({std::wstring(t(kViewTexts[static_cast<std::size_t>(view)])), kViewFirst + static_cast<UINT>(view), view == g.view, {}});
    }
    out.push_back({});
    out.push_back({std::wstring(t(Text::fm_v_extensions)), kExtensions, g.extensions, {}});
    out.push_back({std::wstring(t(Text::fm_m_hidden)), kHidden, g.show_hidden, {}});
    return out;
}

void command(UINT id);

/// The menu of the row of column names.
void header_menu(int column, POINT at) {
    std::vector<MenuLine> lines;
    if (column >= 0) {
        g.header_column = column;
        lines.push_back({std::wstring(t(Text::fm_fit)), kFitColumn, false, {}});
    }
    lines.push_back({std::wstring(t(Text::fm_fit_all)), kFitAll, false, {}});
    lines.push_back({});
    for (UINT i = 1; i < std::size(kColumnTexts); ++i) { // the name is always there
        const auto which = static_cast<fm::SortBy>(i);
        lines.push_back({std::wstring(t(column_text(which))), kColumnFirst + i, std::find(g.columns.begin(), g.columns.end(), which) != g.columns.end(), {}});
    }
    lines.push_back({});
    lines.push_back({std::wstring(t(Text::fm_sort)), 0, false, sort_lines()});
    if (const UINT picked = choose(g.main, lines, at.x, at.y); picked != 0) {
        command(picked);
    }
}

/// Where the mark of a chosen row is drawn, in the list's window.
RECT mark_place(int row) {
    RECT r = {};
    if (!icon_view()) {
        ListView_GetItemRect(g.list, row, &r, LVIR_BOUNDS);
        return g.view == fm::View::details ? r : RECT{r.left + px(2), r.top + 1, r.right - px(6), r.bottom - 1};
    }
    ListView_GetItemRect(g.list, row, &r, LVIR_ICON);
    const int side = px(fm::picture_size(g.view)), middle = (r.left + r.right) / 2, across = static_cast<int>(icon_room().cx) / 2 - px(3);
    return {middle - across, r.top - px(1), middle + across, r.top + px(2) + side + px(5) + 2 * line_height() + px(3)};
}

std::wstring lower(std::wstring path) {
    CharLowerBuffW(path.data(), static_cast<DWORD>(path.size()));
    return path;
}

bool is_cut(const fm::Entry& entry) {
    return !g.cut.empty() && in_folder_now() && g.cut.contains(lower(fm::join(g.shown, entry.name)));
}

/// The clipboard changed, by whatever program: cut files are pale in every window, and no longer once they are pasted.
void read_cut() {
    KillTimer(g.main, kCutTimer);
    const auto files = fm::ops::cut_files();
    if (!files) {
        SetTimer(g.main, kCutTimer, 60, nullptr);
        return;
    }
    std::unordered_set<std::wstring> cut;
    for (const std::wstring& path : *files) {
        cut.insert(lower(path));
    }
    if (cut != g.cut) {
        g.cut = std::move(cut);
        InvalidateRect(g.list, nullptr, FALSE);
    }
}

/// One file in a view without columns.
void draw_icon(HDC dc, int row) {
    const fm::Entry* entry = entry_at(static_cast<std::size_t>(row));
    RECT icon = {};
    if (entry == nullptr || !ListView_GetItemRect(g.list, row, &icon, LVIR_ICON)) {
        return;
    }
    const RECT mark = mark_place(row);
    const bool chosen = (ListView_GetItemState(g.list, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
    const std::wstring name = shown_name(*entry);
    const bool cut = is_cut(*entry), pale = entry->hidden || cut;
    const Colour ink = cut ? mix(palette().text, palette().bg, 0.5F) : palette().text;
    const auto before = wil::SelectObject(dc, ui_font());
    int image = 0;
    describe(*entry, image, nullptr);
    if (!icon_view()) {
        list_mark(dc, g.list, row, mark, chosen, true);
        int w = 0, h = 0;
        ImageList_GetIconSize(g.small_icons, &w, &h);
        ImageList_DrawEx(g.small_icons, image, dc, mark.left + px(8), (mark.top + mark.bottom - h) / 2, 0, 0, CLR_NONE, CLR_NONE, static_cast<UINT>(pale ? ILD_TRANSPARENT | ILD_BLEND50 : ILD_TRANSPARENT));
        label(dc, name, {mark.left + px(14) + w, mark.top, mark.right - px(4), mark.bottom}, ink, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        return;
    }
    const int side = px(fm::picture_size(g.view)), middle = (icon.left + icon.right) / 2, across = static_cast<int>(icon_room().cx) / 2 - px(3);
    // the list puts the icon a little under the top of its room
    const RECT box{middle - side / 2, icon.top + px(2), middle - side / 2 + side, icon.top + px(2) + side};
    RECT words{middle - across + px(4), box.bottom + px(5), middle + across - px(4), box.bottom + px(5) + 2 * line_height()};
    list_mark(dc, g.list, row, mark, chosen, false);
    const fm::pictures::Picture* picture = in_folder_now() ? fm::pictures::get(fm::join(g.shown, entry->name), entry->written, side) : nullptr;
    if (picture != nullptr) {
        fm::pictures::draw(dc, *picture, box, pale);
    } else {
        static const wil::com_ptr_nothrow<IImageList> large = [] { // until the picture is there, and for what has none
            wil::com_ptr_nothrow<IImageList> out;
            (void)SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&out));
            return out;
        }();
        int w = 0, h = 0;
        if (large && SUCCEEDED(large->GetIconSize(&w, &h))) {
            ImageList_DrawEx(IImageListToHIMAGELIST(large.get()), image, dc, (box.left + box.right - w) / 2, (box.top + box.bottom - h) / 2, 0, 0, CLR_NONE, CLR_NONE, static_cast<UINT>(pale ? ILD_TRANSPARENT | ILD_BLEND50 : ILD_TRANSPARENT));
        }
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, ink);
    DrawTextW(dc, name.c_str(), static_cast<int>(name.size()), &words, DT_CENTER | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX | DT_END_ELLIPSIS);
}

/// The row the list asks for: an arrow key in an icon view, or a name that was typed.
LRESULT find_row(const NMLVFINDITEMW& ask_for) {
    if (g.rows.empty()) {
        return -1;
    }
    const auto from = static_cast<std::size_t>(std::clamp(ask_for.iStart, 0, static_cast<int>(g.rows.size()) - 1));
    if ((ask_for.lvfi.flags & LVFI_NEARESTXY) != 0) {
        POINT first = {}, next = {};
        std::ptrdiff_t across = 1;
        ListView_GetItemPosition(g.list, 0, &first);
        while (across < static_cast<std::ptrdiff_t>(g.rows.size()) && ListView_GetItemPosition(g.list, static_cast<int>(across), &next) && next.y == first.y) {
            ++across;
        }
        const UINT key = ask_for.lvfi.vkDirection;
        return static_cast<LRESULT>(fm::icon_step(from, key == VK_LEFT ? -1 : key == VK_RIGHT ? 1 : key == VK_UP ? -across : across, g.rows.size()));
    }
    if ((ask_for.lvfi.flags & (LVFI_STRING | LVFI_PARTIAL)) == 0 || ask_for.lvfi.psz == nullptr) {
        return -1;
    }
    std::vector<std::wstring_view> names;
    for (const std::size_t at : g.rows) {
        names.push_back(g.entries[at].name);
    }
    const auto found = fm::starts_with(names, ask_for.lvfi.psz, from);
    return found ? static_cast<LRESULT>(*found) : -1;
}

void begin_naming(int row);

void take_folder(unsigned number) {
    std::optional<Folder> folder;
    {
        const std::lock_guard guard(g.lock);
        if (g.answer && g.answer->number == number && number == g.asked) {
            folder = std::move(g.answer);
            g.answer.reset();
        }
    }
    if (!folder) {
        return; // the user went on: a newer answer is on its way
    }
    if (folder->error != 0) {
        os_error(g.main, tf<Text::fm_cannot_open>(folder->path), folder->error);
        if (folder->path != g.shown) { // a place that could not be entered: stay where the window was
            if (g.tabs[g.tab].back()) {
                show_place();
            }
        }
        return;
    }
    std::vector<std::wstring> keep;
    const bool same = folder->path == g.shown;
    if (same) {
        for (const std::size_t row : selected_rows()) {
            if (const fm::Entry* entry = entry_at(row)) {
                keep.push_back(entry->name);
            }
        }
    } else {
        g.icons.clear(); // drives are keyed by name, and "This PC" has other keys than a folder
        g.types.clear();
        g.own_icons.clear();
        fm::pictures::forget();
        g.watcher = {};
        if (!folder->path.empty() && !is_bin(folder->path)) {
            g.watcher = std::jthread(watch, folder->path, number);
        }
    }
    bool point = !same; // the rows go to what is selected
    if (auto& awaited = g.awaited; same && !awaited.names.empty() && fm::same_folder(awaited.folder, g.shown)) {
        // what a drop puts here comes one after the other; once the user picks something else, that stays picked
        const ULONGLONG waited = GetTickCount64() - awaited.since;
        const std::vector<std::wstring> fresh = fm::arrivals(g.entries, folder->entries, awaited.names, waited < 3000); // a copy may get another name
        if (waited > 600'000 || (!awaited.arrived.empty() && std::set(keep.begin(), keep.end()) != std::set(awaited.arrived.begin(), awaited.arrived.end()))) {
            awaited = {};
        } else if (!fresh.empty()) {
            awaited.arrived.insert(awaited.arrived.end(), fresh.begin(), fresh.end());
            keep = awaited.arrived;
            point = true;
        }
    }
    const bool naming = std::exchange(g.name_next, false) && g.select.size() == 1;
    if (!g.select.empty()) {
        keep = std::exchange(g.select, {});
        point = true;
    }
    const bool other_kind = is_bin(g.shown) != is_bin(folder->path);
    g.shown = std::move(folder->path);
    g.entries = std::move(folder->entries);
    show_content();
    g.bin = std::move(folder->bin);
    if (other_kind) {
        show_columns();
        layout(); // the bar of commands has other buttons
    }
    show_rows(keep);
    const int chosen = ListView_GetNextItem(g.list, -1, LVNI_SELECTED);
    if (point && (chosen >= 0 || !same)) {
        ListView_EnsureVisible(g.list, std::max(chosen, 0), FALSE);
    }
    if (!same) {
        g.awaited = {};
        follow_tree();
    } else if (naming && chosen >= 0 && GetFocus() == g.list) { // not while the user types somewhere else
        begin_naming(chosen);
    }
    InvalidateRect(g.places, nullptr, FALSE); // the mark of where the window is
    ask_disks();                              // and what a copy or a delete left free
}

void open_row(std::size_t row) {
    const fm::Entry* entry = entry_at(row);
    if (entry == nullptr || is_bin(g.shown)) { // what lies in the bin is put back first
        return;
    }
    const std::wstring path = fm::join(g.shown, entry->name);
    if (entry->folder) {
        go(path);
    } else if (!g.pick.empty()) {
        // the window is a picker ("Open with", "Choose another program"): a program is handed back, not started
        const std::wstring kind = fm::extension_of(entry->name);
        if (kind == L"exe" || kind == L"com" || kind == L"bat" || kind == L"cmd") {
            (void)write_file_atomic(g.pick, to_utf8(path));
            PostMessageW(g.main, WM_CLOSE, 0, 0);
        } else {
            MessageBeep(MB_ICONWARNING); // not a program
        }
    } else {
        ShellExecuteW(g.main, nullptr, path.c_str(), nullptr, g.shown.c_str(), SW_SHOWNORMAL);
    }
}

void go_typed() {
    const std::wstring typed = text(g.address);
    if (typed == t(Text::fm_this_pc)) {
        go(std::wstring(fm::kThisPc));
    } else if (typed == t(Text::fm_side_bin)) {
        go(std::wstring(kBinPlace));
    } else if (const auto path = fm::typed_path(typed)) {
        const DWORD attributes = GetFileAttributesW(path->c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            go(fm::parent_of(*path).value_or(std::wstring())); // a file's path: its folder
        } else {
            go(*path);
        }
    } else {
        info(g.main, tf<Text::fm_not_a_path>(typed));
        show_place();
    }
    SetFocus(g.list);
}

// ---- the side panel: places, the user's pinned folders, and the drives with how full they are ----

constexpr wchar_t kPlacesClass[] = L"WinCppFilesPlaces";

std::filesystem::path bookmarks_file() {
    wil::unique_cotaskmem_string roaming;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) {
        return {};
    }
    return std::filesystem::path(roaming.get()) / L"WinCpp" / L"files-bookmarks.txt";
}

void load_bookmarks() {
    const std::filesystem::path file = bookmarks_file();
    const auto bytes = file.empty() ? Result<std::optional<std::string>>(std::optional<std::string>()) : read_file(file);
    if (!bytes || !bytes.value()) {
        return;
    }
    const auto found = fm::parse_bookmarks(*bytes.value());
    g.bookmarks_readable = found.has_value(); // a file of another version is left alone
    if (found) {
        g.bookmarks = *found;
    }
}

/// The folders every user has, read once: their names come from Windows in the user's language.
/// The known folders of the side panel with the names Windows shows for them. Asked from the shell, which takes
/// a quarter of the program's start: read_early() does it beside the making of the window.
std::vector<SideRow> read_places() {
    std::vector<SideRow> out;
    struct Known {
        const KNOWNFOLDERID* id;
        wchar_t glyph;
    };
    const Known known[] = {{&FOLDERID_Profile, L'\xE80F'}, {&FOLDERID_Desktop, L'\xE8FC'}, {&FOLDERID_Downloads, L'\xE896'}, {&FOLDERID_Documents, L'\xE8A5'},
        {&FOLDERID_Pictures, L'\xE91B'}, {&FOLDERID_Music, L'\xE8D6'}, {&FOLDERID_Videos, L'\xE714'}};
    for (const Known& one : known) {
        wil::unique_cotaskmem_string path;
        if (FAILED(SHGetKnownFolderPath(*one.id, 0, nullptr, &path))) {
            continue;
        }
        SHFILEINFOW info = {};
        const bool home = one.id == &FOLDERID_Profile;
        if (!home) {
            SHGetFileInfoW(path.get(), 0, &info, sizeof(info), SHGFI_DISPLAYNAME);
        }
        out.push_back({SideRow::Kind::place, home ? std::wstring(t(Text::fm_m_home)) : info.szDisplayName[0] != 0 ? std::wstring(info.szDisplayName) : std::wstring(fm::leaf_of(path.get())),
            path.get(), one.glyph});
    }
    return out;
}

/// On a thread of its own, begun before the window is made: the known folders are mostly there when the window
/// asks. Where they are not (their names take 30 ms, and a folder moved to a sleeping share far longer), the window
/// does not wait: it is told when they are.
void read_early() {
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    std::vector<SideRow> places = read_places();
    if (com) {
        CoUninitialize();
    }
    HWND to = nullptr;
    {
        const std::lock_guard guard(g.lock);
        g.early = std::move(places);
        g.early_done = true;
        to = g.early_to;
    }
    if (to != nullptr) {
        PostMessageW(to, kPlaces, 0, 0);
    }
}

/// The first question for the system's icon list loads it, for every thread of the program: asked early too. So
/// is the program's own icon, which the window's class wants.
void warm_icons() {
    app_icon();
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    SHFILEINFOW info = {};
    SHGetFileInfoW(L"C:\\", FILE_ATTRIBUTE_DIRECTORY, &info, sizeof(info), SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
    if (com) {
        CoUninitialize();
    }
}

/// The known folders go into the panel: at once where their thread was the quicker, on its message where the
/// window was.
void take_places() {
    {
        const std::lock_guard guard(g.lock);
        if (!g.early_done) {
            g.early_to = g.main;
            return;
        }
        g.places_known = std::move(g.early);
        g.early.clear();
    }
    show_side();
}

/// The rows of the panel from top to bottom, each with its place in it.
void build_side() {
    g.side_rows.clear();
    const auto add = [](SideRow row, int height) {
        row.top = g.side_rows.empty() ? px(4) : g.side_rows.back().top + g.side_rows.back().height;
        row.height = px(height);
        g.side_rows.push_back(std::move(row));
    };
    add({SideRow::Kind::header, std::wstring(t(Text::fm_side_quick)), {}, 0}, 30);
    for (const SideRow& place : g.places_known) {
        add(place, 28);
    }
    add({SideRow::Kind::bin, std::wstring(t(Text::fm_side_bin)), {}, L'\xE74D'}, 28);
    add({SideRow::Kind::place, std::wstring(t(Text::fm_this_pc)), std::wstring(fm::kThisPc), L'\xE7F4'}, 28);
    for (const std::wstring& folder : g.bookmarks) {
        SideRow row{SideRow::Kind::place, std::wstring(fm::leaf_of(folder)), folder, L'\xE8B7'};
        row.pinned = true;
        add(std::move(row), 28);
    }
    add({SideRow::Kind::header, std::wstring(t(Text::fm_side_drives)), {}, 0}, 30);
    for (std::size_t i = 0; i < g.disks.size(); ++i) {
        const Disk& disk = g.disks[i];
        SideRow row{SideRow::Kind::disk, fm::drive_title(disk.root, disk.label, t(disk.network ? Text::fm_side_net : Text::fm_side_disk)), disk.root, disk.network ? L'\xE8CE' : L'\xEDA2'};
        row.disk = i;
        add(std::move(row), disk.size != 0 ? 50 : 28); // an empty card reader has no size to show
    }
    add({SideRow::Kind::map, std::wstring(t(Text::fm_side_map)), {}, L'\xE710'}, 30);
    const int all = g.side_rows.back().top + g.side_rows.back().height + px(6);
    g.side_scroll = std::clamp(g.side_scroll, 0, std::max(all - static_cast<int>(client(g.places).cy), 0));
}

int side_height() {
    return g.side_rows.empty() ? 0 : g.side_rows.back().top + g.side_rows.back().height + px(6);
}

std::optional<std::size_t> side_row_at(int y) {
    y += g.side_scroll;
    for (std::size_t i = 0; i < g.side_rows.size(); ++i) {
        if (g.side_rows[i].kind != SideRow::Kind::header && y >= g.side_rows[i].top && y < g.side_rows[i].top + g.side_rows[i].height) {
            return i;
        }
    }
    return std::nullopt;
}

/// The panel takes the height its rows need and the tree what is left under it. Where that is too little for a
/// tree, the panel has the whole side and scrolls.
void place_side(int x, int y, int width, int height) {
    const bool both = height - side_height() >= px(160);
    const int panel = both ? side_height() : height;
    place(g.places, x, y, width, panel);
    ShowWindow(g.tree, both ? SW_SHOW : SW_HIDE);
    place(g.tree, x, y + panel, width, std::max(height - panel, 0));
    g.side_scroll = std::clamp(g.side_scroll, 0, std::max(side_height() - panel, 0));
}

void show_side() {
    build_side();
    layout();
    InvalidateRect(g.places, nullptr, FALSE);
}

void ask_disks() {
    SideJob job;
    job.disks = true;
    if (g.disks.empty()) { // nothing to show yet: the drives of this PC first
        job.quick = true;
        side_ask(job);
        job.quick = false;
    }
    side_ask(std::move(job));
}

void change_bookmark(const std::wstring& folder, bool on) {
    std::vector<std::wstring> folders = g.bookmarks;
    const bool changed = on ? fm::add_bookmark(folders, folder) : fm::remove_bookmark(folders, folder);
    const std::filesystem::path file = bookmarks_file();
    if (!changed || !g.bookmarks_readable || file.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (write_file_atomic(file, fm::format_bookmarks(folders))) {
        g.bookmarks = std::move(folders);
        show_side();
    }
}

void paint_side(HDC dc, const RECT& all) {
    const Palette& p = palette();
    const bool fluent = is_fluent(current_style());
    fill(dc, all, p.bg);
    const int right = all.right - px(8);
    for (std::size_t i = 0; i < g.side_rows.size(); ++i) {
        const SideRow& row = g.side_rows[i];
        const int top = row.top - g.side_scroll;
        if (top + row.height <= all.top || top >= all.bottom) {
            continue;
        }
        const HGDIOBJ before = SelectObject(dc, row.kind == SideRow::Kind::header ? g.small_font.get() : ui_font());
        if (row.kind == SideRow::Kind::header) {
            label(dc, row.label, {px(16), top + px(6), right, top + row.height}, p.dim, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(dc, before);
            continue;
        }
        const bool goes = row.kind == SideRow::Kind::place || row.kind == SideRow::Kind::disk;
        const bool current = row.kind == SideRow::Kind::bin ? is_bin(g.shown) : goes && (row.path.empty() ? g.shown.empty() : in_folder_now() && fm::same_folder(row.path, g.shown));
        const RECT back = {px(6), top + px(1), right, top + row.height - px(1)};
        if (current || g.side_hot == i) {
            round_rect(dc, back, fluent ? px(8) : 0, current ? p.active : p.hover);
        }
        if (current) {
            const int mark = px(16);
            round_rect(dc, {px(6), top + (row.height - mark) / 2, px(9), top + (row.height + mark) / 2}, fluent ? px(3) : 0, p.accent);
        }
        const int line = px(26);
        glyph(dc, std::wstring_view(&row.glyph, 1), {px(14), top + px(1), px(38), top + px(1) + line}, current ? p.accent : p.text, 11);
        label(dc, row.label, {px(44), top + px(1), right - px(6), top + px(1) + line}, p.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (row.kind == SideRow::Kind::disk && row.disk < g.disks.size() && g.disks[row.disk].size != 0) {
            const Disk& disk = g.disks[row.disk];
            const double used = fm::used_share(disk.size, disk.free_bytes);
            const RECT track = {px(44), top + px(27), right - px(8), top + px(31)};
            round_rect(dc, track, fluent ? px(4) : 0, mix(p.bg, p.dim, 0.3F));
            RECT filled = track;
            filled.right = track.left + std::max(static_cast<int>((track.right - track.left) * used), used > 0 ? px(3) : 0);
            round_rect(dc, filled, fluent ? px(4) : 0, used > 0.9 ? kBad : p.accent);
            SelectObject(dc, g.small_font.get());
            label(dc, tf<Text::fm_free_of>(mft::human_size(disk.free_bytes), mft::human_size(disk.size)), {px(44), top + px(32), right - px(6), top + px(48)}, p.dim,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
        SelectObject(dc, before);
    }
    if (const int rows = side_height(), seen = all.bottom - all.top; rows > seen && seen > 0) { // where the panel is in its rows
        const int knob = std::max(seen * seen / rows, px(24)), at = (seen - knob) * g.side_scroll / (rows - seen);
        round_rect(dc, {all.right - px(5), at, all.right - px(2), at + knob}, fluent ? px(3) : 0, mix(p.bg, p.dim, 0.5F));
    }
}

void go(const std::wstring& path);

void side_click(std::size_t index) {
    const SideRow row = g.side_rows[index]; // a copy: going somewhere rebuilds the rows
    switch (row.kind) {
    case SideRow::Kind::place:
    case SideRow::Kind::disk:
        go(row.path);
        break;
    case SideRow::Kind::bin:
        go(std::wstring(kBinPlace));
        break;
    case SideRow::Kind::map:
        if (WNetConnectionDialog(g.main, RESOURCETYPE_DISK) == NO_ERROR) { // Windows' own box; anything else: nothing was connected
            ask_disks();
        }
        break;
    case SideRow::Kind::header:
        break;
    }
}

LRESULT CALLBACK places_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, paint_side);
        return 0;
    case WM_MOUSEMOVE: {
        const auto hot = side_row_at(GET_Y_LPARAM(lp));
        if (hot != g.side_hot) {
            g.side_hot = hot;
            InvalidateRect(h, nullptr, FALSE);
        }
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g.side_hot) {
            g.side_hot.reset();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (const auto row = side_row_at(GET_Y_LPARAM(lp))) {
            side_click(*row);
        }
        return 0;
    case WM_RBUTTONUP:
        if (const auto row = side_row_at(GET_Y_LPARAM(lp)); row && g.side_rows[*row].pinned) {
            const std::wstring folder = g.side_rows[*row].path;
            const std::wstring labels[] = {std::wstring(t(Text::fm_side_unpin))};
            POINT at{};
            GetCursorPos(&at);
            if (pick(g.main, labels, std::nullopt, at.x, at.y)) {
                change_bookmark(folder, false);
            }
        }
        return 0;
    case WM_MOUSEWHEEL: {
        const int most = std::max(side_height() - static_cast<int>(client(h).cy), 0);
        const int to = std::clamp(g.side_scroll - GET_WHEEL_DELTA_WPARAM(wp) * px(30) / WHEEL_DELTA, 0, most);
        if (to != g.side_scroll) {
            g.side_scroll = to;
            g.side_hot.reset();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

// ---- commands ----

/// What was done last, newest at the end, for Ctrl+Z. Kept per window, and gone with it.
std::vector<std::vector<fm::Done>> g_steps;

// ---- "This PC": the user's folders and the drives as tiles, as Windows shows them ----

constexpr wchar_t kHomeClass[] = L"WinCppFilesHome";

struct HomeTile {
    enum class Kind { header, folder, disk } kind = Kind::folder;
    std::wstring label, path;
    wchar_t glyph = 0;
    std::size_t disk = 0; // of g.disks
    RECT at{};            // in the view, before scrolling
};

/// The tiles for a view `width` wide: a heading, then its tiles in rows, for the folders, the drives of the machine
/// and the network drives.
std::vector<HomeTile> home_tiles(int width) {
    std::vector<HomeTile> out;
    const int pad = px(20), gap = px(8);
    int x = pad, y = px(8), row = 0;
    const auto heading = [&](Text name) {
        y += row;
        out.push_back({HomeTile::Kind::header, std::wstring(t(name)), {}, 0, 0, RECT{pad, y, std::max(width - pad, pad), y + px(36)}});
        y += px(36);
        x = pad;
        row = 0;
    };
    const auto tile = [&](HomeTile one, int wide, int high) {
        if (x > pad && x + wide > width - pad) { // the next row
            x = pad;
            y += row;
        }
        one.at = RECT{x, y, x + wide, y + high};
        out.push_back(std::move(one));
        x += wide + gap;
        row = high + gap;
    };
    heading(Text::fm_home_folders);
    for (const SideRow& place : g.places_known) {
        tile({HomeTile::Kind::folder, place.label, place.path, place.glyph, 0, {}}, px(200), px(52));
    }
    for (const bool network : {false, true}) {
        bool any = false;
        for (std::size_t i = 0; i < g.disks.size(); ++i) {
            const Disk& disk = g.disks[i];
            if (disk.network != network) {
                continue;
            }
            if (!any) {
                heading(network ? Text::fm_home_network : Text::fm_home_drives);
                any = true;
            }
            tile({HomeTile::Kind::disk, fm::drive_title(disk.root, disk.label, t(network ? Text::fm_side_net : Text::fm_side_disk)), disk.root, network ? L'\xE8CE' : L'\xEDA2', i, {}},
                px(270), px(76));
        }
    }
    return out;
}

int home_height(const std::vector<HomeTile>& tiles) {
    LONG low = 0;
    for (const HomeTile& one : tiles) {
        low = std::max(low, one.at.bottom);
    }
    return static_cast<int>(low) + px(16);
}

std::optional<std::size_t> home_tile_at(const std::vector<HomeTile>& tiles, POINT at) {
    at.y += g.home_scroll;
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        if (tiles[i].kind != HomeTile::Kind::header && PtInRect(&tiles[i].at, at)) {
            return i;
        }
    }
    return std::nullopt;
}

void paint_home(HDC dc, const RECT& all) {
    const Palette& p = palette();
    const bool fluent = is_fluent(current_style());
    fill(dc, all, p.bg);
    const std::vector<HomeTile> tiles = home_tiles(all.right - all.left);
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        const HomeTile& one = tiles[i];
        RECT r = one.at;
        OffsetRect(&r, 0, -g.home_scroll);
        if (r.bottom <= all.top || r.top >= all.bottom) {
            continue;
        }
        const HGDIOBJ before = SelectObject(dc, ui_font());
        if (one.kind == HomeTile::Kind::header) {
            label(dc, one.label, {r.left, r.top + px(8), r.right, r.bottom}, p.dim, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            fill(dc, {r.left, r.bottom - px(4), r.right, r.bottom - px(4) + 1}, p.line);
            SelectObject(dc, before);
            continue;
        }
        const bool chosen = g.home_chosen == i;
        if (chosen || g.home_hot == i) {
            round_rect(dc, r, fluent ? px(8) : 0, chosen ? p.active : p.hover);
        }
        const int text = r.left + px(56);
        if (one.kind == HomeTile::Kind::folder) {
            glyph(dc, std::wstring_view(&one.glyph, 1), {r.left, r.top, text, r.bottom}, p.accent, 18);
            label(dc, one.label, {text, r.top, r.right - px(8), r.bottom}, p.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        } else {
            glyph(dc, std::wstring_view(&one.glyph, 1), {r.left, r.top, text, r.bottom}, p.text, 22);
            label(dc, one.label, {text, r.top + px(8), r.right - px(8), r.top + px(30)}, p.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            if (one.disk < g.disks.size() && g.disks[one.disk].size != 0) { // an empty card reader has no size to show
                const Disk& disk = g.disks[one.disk];
                const double used = fm::used_share(disk.size, disk.free_bytes);
                const RECT track = {text, r.top + px(34), r.right - px(14), r.top + px(46)};
                round_rect(dc, track, fluent ? px(3) : 0, mix(p.bg, p.dim, 0.3F));
                RECT filled = track;
                filled.right = track.left + std::max(static_cast<int>((track.right - track.left) * used), used > 0 ? px(3) : 0);
                round_rect(dc, filled, fluent ? px(3) : 0, used > 0.9 ? kBad : p.accent);
                SelectObject(dc, g.small_font.get());
                label(dc, tf<Text::fm_free_of>(mft::human_size(disk.free_bytes), mft::human_size(disk.size)), {text, r.top + px(50), r.right - px(8), r.top + px(68)}, p.dim,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            }
        }
        SelectObject(dc, before);
    }
    if (const int rows = home_height(tiles), seen = all.bottom - all.top; rows > seen && seen > 0) { // where the view is in its tiles
        const int knob = std::max(seen * seen / rows, px(24)), at = (seen - knob) * g.home_scroll / (rows - seen);
        round_rect(dc, {all.right - px(6), at, all.right - px(2), at + knob}, fluent ? px(3) : 0, mix(p.bg, p.dim, 0.5F));
    }
}

/// "This PC" shows its tiles, every other place the list.
void show_content() {
    const bool home = g.shown.empty();
    if ((IsWindowVisible(g.home) != FALSE) != home) {
        g.home_chosen.reset();
        g.home_hot.reset();
        g.home_scroll = 0;
        ShowWindow(g.home, home ? SW_SHOW : SW_HIDE);
        ShowWindow(g.list, home ? SW_HIDE : SW_SHOW);
    }
}

LRESULT CALLBACK home_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    const auto tiles = [h] { return home_tiles(static_cast<int>(client(h).cx)); };
    const auto open = [](const HomeTile& one) {
        const std::wstring path = one.path; // a copy: going there makes the tiles anew
        go(path);
    };
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, paint_home);
        return 0;
    case WM_SIZE:
        g.home_scroll = std::clamp(g.home_scroll, 0, std::max(home_height(tiles()) - static_cast<int>(client(h).cy), 0));
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        const auto hot = home_tile_at(tiles(), POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hot != g.home_hot) {
            g.home_hot = hot;
            InvalidateRect(h, nullptr, FALSE);
        }
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g.home_hot) {
            g.home_hot.reset();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        SetFocus(h);
        g.home_chosen = home_tile_at(tiles(), POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDBLCLK: {
        const std::vector<HomeTile> all = tiles();
        if (const auto at = home_tile_at(all, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)})) {
            open(all[*at]);
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        const std::vector<HomeTile> all = tiles();
        const auto at = home_tile_at(all, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (!at) {
            return 0;
        }
        const HomeTile one = all[*at];
        const bool pinned = std::any_of(g.bookmarks.begin(), g.bookmarks.end(), [&one](const std::wstring& folder) { return fm::same_folder(folder, one.path); });
        std::vector<std::wstring> labels = {std::wstring(t(Text::fm_m_open)), std::wstring(t(Text::fm_m_new_tab))};
        if (!pinned) {
            labels.emplace_back(t(Text::fm_side_pin));
        }
        labels.emplace_back(t(Text::fm_m_properties));
        POINT where{};
        GetCursorPos(&where);
        const auto picked = pick(g.main, labels, std::nullopt, where.x, where.y);
        if (!picked) {
            return 0;
        }
        const std::wstring& what = labels[*picked];
        if (what == t(Text::fm_m_open)) {
            open(one);
        } else if (what == t(Text::fm_m_new_tab)) {
            g.tabs.emplace_back(one.path);
            switch_tab(g.tabs.size() - 1);
        } else if (what == t(Text::fm_side_pin)) {
            change_bookmark(one.path, true);
        } else {
            fm::ops::properties(g.main, one.path);
        }
        return 0;
    }
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_KEYDOWN: {
        // the arrows walk the tiles in their order, Enter opens the chosen one
        const std::vector<HomeTile> all = tiles();
        std::vector<std::size_t> real;
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i].kind != HomeTile::Kind::header) {
                real.push_back(i);
            }
        }
        if (real.empty()) {
            return 0;
        }
        const auto now = std::find(real.begin(), real.end(), g.home_chosen.value_or(all.size()));
        if (wp == VK_RETURN && now != real.end()) {
            open(all[*now]);
        } else if (wp == VK_RIGHT || wp == VK_DOWN) {
            g.home_chosen = now == real.end() ? real.front() : now + 1 != real.end() ? *(now + 1) : *now;
        } else if (wp == VK_LEFT || wp == VK_UP) {
            g.home_chosen = now == real.end() || now == real.begin() ? real.front() : *(now - 1);
        }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const int most = std::max(home_height(tiles()) - static_cast<int>(client(h).cy), 0);
        const int to = std::clamp(g.home_scroll - GET_WHEEL_DELTA_WPARAM(wp) * px(40) / WHEEL_DELTA, 0, most);
        if (to != g.home_scroll) {
            g.home_scroll = to;
            g.home_hot.reset();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

void remember(std::vector<fm::Done> step) {
    if (step.empty()) {
        return;
    }
    if (g_steps.size() >= 30) {
        g_steps.erase(g_steps.begin());
    }
    g_steps.push_back(std::move(step));
}

void undo() {
    if (g_steps.empty()) {
        info(g.main, t(Text::fm_undo_nothing));
        return;
    }
    const std::vector<fm::Done> step = std::move(g_steps.back());
    g_steps.pop_back();
    if (!fm::can_undo(step)) {
        const bool deleted = std::any_of(step.begin(), step.end(), [](const fm::Done& done) { return done.kind == fm::Done::Kind::removed; });
        info(g.main, t(deleted ? Text::fm_undo_deleted : Text::fm_undo_overwrote));
        return;
    }
    std::vector<std::wstring> to_bin;
    for (const fm::Back& back : fm::undo_of(step)) {
        if (GetFileAttributesW(back.path.c_str()) == INVALID_FILE_ATTRIBUTES) {
            continue; // gone or renamed since: nothing of ours is left to take back
        }
        if (back.kind == fm::Back::Kind::rename) {
            fm::ops::rename(g.main, back.path, back.target);
        } else if (back.kind == fm::Back::Kind::move) {
            fm::ops::move_into(g.main, back.path, back.target);
        } else {
            to_bin.push_back(back.path);
        }
    }
    if (!to_bin.empty()) {
        fm::ops::remove(g.main, to_bin, false); // the Recycle Bin: a copy changed since is not lost
    }
    reload();
}

/// Once the folder is read again, these are selected and the list goes to them; `name_it`: and the name of the one
/// new thing is typed where it stands. Nothing when the window has gone to another folder meanwhile.
void show_new(const std::wstring& folder, std::vector<std::wstring> names, bool name_it) {
    if (in_folder_now() && fm::same_folder(folder, g.shown) && fm::same_folder(g.tabs[g.tab].current(), g.shown)) {
        g.select = std::move(names);
        g.name_next = name_it;
    }
    reload();
}

/// One archive packed or unpacked, as the worker hands it back.
struct Packed {
    DWORD code = 0;
    std::wstring about; // the archive, for a message
    std::vector<fm::Done> step;
};
bool g_packing = false;

/// Runs the work on a thread of its own: a big archive takes minutes, and the window stays usable meanwhile.
/// `work` gives 0 or an error code; `made` is what it leaves behind, for undo.
void pack(std::function<DWORD(fm::zip::Progress&)> work, std::wstring heading, std::wstring archive, std::wstring made, fm::Done::Kind kind) {
    if (g_packing) {
        info(g.main, t(Text::fm_zip_busy));
        return;
    }
    g_packing = true;
    const auto progress = std::make_shared<fm::zip::Progress>();
    fm::packbox::open(std::move(heading), progress);
    std::thread([main = g.main, work = std::move(work), progress, archive = std::move(archive), made = std::move(made), kind]() mutable {
        auto result = std::make_unique<Packed>();
        result->code = work(*progress);
        result->about = std::move(archive);
        result->step.push_back({kind, {}, std::move(made)});
        if (PostMessageW(main, kPacked, 0, reinterpret_cast<LPARAM>(result.get()))) {
            (void)result.release(); // the window deletes it
        }
    }).detach();
}

bool exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::vector<std::wstring> selected_names() {
    std::vector<std::wstring> names;
    for (const std::size_t row : selected_rows()) {
        if (const fm::Entry* entry = entry_at(row)) {
            names.push_back(entry->name);
        }
    }
    return names;
}

void zip_selected() {
    const std::vector<std::wstring> names = selected_names();
    if (names.empty() || !in_folder_now()) {
        return;
    }
    const std::wstring name = fm::free_name(fm::zip_stem(names, g.shown) + L".zip", [](const std::wstring& candidate) { return exists(fm::join(g.shown, candidate)); });
    const std::wstring zip = fm::join(g.shown, name);
    // our own writer: it packs the files on every core at once
    pack([folder = g.shown, names, zip](fm::zip::Progress& progress) { return fm::zip::pack(folder, names, zip, &progress); }, tf<Text::fm_zip_packing>(name), zip, zip, fm::Done::Kind::copied);
}

void unzip_selected() {
    const std::vector<std::wstring> names = selected_names();
    if (names.size() != 1 || !in_folder_now()) {
        return;
    }
    if (g_packing) { // before a folder is made for it
        info(g.main, t(Text::fm_zip_busy));
        return;
    }
    // into a folder of its own, named after the archive: its files never land among those already here
    const std::wstring name = fm::free_name(fm::stem_of(names.front()), [](const std::wstring& candidate) { return exists(fm::join(g.shown, candidate)); });
    const std::wstring into = fm::join(g.shown, name);
    if (!CreateDirectoryW(into.c_str(), nullptr)) {
        os_error(g.main, into, GetLastError());
        return;
    }
    const std::wstring zip = fm::join(g.shown, names.front());
    pack([zip, into](fm::zip::Progress& progress) { return fm::zip::unpack(zip, into, &progress); }, tf<Text::fm_zip_unpacking>(names.front()), zip, into, fm::Done::Kind::made);
}

RECT rows_area();

// A name is typed where the file stands: an edit box over it, for Rename and for what was just made. The virtual
// list has one of its own, but not where we draw the names.
struct {
    HWND edit = nullptr;
    std::wstring folder, name; // of the file
} g_naming;

/// Where the box goes: over the row's name, as wide as what is typed in it.
RECT name_place(int row) {
    const wil::unique_hdc_window dc(GetDC(g.list));
    const auto font = wil::SelectObject(dc.get(), ui_font());
    const int high = line_height() + px(4), wide = text_width(dc.get(), text(g_naming.edit)) + px(28);
    const RECT mark = mark_place(row), area = rows_area();
    RECT out = {};
    if (icon_view()) {
        const int middle = (mark.left + mark.right) / 2, across = std::clamp(wide, px(60), std::max(static_cast<int>(mark.right - mark.left), px(160)));
        out = {middle - across / 2, mark.top + px(4) + px(fm::picture_size(g.view)), middle + (across + 1) / 2, 0};
    } else {
        RECT name = {};
        int left = mark.left + px(8);
        if (g.view == fm::View::details && ListView_GetItemRect(g.list, row, &name, LVIR_LABEL)) {
            left = name.left + (is_fluent(current_style()) ? px(6) : 0) - px(3);
        } else {
            int w = 0, h = 0;
            ImageList_GetIconSize(g.small_icons, &w, &h);
            left += w + px(1);
        }
        out = {left, (mark.top + mark.bottom - high) / 2, left + std::max(wide, px(120)), 0};
    }
    out.right = std::min(out.right, area.right - px(4));
    out.bottom = out.top + high;
    return out;
}

/// Keeps the box on its file when the rows moved. It goes when the file is no longer there.
void follow_name() {
    if (g_naming.edit == nullptr) {
        return;
    }
    if (g.shown == g_naming.folder) {
        for (std::size_t row = 0; row < g.rows.size(); ++row) {
            if (g.entries[g.rows[row]].name == g_naming.name) {
                RECT at = name_place(static_cast<int>(row));
                const RECT area = rows_area();
                const bool seen = at.top >= area.top - px(4) && at.bottom <= area.bottom + px(4);
                MapWindowPoints(g.list, g.main, reinterpret_cast<POINT*>(&at), 2);
                SetWindowPos(g_naming.edit, HWND_TOP, at.left, at.top, at.right - at.left, at.bottom - at.top, SWP_NOACTIVATE | (seen ? SWP_SHOWWINDOW : 0U));
                return;
            }
        }
    }
    const HWND edit = std::exchange(g_naming.edit, nullptr); // first: losing the focus must not rename anything
    DestroyWindow(edit);
}

/// The box goes; with `keep` the file gets the name typed.
void end_naming(bool keep) {
    const HWND edit = std::exchange(g_naming.edit, nullptr);
    if (edit == nullptr) {
        return;
    }
    const bool focused = GetFocus() == edit;
    std::wstring name = text(edit);
    const std::wstring folder = g_naming.folder, old_name = g_naming.name;
    DestroyWindow(edit);
    if (focused) {
        SetFocus(g.list);
    }
    name.erase(0, std::min(name.find_first_not_of(L' '), name.size()));
    while (name.ends_with(L' ')) {
        name.pop_back();
    }
    if (!keep || name.empty() || name == old_name) {
        return;
    }
    if (const auto problem = fm::name_problem(name)) {
        info(g.main, t(*problem));
        return;
    }
    if (fm::ops::rename(g.main, fm::join(folder, old_name), name)) {
        remember({{fm::Done::Kind::renamed, fm::join(folder, old_name), fm::join(folder, name)}});
        show_new(folder, {name}, false);
    }
}

LRESULT CALLBACK naming_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) {
        end_naming(wp == VK_RETURN);
        return 0;
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB)) {
        return 0; // no beep
    }
    if (msg == WM_KILLFOCUS && g_naming.edit == h) {
        const LRESULT result = DefSubclassProc(h, msg, wp, lp);
        PostMessageW(g.main, kNamed, 0, reinterpret_cast<LPARAM>(h)); // not from in here: a rename may ask something
        return result;
    }
    if (msg == WM_MOUSEWHEEL) {
        return SendMessageW(g.list, msg, wp, lp);
    }
    return DefSubclassProc(h, msg, wp, lp);
}

void begin_naming(int row) {
    end_naming(true);
    const fm::Entry* entry = entry_at(static_cast<std::size_t>(row));
    if (entry == nullptr || !in_folder_now()) {
        return;
    }
    ListView_EnsureVisible(g.list, row, FALSE);
    g_naming.folder = g.shown;
    g_naming.name = entry->name;
    g_naming.edit = ctl(g.main, L"EDIT", entry->name, WS_BORDER | WS_CLIPSIBLINGS | ES_AUTOHSCROLL, 0, kNamingId);
    if (g_naming.edit == nullptr) {
        return;
    }
    SendMessageW(g_naming.edit, EM_LIMITTEXT, 255, 0);
    SetWindowSubclass(g_naming.edit, naming_proc, 1, 0);
    follow_name();
    const std::size_t stem = entry->folder ? entry->name.size() : fm::stem_of(entry->name).size(); // the ending is seldom meant
    SetFocus(g_naming.edit);
    SendMessageW(g_naming.edit, EM_SETSEL, 0, static_cast<LPARAM>(stem));
}

void rename_selected() {
    if (const std::vector<std::size_t> picked = selected_rows(); picked.size() == 1 && in_folder_now()) {
        begin_naming(static_cast<int>(picked[0]));
    }
}

void make_new(const fm::NewKind& kind) {
    if (!in_folder_now()) {
        return;
    }
    if (const auto made = fm::ops::make_new(g.main, g.shown, kind, false)) {
        remember({{fm::Done::Kind::made, {}, *made}});
        SetFocus(g.list);
        show_new(g.shown, {std::wstring(fm::leaf_of(*made))}, true);
    }
}

void copy_paths() {
    std::wstring all;
    for (const std::wstring& path : selected_paths()) {
        all += (all.empty() ? L"" : L"\r\n") + path;
    }
    if (all.empty() || !OpenClipboard(g.main)) {
        return;
    }
    const auto close = wil::scope_exit([] { CloseClipboard(); });
    EmptyClipboard();
    const std::size_t bytes = (all.size() + 1) * sizeof(wchar_t);
    wil::unique_hglobal memory(GlobalAlloc(GMEM_MOVEABLE, bytes));
    if (void* to = memory ? GlobalLock(memory.get()) : nullptr) {
        std::memcpy(to, all.c_str(), bytes);
        GlobalUnlock(memory.get());
        if (SetClipboardData(CF_UNICODETEXT, memory.get()) != nullptr) {
            memory.release(); // the clipboard owns it now
        }
    }
}

// ---- the Recycle Bin ----

std::vector<fm::bin::Item> selected_bin() {
    std::vector<fm::bin::Item> out;
    for (const std::size_t row : selected_rows()) {
        const fm::Entry* entry = entry_at(row);
        const auto item = entry == nullptr ? g.bin.end() : std::find_if(g.bin.begin(), g.bin.end(), [entry](const fm::bin::Item& one) { return bin_entry(one) == *entry; });
        if (item != g.bin.end()) {
            out.push_back(*item);
        }
    }
    return out;
}

/// The bin's icon on a desktop shows whether something is in it: whoever draws one hears that it changed.
void tell_shell() {
    for (const std::filesystem::path& folder : fm::bin::folders()) {
        SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, folder.c_str(), nullptr);
    }
}

void bin_restore() {
    std::size_t failed = 0;
    std::wstring first;
    for (const fm::bin::Item& item : selected_bin()) {
        if (const auto done = fm::bin::restore(item); !done) {
            first = failed++ == 0 ? done.error().message : first;
        }
    }
    tell_shell();
    reload();
    if (failed != 0) {
        info(g.main, tf<Text::fm_bin_not_restored>(failed, first));
    }
}

void bin_delete() {
    const std::vector<fm::bin::Item> picked = selected_bin();
    if (picked.empty() || !confirm(g.main, tf<Text::fm_bin_ask_delete>(picked.size()))) {
        return;
    }
    std::size_t failed = 0;
    std::wstring first;
    {
        const HCURSOR before = SetCursor(LoadCursorW(nullptr, IDC_WAIT)); // a folder of many files takes a moment
        for (const fm::bin::Item& item : picked) {
            if (const auto done = fm::bin::destroy(item); !done) {
                first = failed++ == 0 ? done.error().message : first;
            }
        }
        SetCursor(before);
    }
    tell_shell();
    reload();
    if (failed != 0) {
        info(g.main, tf<Text::fm_bin_not_deleted>(failed, first));
    }
}

void bin_empty() {
    if (!g.bin.empty() && confirm(g.main, tf<Text::fm_bin_ask_empty>(g.bin.size()))) {
        SHEmptyRecycleBinW(g.main, nullptr, SHERB_NOCONFIRMATION); // Windows' own: every drive, with its progress
        reload();
    }
}

void command(UINT id) {
    const std::vector<std::wstring> paths = selected_paths();
    const bool in_folder = in_folder_now(); // "This PC" lists drives: nothing there is cut, renamed or deleted
    if (id >= kFirstTabId && id < kFirstTabId + g.tabs.size()) {
        switch_tab(id - kFirstTabId);
        return;
    }
    switch (id) {
    case kOpenWith:
        if (paths.size() == 1 && in_folder) {
            fm::ops::open_with(g.main, paths.front());
        }
        break;
    case kPlusId:
    case kNewTab:
        // a new tab starts where this one is, as a second look at the same folder
        g.tabs.insert(g.tabs.begin() + static_cast<std::ptrdiff_t>(g.tab) + 1, fm::History(g.tabs[g.tab].current()));
        switch_tab(g.tab + 1);
        break;
    case kCloseTab:
        if (g.tabs.size() == 1) {
            DestroyWindow(g.main); // the last tab takes the window with it
            break;
        }
        g.tabs.erase(g.tabs.begin() + static_cast<std::ptrdiff_t>(g.tab));
        switch_tab(fm::after_close(g.tab, g.tab, g.tabs.size() + 1));
        break;
    case kNextTab:
        switch_tab((g.tab + 1) % g.tabs.size());
        break;
    case kBackId:
    case kBack:
        if (g.tabs[g.tab].back()) {
            set_text(g.filter, L"");
            show_place();
            reload();
        }
        break;
    case kForwardId:
    case kForward:
        if (g.tabs[g.tab].forward()) {
            set_text(g.filter, L"");
            show_place();
            reload();
        }
        break;
    case kUpId:
    case kUp:
        if (const auto parent = is_bin(g.tabs[g.tab].current()) ? std::nullopt : fm::parent_of(g.tabs[g.tab].current())) {
            go(*parent);
        }
        break;
    case kThisPc:
        go(std::wstring(fm::kThisPc));
        break;
    case kPin: {
        const std::vector<std::size_t> rows = selected_rows();
        const fm::Entry* entry = rows.size() == 1 ? entry_at(rows.front()) : nullptr;
        if (!in_folder) {
            break;
        }
        change_bookmark(entry != nullptr && entry->folder ? fm::join(g.shown, entry->name) : g.shown, true);
        break;
    }
    case kHome: {
        wil::unique_cotaskmem_string profile;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &profile))) {
            go(profile.get());
        }
        break;
    }
    case kRefresh:
        reload();
        break;
    case kMoreId: {
        RECT at = {};
        GetWindowRect(g.more, &at);
        popup(more_menu(), g.main, at.left, at.bottom + px(2));
        break;
    }
    case kHidden:
        g.show_hidden = !g.show_hidden;
        show_rows(selected_shown());
        mark_menu();
        save_view();
        break;
    case kExtensions:
        g.extensions = !g.extensions;
        InvalidateRect(g.list, nullptr, FALSE);
        mark_menu();
        save_view();
        break;
    case kSortMenu:
    case kViewMenu: {
        RECT at = {};
        GetWindowRect(g.view_tools[id == kViewMenu ? 1 : 0], &at);
        if (const UINT picked = choose(g.main, id == kViewMenu ? view_lines() : sort_lines(), at.left, at.bottom + px(2)); picked != 0) {
            command(picked);
        }
        break;
    }
    case kAscending:
    case kDescending:
        sort_rows(g.sort_by, id == kDescending);
        break;
    case kFitColumn:
        fit_column(static_cast<std::size_t>(g.header_column));
        break;
    case kFitAll:
        for (std::size_t i = 0; i < g.columns.size(); ++i) {
            fit_column(i);
        }
        break;
    case kOpen:
        if (const std::vector<std::size_t> picked = selected_rows(); picked.size() == 1) {
            open_row(picked[0]);
        }
        break;
    case kNewFolder:
        make_new({fm::NewKind::What::folder, {}, {}, {}, {}});
        break;
    case kNewMenu: {
        if (!in_folder) {
            break;
        }
        RECT at = {};
        GetWindowRect(g.tools[0], &at);
        if (IsWindowVisible(g.tools[0]) == FALSE) { // from the menu bar of the other looks
            GetWindowRect(g.list, &at);
            at.bottom = at.top;
        }
        const std::vector<fm::NewKind> kinds = fm::ops::new_kinds();
        if (const UINT picked = choose(g.main, fm::ops::new_lines(kinds, kKindFirst), at.left, at.bottom + px(2)); picked >= kKindFirst && picked - kKindFirst < kinds.size()) {
            make_new(kinds[picked - kKindFirst]);
        }
        break;
    }
    case kTerminal:
        if (in_folder) {
            fm::ops::open_terminal(g.main, g.shown);
        }
        break;
    case kNewWindow: {
        wchar_t exe[MAX_PATH * 2] = {};
        if (GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe))) != 0) {
            const std::wstring argument = L"\"" + g.tabs[g.tab].current() + (g.tabs[g.tab].current().ends_with(L'\\') ? L"\\\"" : L"\"");
            ShellExecuteW(g.main, nullptr, exe, is_bin(g.tabs[g.tab].current()) ? L"--bin" : g.tabs[g.tab].current().empty() ? nullptr : argument.c_str(), nullptr, SW_SHOWNORMAL);
        }
        break;
    }
    case kClose:
        PostMessageW(g.main, WM_CLOSE, 0, 0);
        break;
    case kCut:
    case kCopy:
        if (in_folder && !paths.empty()) {
            fm::ops::to_clipboard(paths, id == kCut);
        }
        break;
    case kPaste:
        if (in_folder) {
            std::vector<fm::ops::Pasted> arrived;
            const bool pasted = fm::ops::paste(g.main, g.shown, &arrived);
            std::vector<fm::Done> step;
            std::vector<std::wstring> names;
            bool renamed = false; // it came under another name because its own was taken
            for (fm::ops::Pasted& one : arrived) {
                // what lies inside a pasted folder comes and goes with it
                if (const auto home = fm::parent_of(one.to); home && fm::same_folder(*home, g.shown)) {
                    names.emplace_back(fm::leaf_of(one.to));
                    renamed = !iequals(fm::leaf_of(one.from), names.back()) && !fm::same_folder(fm::parent_of(one.from).value_or(std::wstring()), g.shown);
                    step.push_back({one.over ? fm::Done::Kind::overwrote : one.moved ? fm::Done::Kind::moved : fm::Done::Kind::copied, std::move(one.from), std::move(one.to)});
                }
            }
            remember(std::move(step));
            if (pasted || !arrived.empty()) {
                const bool name_it = renamed && names.size() == 1; // the user can type a better one right away
                show_new(g.shown, std::move(names), name_it);
            }
        }
        break;
    case kUndo:
        undo();
        break;
    case kZip:
        zip_selected();
        break;
    case kUnzip:
        unzip_selected();
        break;
    case kSelectAll:
        ListView_SetItemState(g.list, -1, LVIS_SELECTED, LVIS_SELECTED);
        break;
    case kRename:
        rename_selected();
        break;
    case kRestore:
        if (is_bin(g.shown)) {
            bin_restore();
        }
        break;
    case kEmptyBin:
        if (is_bin(g.shown)) {
            bin_empty();
        }
        break;
    case kDelete:
    case kDeleteForGood:
        if (is_bin(g.shown)) {
            bin_delete(); // from the bin there is only for good
        } else if (in_folder && !paths.empty() && fm::ops::remove(g.main, paths, id == kDeleteForGood)) {
            remember({{fm::Done::Kind::removed, paths.front(), {}}}); // Ctrl+Z now must not undo what came before it
            reload();
        }
        break;
    case kCopyPath:
        copy_paths();
        break;
    case kProperties:
        if (!paths.empty()) {
            fm::ops::properties(g.main, paths.front());
        } else if (in_folder) {
            fm::ops::properties(g.main, g.shown);
        }
        break;
    default:
        if (id >= kViewFirst && id < kViewFirst + std::size(fm::kViews)) {
            for (UINT at = kViewFirst; const fm::View view : fm::kViews) { // not by index: /analyze takes the bound above for missing
                if (at++ == id) {
                    set_view(view);
                }
            }
        } else if (id >= kSortFirst && id < kSortFirst + std::size(kColumnTexts)) {
            const auto by = static_cast<fm::SortBy>(id - kSortFirst);
            sort_rows(by, by == g.sort_by ? g.descending : by == fm::SortBy::date || by == fm::SortBy::size); // newest and biggest first
        } else if (id > kColumnFirst && id < kColumnFirst + std::size(kColumnTexts)) {
            switch_column(static_cast<fm::SortBy>(id - kColumnFirst));
        }
        break;
    }
}

struct ExtCommand {
    std::filesystem::path folder;
    ext::MenuCommand command;
};

/// The commands of extensions that are for everything selected, or for the open folder when nothing is.
std::vector<ExtCommand> ext_commands() {
    std::vector<const fm::Entry*> picked;
    for (const std::size_t row : selected_rows()) {
        if (const fm::Entry* entry = entry_at(row)) {
            picked.push_back(entry);
        }
    }
    std::vector<ExtCommand> out;
    for (const ext::Installed& one : ext::in_use()) {
        for (const ext::MenuCommand& command : one.extension.menu) {
            const bool fits = picked.empty() ? ext::is_for(command, L"", true) : std::ranges::all_of(picked, [&](const fm::Entry* entry) { return ext::is_for(command, entry->name, entry->folder); });
            if (fits && out.size() < 100) {
                out.push_back({one.folder, command});
            }
        }
    }
    return out;
}

void run_ext(const ExtCommand& one) {
    std::vector<std::wstring> paths = selected_paths();
    if (paths.empty()) {
        paths.push_back(g.shown);
    }
    if (!run_as_desktop_user(ext::command_line(one.folder, one.command.run, paths), one.folder, false)) {
        info(g.main, io_error(one.command.name, GetLastError()).message);
    }
}

/// The right-click menu of the selection, or of the folder when nothing is selected.
void context_menu(POINT at) {
    const std::size_t picked = selected_rows().size();
    const bool in_folder = in_folder_now();
    std::vector<MenuLine> lines;
    const auto offer = [&lines](Text label, UINT id) { lines.push_back({std::wstring(t(label)), id, false, {}}); };
    if (picked == 0) { // the folder's own: how it is shown comes first, as in Windows
        lines.push_back({std::wstring(t(Text::fm_m_view)), 0, false, view_lines()});
        lines.push_back({std::wstring(t(Text::fm_sort)), 0, false, sort_lines()});
        lines.push_back({});
    }
    if (is_bin(g.shown)) {
        if (picked > 0) {
            offer(Text::fm_bin_restore, kRestore);
            offer(Text::fm_bin_delete, kDelete);
        } else {
            if (!g.bin.empty()) {
                offer(Text::fm_bin_empty, kEmptyBin);
            }
            offer(Text::fm_m_refresh, kRefresh);
        }
        if (const UINT choice = choose(g.main, lines, at.x, at.y); choice != 0) {
            command(choice);
        }
        return;
    }
    std::vector<fm::NewKind> kinds;
    if (picked == 0 && in_folder) {
        kinds = fm::ops::new_kinds();
        lines.push_back({std::wstring(t(Text::desk_new)), 0, false, fm::ops::new_lines(kinds, kKindFirst)});
        lines.push_back({});
    }
    if (picked == 1) {
        offer(Text::fm_m_open, kOpen);
        const fm::Entry* entry = entry_at(selected_rows().front());
        if (in_folder && entry != nullptr && !entry->folder) {
            offer(Text::fm_m_open_with, kOpenWith);
        }
    }
    if (picked > 0 && in_folder) {
        offer(Text::fm_m_cut, kCut);
        offer(Text::fm_m_copy, kCopy);
    }
    if (in_folder && fm::ops::can_paste()) {
        offer(Text::fm_m_paste, kPaste);
    }
    if (picked > 0) {
        offer(Text::fm_m_copy_path, kCopyPath);
    }
    if (picked == 1 && in_folder) {
        offer(Text::fm_m_rename, kRename);
    }
    if (picked > 0 && in_folder) {
        offer(Text::fm_m_delete, kDelete);
        offer(Text::fm_m_zip, kZip);
    }
    if (picked == 1 && in_folder) {
        const fm::Entry* entry = entry_at(selected_rows().front());
        if (entry != nullptr && !entry->folder && fm::extension_of(entry->name) == L"zip") {
            offer(Text::fm_m_unzip, kUnzip);
        }
    }
    if (picked == 0 && in_folder && !g_steps.empty()) {
        offer(Text::fm_m_undo, kUndo);
    }
    const std::vector<ExtCommand> added = in_folder ? ext_commands() : std::vector<ExtCommand>();
    if (!added.empty()) {
        if (!lines.empty() && !lines.back().label.empty()) { // "New" ends with a line of its own
            lines.push_back({});
        }
        for (std::size_t i = 0; i < added.size(); ++i) {
            lines.push_back({added[i].command.name, kExtFirst + static_cast<UINT>(i), false, {}});
        }
        lines.push_back({});
    }
    if (picked == 1 || (picked == 0 && in_folder)) {
        const fm::Entry* entry = picked == 1 ? entry_at(selected_rows().front()) : nullptr;
        const std::wstring folder = picked == 0 ? g.shown : entry != nullptr && entry->folder ? fm::join(g.shown, entry->name) : std::wstring();
        if (!folder.empty() && std::none_of(g.bookmarks.begin(), g.bookmarks.end(), [&folder](const std::wstring& one) { return fm::same_folder(one, folder); })) {
            offer(Text::fm_side_pin, kPin);
        }
    }
    if (picked == 0 && in_folder) {
        offer(Text::fm_m_refresh, kRefresh);
        offer(Text::desk_terminal, kTerminal);
    }
    if (picked <= 1 && (in_folder || picked == 1)) {
        offer(Text::fm_m_properties, kProperties);
    }
    constexpr UINT kMore = 0xFFFF; // no command of the window: it is answered here, where the menu's place is known
    if (in_folder) {
        offer(Text::fm_m_more, kMore);
    }
    if (const UINT choice = choose(g.main, lines, at.x, at.y); choice != 0) {
        if (choice >= kKindFirst && choice - kKindFirst < kinds.size()) {
            make_new(kinds[choice - kKindFirst]);
            return;
        }
        if (choice >= kExtFirst && choice - kExtFirst < added.size()) {
            run_ext(added[choice - kExtFirst]);
            return;
        }
        if (choice != kMore) {
            command(choice);
            return;
        }
        // Windows' own menu, with what other programs added to it
        if (const std::vector<std::wstring> paths = selected_paths(); paths.empty() ? fm::ops::folder_menu(g.main, g.shown, at) : fm::ops::shell_menu(g.main, paths, at)) {
            reload();
        }
    }
}

// ---- the window ----

// ---- a box drawn over the list selects what it touches ----
// The list view has one of its own, but not where a row is under the pointer, and in a table that is nearly everywhere.

constexpr UINT_PTR kBoxTimer = 0xB0C5;

struct Box {
    bool pressed = false, drawn = false, turn = false; // turn: with Ctrl
    POINT from{};                                      // where it began, from the first row's place: that scrolls along
    POINT at{};                                        // the pointer, in the list's window
    std::vector<std::size_t> before, chosen;           // what stays selected whatever the box does; what is selected now
    int ticks = 0;
    HWND window = nullptr;                             // the box itself lies over the list, so that no row is drawn again for it
    wil::unique_hbitmap picture;
    std::uint32_t* pixels = nullptr;
    SIZE size{};
} g_box;

/// Where the first row is now, in the list's window: it moves as the list scrolls.
POINT list_origin() {
    if (g.rows.empty()) {
        return {};
    }
    const RECT first = mark_place(0); // not its "position": that one stays where it is in some views
    return {first.left, first.top};
}

/// The part of the list's window that shows rows.
RECT rows_area() {
    RECT area = {};
    GetClientRect(g.list, &area);
    if (const HWND header = ListView_GetHeader(g.list); g.view == fm::View::details && header != nullptr) {
        RECT head = {};
        GetWindowRect(header, &head);
        area.top = std::min(area.bottom, head.bottom - head.top);
    }
    return area;
}

/// The box as it is now, in the list's window.
RECT box_now() {
    const POINT origin = list_origin(), from{g_box.from.x + origin.x, g_box.from.y + origin.y};
    return {std::min(from.x, g_box.at.x), std::min(from.y, g_box.at.y), std::max(from.x, g_box.at.x) + 1, std::max(from.y, g_box.at.y) + 1};
}

/// Selects `wanted` and nothing else; only the rows that change are touched.
void choose_rows(std::vector<std::size_t> wanted) {
    const std::vector<std::size_t> changed = fm::boxed(g_box.chosen, wanted, true);
    if (changed.empty()) {
        return;
    }
    for (const std::size_t row : changed) {
        ListView_SetItemState(g.list, static_cast<int>(row), std::binary_search(wanted.begin(), wanted.end(), row) ? LVIS_SELECTED : 0, LVIS_SELECTED);
    }
    g_box.chosen = std::move(wanted);
    show_status(); // once, not for every row: notify() leaves it out meanwhile
}

void draw_box() {
    const RECT area = rows_area(), box = box_now();
    RECT seen = {};
    if (g_box.window == nullptr || !IntersectRect(&seen, &area, &box)) {
        return;
    }
    SIZE size{std::min(seen.right - seen.left, g_box.size.cx), std::min(seen.bottom - seen.top, g_box.size.cy)};
    const Colour accent = palette().accent;
    const auto pixel = [accent](std::uint32_t alpha) { // its colours are multiplied by it, as Windows wants them
        return alpha << 24 | GetRValue(accent) * alpha / 255 << 16 | GetGValue(accent) * alpha / 255 << 8 | GetBValue(accent) * alpha / 255;
    };
    const std::uint32_t edge = pixel(220), inside = pixel(50);
    GdiFlush();
    for (int y = 0; y < size.cy; ++y) {
        std::uint32_t* line = g_box.pixels + static_cast<std::ptrdiff_t>(y) * g_box.size.cx;
        const bool end = seen.top + y == box.top || seen.top + y == box.bottom - 1;
        std::fill_n(line, size.cx, end ? edge : inside);
        if (seen.left == box.left) {
            line[0] = edge;
        }
        if (seen.right == box.right) {
            line[size.cx - 1] = edge;
        }
    }
    const wil::unique_hdc dc(CreateCompatibleDC(nullptr));
    const auto held = wil::SelectObject(dc.get(), g_box.picture.get());
    POINT to{seen.left, seen.top}, start{};
    ClientToScreen(g.list, &to);
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(g_box.window, nullptr, &to, &size, dc.get(), &start, 0, &blend, ULW_ALPHA);
    if (!IsWindowVisible(g_box.window)) {
        ShowWindow(g_box.window, SW_SHOWNOACTIVATE);
    }
}

/// Selects and draws for where the pointer is now.
void follow_box() {
    const POINT origin = list_origin();
    const RECT box = box_now();
    const auto place = [&](std::size_t row) {
        const RECT r = mark_place(static_cast<int>(row));
        return fm::Area{r.left - origin.x, r.top - origin.y, r.right - origin.x, r.bottom - origin.y};
    };
    const fm::Area area{box.left - origin.x, box.top - origin.y, box.right - origin.x, box.bottom - origin.y};
    choose_rows(fm::boxed(g_box.before, fm::rows_in(area, g.rows.size(), g.view == fm::View::list, place), g_box.turn));
    draw_box();
}

void begin_box() {
    g_box.drawn = true;
    RECT all = {};
    GetClientRect(g.list, &all);
    g_box.size = {std::max(all.right, 1L), std::max(all.bottom, 1L)};
    BITMAPINFO info = {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), g_box.size.cx, -g_box.size.cy, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    g_box.picture.reset(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
    g_box.pixels = static_cast<std::uint32_t*>(bits);
    if (bits != nullptr) { // without it the rows are still selected
        g_box.window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, g.main, nullptr, GetModuleHandleW(nullptr), nullptr);
    }
    SetTimer(g.list, kBoxTimer, 50, nullptr); // the list scrolls while the pointer is held outside it
}

void end_box() {
    if (!g_box.pressed) {
        return;
    }
    const Box last = std::exchange(g_box, {}); // first: giving the mouse back comes here again
    KillTimer(g.list, kBoxTimer);
    if (last.window != nullptr) {
        DestroyWindow(last.window);
    }
    if (GetCapture() == g.list) {
        ReleaseCapture();
    }
    if (last.drawn && !last.chosen.empty()) { // the arrow keys and Shift go on from the end the pointer was at
        const POINT origin = list_origin();
        const bool down = last.at.y >= last.from.y + origin.y;
        const int row = static_cast<int>(down ? last.chosen.back() : last.chosen.front());
        ListView_SetItemState(g.list, row, LVIS_FOCUSED, LVIS_FOCUSED);
        ListView_SetSelectionMark(g.list, row);
    }
}

/// Whether the pointer is on the picture or the name of a row: there a press takes hold of the file.
bool on_name(int row, POINT at) {
    const fm::Entry* entry = entry_at(static_cast<std::size_t>(row));
    RECT name = {};
    if (entry == nullptr || !ListView_GetItemRect(g.list, row, &name, LVIR_LABEL)) {
        return true;
    }
    const wil::unique_hdc_window dc(GetDC(g.list));
    const auto font = wil::SelectObject(dc.get(), ui_font());
    const std::wstring words = shown_name(*entry);
    if (icon_view()) { // both stand in the middle of the mark, one under the other: see draw_icon
        const RECT mark = mark_place(row);
        const int side = px(fm::picture_size(g.view)), under = mark.top + px(3) + side;
        int wide = side;
        if (at.y >= under) {
            RECT room{0, 0, mark.right - mark.left - px(8), 2 * line_height()};
            DrawTextW(dc.get(), words.c_str(), static_cast<int>(words.size()), &room, DT_CALCRECT | DT_CENTER | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
            if (at.y > under + px(5) + (room.bottom - room.top)) {
                return false;
            }
            wide = room.right - room.left + px(8);
        }
        return std::abs(at.x - (mark.left + mark.right) / 2) <= wide / 2;
    }
    SIZE size = {};
    GetTextExtentPoint32W(dc.get(), words.c_str(), static_cast<int>(words.size()), &size);
    return at.x < std::min(name.left + size.cx + px(16), name.right);
}

/// The left button went down. False: it is on a file, and the list does what it always does.
bool press_box(POINT at, bool control, bool shift) {
    LVHITTESTINFO hit = {};
    hit.pt = at;
    const int row = ListView_HitTest(g.list, &hit);
    if (row >= 0 && (shift || (ListView_GetItemState(g.list, row, LVIS_SELECTED) & LVIS_SELECTED) != 0 || on_name(row, at))) {
        return false;
    }
    end_box();
    SetFocus(g.list);
    std::vector<std::size_t> before;
    if (control || shift) {
        before = selected_rows();
    } else {
        ListView_SetItemState(g.list, -1, 0, LVIS_SELECTED);
    }
    if (row >= 0) { // a click there chooses the row, as before
        ListView_SetItemState(g.list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetSelectionMark(g.list, row);
    }
    const POINT origin = list_origin();
    g_box.pressed = true;
    g_box.turn = control;
    g_box.from = {at.x - origin.x, at.y - origin.y};
    g_box.at = at;
    g_box.before = std::move(before);
    g_box.chosen = selected_rows();
    SetCapture(g.list);
    return true;
}

/// Scrolls towards a pointer that is held outside the list, faster the further away it is.
void scroll_box() {
    const RECT area = rows_area();
    const auto past = [](int at, int low, int high) { return at < low ? at - low : at >= high ? at - high + 1 : 0; };
    const int x = past(g_box.at.x, area.left, area.right), y = past(g_box.at.y, area.top, area.bottom);
    if (g.rows.empty() || (x == 0 && y == 0)) {
        return;
    }
    const auto steps = [](int by) { return by == 0 ? 0 : (by < 0 ? -1 : 1) * std::min(1 + std::abs(by) / px(24), 8); };
    int across = steps(x) * px(16), down = steps(y) * px(16);
    if (g.view == fm::View::details) { // it scrolls by whole rows
        const RECT row = mark_place(0);
        down = steps(y) * std::max(static_cast<int>(row.bottom - row.top), 1);
    } else if (g.view == fm::View::list) { // and this one by whole columns
        across = ++g_box.ticks % 6 == 1 && x != 0 ? (x < 0 ? -1 : 1) * ListView_GetColumnWidth(g.list, 0) : 0;
        down = 0;
    }
    if (across != 0 || down != 0) {
        ListView_Scroll(g.list, across, down);
        follow_box();
    }
}

/// The mouse on the list, as far as a box is concerned; true when the list must not see the message.
bool box_message(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_LBUTTONDOWN) {
        return press_box({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, (wp & MK_CONTROL) != 0, (wp & MK_SHIFT) != 0);
    }
    if (!g_box.pressed) {
        return false;
    }
    switch (msg) {
    case WM_MOUSEMOVE: {
        if ((wp & MK_LBUTTON) == 0) {
            end_box();
            return false;
        }
        const POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (!g_box.drawn && std::abs(at.x - g_box.at.x) <= GetSystemMetrics(SM_CXDRAG) && std::abs(at.y - g_box.at.y) <= GetSystemMetrics(SM_CYDRAG)) {
            return true; // a click with an unsteady hand
        }
        g_box.at = at;
        if (!g_box.drawn) {
            begin_box();
        }
        follow_box();
        return true;
    }
    case WM_TIMER:
        if (wp != kBoxTimer) {
            return false;
        }
        scroll_box();
        return true;
    case WM_KEYDOWN:
        if (wp != VK_ESCAPE) {
            return false;
        }
        choose_rows(g_box.before);
        end_box();
        return true;
    case WM_MOUSEWHEEL:
        if ((GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) != 0) {
            return false;
        }
        DefSubclassProc(h, msg, wp, lp);
        if (g_box.drawn) {
            follow_box();
        }
        return true;
    case WM_LBUTTONUP:
        end_box();
        return true;
    case WM_CAPTURECHANGED:
        end_box();
        return false;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
        return true;
    default:
        return false;
    }
}

/// The keys of the list that are not letters to jump to.
LRESULT CALLBACK list_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    const bool control = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (box_message(h, msg, wp, lp)) {
        return 0;
    }
    if (msg == WM_PAINT && g.drop_row >= 0) { // a frame around the folder that would take the files
        const LRESULT result = DefSubclassProc(h, msg, wp, lp);
        const wil::unique_hdc_window dc(GetDC(h));
        const RECT mark = mark_place(g.drop_row), area = rows_area();
        IntersectClipRect(dc.get(), area.left, area.top, area.right, area.bottom);
        const wil::unique_hpen pen(CreatePen(PS_INSIDEFRAME, px(2), palette().accent));
        const auto old_pen = wil::SelectObject(dc.get(), pen.get());
        const auto old_brush = wil::SelectObject(dc.get(), GetStockObject(NULL_BRUSH));
        const int round = is_fluent(current_style()) ? px(8) : 0;
        RoundRect(dc.get(), mark.left + px(4), mark.top, mark.right - px(4), mark.bottom, round, round);
        return result;
    }
    if (msg == WM_SYSKEYDOWN && (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP)) {
        command(wp == VK_LEFT ? kBack : wp == VK_RIGHT ? kForward : kUp);
        return 0;
    }
    if (msg == WM_NOTIFY) { // from the row of column names: the list is its parent
        const auto* n = reinterpret_cast<const NMHDR*>(lp);
        if (n->hwndFrom == ListView_GetHeader(h) && n->code == NM_RCLICK) {
            HDHITTESTINFO hit = {};
            POINT at = {};
            GetCursorPos(&at);
            hit.pt = at;
            ScreenToClient(n->hwndFrom, &hit.pt);
            SendMessageW(n->hwndFrom, HDM_HITTEST, 0, reinterpret_cast<LPARAM>(&hit));
            header_menu(hit.iItem, at);
            return 1;
        }
        if (n->hwndFrom == ListView_GetHeader(h) && (n->code == HDN_DIVIDERDBLCLICKW || n->code == HDN_DIVIDERDBLCLICKA)) {
            fit_column(static_cast<std::size_t>(std::max(reinterpret_cast<const NMHEADERW*>(lp)->iItem, 0)));
            return 0;
        }
    }
    if (msg == WM_MOUSEWHEEL && control) {
        set_view(fm::stepped(g.view, GET_WHEEL_DELTA_WPARAM(wp) > 0));
        return 0;
    }
    if (msg == WM_XBUTTONUP) { // the thumb buttons of a mouse
        command(GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? kBack : kForward);
        return TRUE;
    }
    if (msg == WM_KEYDOWN) {
        UINT id = 0;
        if (wp == VK_BACK) {
            id = kUp;
        } else if (wp == VK_DELETE) {
            id = shift ? kDeleteForGood : kDelete;
        } else if (wp == VK_F2) {
            id = kRename;
        } else if (wp == VK_RETURN) {
            id = GetKeyState(VK_MENU) < 0 ? kProperties : kOpen;
        } else if (control && wp == L'C') {
            id = shift ? kCopyPath : kCopy;
        } else if (control && wp == L'X') {
            id = kCut;
        } else if (control && wp == L'V') {
            id = kPaste;
        } else if (control && wp == L'A') {
            id = kSelectAll;
        } else if (control && wp == L'Z') {
            id = kUndo;
        } else if (control && shift && wp == L'N') {
            id = kNewFolder;
        } else if (control && wp == L'N') {
            id = kNewWindow;
        } else if (control && shift && wp >= L'1' && wp <= L'6') { // as in Windows
            id = kViewFirst + static_cast<UINT>(wp - L'1');
        } else if (wp == VK_ESCAPE && !g.cut.empty()) {
            fm::ops::forget_cut();
            return 0;
        } else if (control && wp == L'L') {
            SetFocus(g.address);
            SendMessageW(g.address, EM_SETSEL, 0, -1);
            return 0;
        } else if (control && wp == L'F') {
            SetFocus(g.filter);
            return 0;
        }
        if (id != 0) {
            command(id);
            return 0;
        }
    }
    if (msg == WM_CHAR && (wp == VK_BACK || wp == VK_RETURN || (control && wp < 0x20))) {
        return 0; // no beep, and no jump to a name, for the keys handled above
    }
    return DefSubclassProc(h, msg, wp, lp);
}

/// Marks the folder of the list that files are held over.
void mark_drop(int row) {
    if (row != g.drop_row) {
        g.drop_row = row;
        InvalidateRect(g.list, nullptr, FALSE);
    }
}

/// Files are held near the top or the end of the rows: they scroll, a few steps a second.
void scroll_under(POINT at) {
    static ULONGLONG last = 0;
    const RECT area = rows_area();
    const int by = at.y >= area.top && at.y < area.top + px(24) ? -1 : at.y < area.bottom && at.y >= area.bottom - px(24) ? 1 : 0;
    if (by == 0 || g.rows.empty() || g.view == fm::View::list || GetTickCount64() - last < 90) {
        return;
    }
    last = GetTickCount64();
    const RECT row = mark_place(0);
    ListView_Scroll(g.list, 0, by * (g.view == fm::View::details ? std::max(static_cast<int>(row.bottom - row.top), 1) : px(24)));
}

std::wstring list_target(POINT at) {
    if (!in_folder_now()) {
        return {};
    }
    ScreenToClient(g.list, &at);
    scroll_under(at);
    LVHITTESTINFO hit = {};
    hit.pt = at;
    const int row = ListView_HitTest(g.list, &hit);
    const fm::Entry* entry = row >= 0 ? entry_at(static_cast<std::size_t>(row)) : nullptr;
    const bool into = entry != nullptr && entry->folder && on_name(row, at);
    mark_drop(into ? row : -1);
    return into ? fm::join(g.shown, entry->name) : g.shown;
}

std::wstring side_target(POINT at) {
    ScreenToClient(g.places, &at);
    auto row = side_row_at(at.y);
    std::wstring folder;
    if (row) {
        const SideRow& one = g.side_rows[*row];
        folder = one.kind == SideRow::Kind::bin ? std::wstring(fm::ops::kBinTarget) : one.kind == SideRow::Kind::place || one.kind == SideRow::Kind::disk ? one.path : std::wstring();
    }
    if (folder.empty()) {
        row.reset();
    }
    if (row != g.side_hot) {
        g.side_hot = row;
        InvalidateRect(g.places, nullptr, FALSE);
    }
    return folder;
}

std::wstring tree_target(POINT at) {
    TVHITTESTINFO hit = {};
    hit.pt = at;
    ScreenToClient(g.tree, &hit.pt);
    const HTREEITEM item = TreeView_HitTest(g.tree, &hit);
    const Node* node = item != nullptr && (hit.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT)) != 0 ? node_of(item) : nullptr;
    const std::wstring folder = node != nullptr ? node->path : std::wstring();
    TreeView_SelectDropTarget(g.tree, folder.empty() ? nullptr : item);
    return folder;
}

std::wstring home_target(POINT at) {
    ScreenToClient(g.home, &at);
    const std::vector<HomeTile> tiles = home_tiles(static_cast<int>(client(g.home).cx));
    const auto hot = home_tile_at(tiles, at);
    if (hot != g.home_hot) {
        g.home_hot = hot;
        InvalidateRect(g.home, nullptr, FALSE);
    }
    return hot ? tiles[*hot].path : std::wstring();
}

void take_drops() {
    // what lands in the folder shown is selected when it is there: the shell copies on a thread of its own
    const auto dropped = [](std::span<const std::wstring> paths, const std::wstring& folder, POINT, bool stays) {
        if (!stays && in_folder_now() && fm::same_folder(folder, g.shown)) {
            g.awaited = {g.shown, {}, {}, GetTickCount64()};
            for (const std::wstring& path : paths) {
                g.awaited.names.emplace_back(fm::leaf_of(path));
            }
        }
    };
    fm::ops::accept_drops(g.list, {list_target, [] { mark_drop(-1); }, dropped});
    fm::ops::accept_drops(g.places, {side_target,
                                        [] {
                                            g.side_hot.reset();
                                            InvalidateRect(g.places, nullptr, FALSE);
                                        },
                                        dropped});
    fm::ops::accept_drops(g.tree, {tree_target, [] { TreeView_SelectDropTarget(g.tree, nullptr); }, dropped});
    fm::ops::accept_drops(g.home, {home_target,
                                      [] {
                                          g.home_hot.reset();
                                          InvalidateRect(g.home, nullptr, FALSE);
                                      },
                                      dropped});
}

/// Enter in the address box goes there, Esc puts the current place back; Esc in the filter clears it.
LRESULT CALLBACK edit_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE || (wp == VK_DOWN && h == g.filter))) {
        if (h == g.address && wp == VK_RETURN) {
            go_typed();
        } else if (h == g.address) {
            show_place();
            SetFocus(g.list);
        } else {
            if (wp == VK_ESCAPE) {
                set_text(g.filter, L"");
            }
            SetFocus(g.list);
        }
        return 0;
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE)) {
        return 0;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

/// The Windows 11 look has a bar of commands with pictures where the other looks have the menu bar.
void show_chrome() {
    const bool bar = is_fluent(current_style());
    g.bar = bar;
    for (const HWND button : g.tools) {
        ShowWindow(button, bar ? SW_SHOW : SW_HIDE);
    }
    for (const HWND button : g.bin_tools) {
        ShowWindow(button, SW_HIDE); // the layout shows them where they belong
    }
    ShowWindow(g.more, bar ? SW_SHOW : SW_HIDE);
    for (const HWND button : g.view_tools) {
        ShowWindow(button, bar ? SW_SHOW : SW_HIDE);
    }
    ShowWindow(g.refresh, bar ? SW_SHOW : SW_HIDE);
    if (bar && GetMenu(g.main) != nullptr) {
        SetMenu(g.main, nullptr);
    } else if (!bar && GetMenu(g.main) == nullptr) {
        show_menu(g.main, g.menu);
    }
    layout();
}

/// The input method costs some 9 ms the first time a window of the program gets the keyboard, and nobody types in
/// a window before it is drawn: the controls are made without it, and get it back right after the first drawing.
void input_method(bool on) {
    if (on) {
        for (const auto& [window, context] : g.input) {
            ImmAssociateContext(window, context);
        }
        g.input.clear();
        return;
    }
    const auto take = [](HWND h, LPARAM) -> BOOL {
        if (const HIMC context = ImmAssociateContext(h, nullptr)) {
            g.input.emplace_back(h, context);
        }
        return TRUE;
    };
    take(g.main, 0);
    EnumChildWindows(g.main, take, 0);
}

void create(HWND h) {
    g.main = h;
    hook_theme(h);
    const Menu menus[] = {
        {std::wstring(t(Text::fm_m_file)), {{kNewFolder, std::wstring(t(Text::fm_m_new_folder)) + L"\tCtrl+Shift+N"}, {kNewMenu, std::wstring(t(Text::desk_new)) + L"..."}, {kNewTab, std::wstring(t(Text::fm_m_new_tab)) + L"\tCtrl+T"}, {kCloseTab, std::wstring(t(Text::fm_m_close_tab)) + L"\tCtrl+W"},
            {kNewWindow, std::wstring(t(Text::fm_m_new_window)) + L"\tCtrl+N"},
            {0, {}}, {kProperties, std::wstring(t(Text::fm_m_properties)) + L"\tAlt+Enter"}, {0, {}}, {kClose, std::wstring(t(Text::fm_m_close)) + L"\tAlt+F4"}}},
        {std::wstring(t(Text::fm_m_edit)), {{kCut, std::wstring(t(Text::fm_m_cut)) + L"\tCtrl+X"}, {kCopy, std::wstring(t(Text::fm_m_copy)) + L"\tCtrl+C"},
            {kPaste, std::wstring(t(Text::fm_m_paste)) + L"\tCtrl+V"}, {kCopyPath, std::wstring(t(Text::fm_m_copy_path)) + L"\tCtrl+Shift+C"}, {0, {}},
            {kSelectAll, std::wstring(t(Text::fm_m_select_all)) + L"\tCtrl+A"}, {0, {}}, {kRename, std::wstring(t(Text::fm_m_rename)) + L"\tF2"},
            {kDelete, std::wstring(t(Text::fm_m_delete)) + L"\tDel"}, {0, {}}, {kRestore, std::wstring(t(Text::fm_bin_restore))}, {kEmptyBin, std::wstring(t(Text::fm_bin_empty))}}},
        {std::wstring(t(Text::fm_m_view)), {{kViewFirst, std::wstring(t(Text::fm_v_huge))}, {kViewFirst + 1, std::wstring(t(Text::fm_v_large))}, {kViewFirst + 2, std::wstring(t(Text::fm_v_medium))},
            {kViewFirst + 3, std::wstring(t(Text::fm_v_small))}, {kViewFirst + 4, std::wstring(t(Text::fm_v_list))}, {kViewFirst + 5, std::wstring(t(Text::fm_v_details))}, {0, {}},
            {kExtensions, std::wstring(t(Text::fm_v_extensions))}, {kHidden, std::wstring(t(Text::fm_m_hidden))}, {0, {}}, {kRefresh, std::wstring(t(Text::fm_m_refresh)) + L"\tF5"}}},
        {std::wstring(t(Text::fm_sort)), {{kSortFirst, std::wstring(t(Text::fm_col_name))}, {kSortFirst + 1, std::wstring(t(Text::fm_col_date))}, {kSortFirst + 2, std::wstring(t(Text::fm_col_type))},
            {kSortFirst + 3, std::wstring(t(Text::fm_col_size))}, {0, {}}, {kAscending, std::wstring(t(Text::fm_sort_up))}, {kDescending, std::wstring(t(Text::fm_sort_down))}}},
        {std::wstring(t(Text::fm_m_go)), {{kBack, std::wstring(t(Text::fm_m_back)) + L"\tAlt+Left"}, {kForward, std::wstring(t(Text::fm_m_forward)) + L"\tAlt+Right"},
            {kUp, std::wstring(t(Text::fm_m_up)) + L"\tBackspace"}, {0, {}}, {kThisPc, std::wstring(t(Text::fm_this_pc))}, {kHome, std::wstring(t(Text::fm_m_home))}}},
    };
    g.menu = make_menu(menus);
    load_view();
    mark_menu();
    g.back = ctl(h, L"BUTTON", L"\x2190", WS_TABSTOP, 0, kBackId);
    g.forward = ctl(h, L"BUTTON", L"\x2192", WS_TABSTOP, 0, kForwardId);
    g.up = ctl(h, L"BUTTON", L"\x2191", WS_TABSTOP, 0, kUpId);
    for (const HWND button : {g.back, g.forward, g.up}) {
        set_kind(button, Kind::flat);
        set_glyph(button, button == g.back ? L'\xE72B' : button == g.forward ? L'\xE72A' : L'\xE74A');
    }
    g.address = ctl(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kAddressId);
    g.filter = ctl(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kFilterId);
    SendMessageW(g.filter, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(t(Text::fm_filter).data()));
    const Column columns[] = {{std::wstring(t(Text::fm_col_name)), kColumnWidths[0]}};
    g.list = virtual_list(h, kListId, columns);
    ListView_SetCallbackMask(g.list, LVIS_CUT); // the list asks us which files are cut
    // the system's icon list is shared by every program: the list must not destroy it. And it must not paint over the
    // box a name is typed in
    SetWindowLongPtrW(g.list, GWL_STYLE, (GetWindowLongPtrW(g.list, GWL_STYLE) | LVS_SHAREIMAGELISTS | WS_CLIPSIBLINGS) & ~static_cast<LONG_PTR>(LVS_SINGLESEL));
    SHFILEINFOW info = {};
    const auto system_icons = reinterpret_cast<HIMAGELIST>(SHGetFileInfoW(L"C:\\", FILE_ATTRIBUTE_DIRECTORY, &info, sizeof(info), SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES));
    g.small_icons = system_icons;
    ListView_SetImageList(g.list, system_icons, LVSIL_SMALL);
    make_columns();
    fm::pictures::start(h, kPictures);
    g.status = ctl(h, L"STATIC", L"", SS_LEFTNOWORDWRAP | SS_CENTERIMAGE, 0, kStatusId);
    g.plus = ctl(h, L"BUTTON", L"+", BS_PUSHBUTTON, 0, kPlusId);
    set_kind(g.plus, Kind::flat);
    set_glyph(g.plus, L'\xE710');
    g.refresh = ctl(h, L"BUTTON", L"", WS_TABSTOP, 0, kRefresh);
    set_kind(g.refresh, Kind::flat);
    set_glyph(g.refresh, L'\xE72C');
    for (std::size_t i = 0; i < std::size(kTools); ++i) {
        g.tools[i] = ctl(h, L"BUTTON", t(kTools[i].name), WS_TABSTOP, 0, kTools[i].id);
        set_kind(g.tools[i], Kind::command);
        set_glyph(g.tools[i], kTools[i].glyph);
    }
    g.bin_tools[0] = ctl(h, L"BUTTON", t(Text::fm_bin_restore), WS_TABSTOP, 0, kRestore);
    g.bin_tools[1] = ctl(h, L"BUTTON", t(Text::fm_bin_empty), WS_TABSTOP, 0, kEmptyBin);
    for (const HWND tool : g.bin_tools) {
        set_kind(tool, Kind::command);
        set_glyph(tool, tool == g.bin_tools[0] ? L'\xE7A7' : L'\xE75C');
        ShowWindow(tool, SW_HIDE);
    }
    for (const bool view : {false, true}) {
        HWND& tool = g.view_tools[view ? 1 : 0];
        tool = ctl(h, L"BUTTON", t(view ? Text::fm_m_view : Text::fm_sort), WS_TABSTOP, 0, view ? kViewMenu : kSortMenu);
        set_kind(tool, Kind::command);
        set_glyph(tool, view ? L'\xE8A9' : L'\xE8CB');
    }
    g.more = ctl(h, L"BUTTON", L"", WS_TABSTOP, 0, kMoreId);
    set_kind(g.more, Kind::command);
    set_glyph(g.more, L'\xE712');
    set_tip(g.back, t(Text::fm_m_back));
    set_tip(g.forward, t(Text::fm_m_forward));
    set_tip(g.up, t(Text::fm_m_up));
    set_tip(g.refresh, t(Text::fm_m_refresh));
    set_tip(g.plus, t(Text::fm_m_new_tab));
    set_tip(g.more, t(Text::ui_more));
    g.tree = tree(h, kTreeId);
    fill_tree();
    LOGFONTW lesser = {};
    GetObjectW(ui_font(), sizeof(lesser), &lesser);
    lesser.lfHeight = lesser.lfHeight * 85 / 100;
    g.small_font.reset(CreateFontIndirectW(&lesser));
    g.places = CreateWindowExW(0, kPlacesClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, h, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kPlacesId)), GetModuleHandleW(nullptr), nullptr);
    g.home = CreateWindowExW(0, kHomeClass, L"", WS_CHILD | WS_TABSTOP, 0, 0, 0, 0, h, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kHomeId)), GetModuleHandleW(nullptr), nullptr);
    load_bookmarks();
    build_side(); // the known folders come into it when they are read: take_places()
    SetWindowSubclass(g.list, list_proc, 1, 0);
    SetWindowSubclass(g.address, edit_proc, 1, 0);
    SetWindowSubclass(g.filter, edit_proc, 1, 0);
    show_chrome();
    if (g.view != fm::View::details) {
        show_view();
    }
    g.reader = std::jthread(read);
    g.side = std::jthread(side_work);
    ask_disks();
    input_method(false);
}

LRESULT notify(const NMHDR* n) {
    if (n->idFrom == kTreeId) {
        const auto* change = reinterpret_cast<const NMTREEVIEWW*>(n);
        if (n->code == TVN_ITEMEXPANDINGW && change->action == TVE_EXPAND) {
            open_node(change->itemNew.hItem);
        } else if (n->code == TVN_SELCHANGEDW && change->action != TVC_UNKNOWN) { // picked by the person, not by the program
            if (const Node* node = node_of(change->itemNew.hItem)) {
                go(std::wstring(node->path)); // a copy: reading the folder may grow g.nodes
            }
        }
        return 0;
    }
    if (n->idFrom != kListId) {
        return 0;
    }
    if (n->code == NM_CUSTOMDRAW) {
        const auto* c = reinterpret_cast<const NMLVCUSTOMDRAW*>(n);
        if (g.view == fm::View::details) {
            return CDRF_DODEFAULT; // its rows come by WM_DRAWITEM
        }
        if (c->nmcd.dwDrawStage == CDDS_PREPAINT) {
            return CDRF_NOTIFYITEMDRAW;
        }
        if (c->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
            draw_icon(c->nmcd.hdc, static_cast<int>(c->nmcd.dwItemSpec));
            return CDRF_SKIPDEFAULT;
        }
        return CDRF_DODEFAULT;
    }
    if (n->code == LVN_ODFINDITEMW) {
        return find_row(*reinterpret_cast<const NMLVFINDITEMW*>(n));
    }
    if (g.view != fm::View::details && (n->code == LVN_ITEMCHANGED || n->code == LVN_ODSTATECHANGED || n->code == LVN_ENDSCROLL || n->code == NM_SETFOCUS || n->code == NM_KILLFOCUS)) {
        InvalidateRect(g.list, nullptr, FALSE); // a mark is larger than what the list redraws
    }
    if (n->code == LVN_ENDSCROLL) {
        follow_name();
    }
    if (n->code == LVN_GETDISPINFOW) {
        auto* info = reinterpret_cast<NMLVDISPINFOW*>(const_cast<NMHDR*>(n));
        const fm::Entry* entry = entry_at(static_cast<std::size_t>(info->item.iItem));
        if (entry == nullptr) {
            return 0;
        }
        if ((info->item.mask & LVIF_TEXT) != 0 && info->item.cchTextMax > 0) {
            const std::wstring value = cell(*entry, static_cast<int>(g.columns[std::min(static_cast<std::size_t>(std::max(info->item.iSubItem, 0)), g.columns.size() - 1)]));
            const std::size_t fits = std::min(value.size(), static_cast<std::size_t>(info->item.cchTextMax) - 1);
            std::copy_n(value.data(), fits, info->item.pszText);
            info->item.pszText[fits] = L'\0';
        }
        if ((info->item.mask & LVIF_IMAGE) != 0) {
            describe(*entry, info->item.iImage, nullptr);
        }
        if ((info->item.mask & LVIF_STATE) != 0 && (info->item.stateMask & LVIS_CUT) != 0) {
            info->item.state = (info->item.state & ~static_cast<UINT>(LVIS_CUT)) | (is_cut(*entry) ? LVIS_CUT : 0U);
        }
    } else if (n->code == LVN_COLUMNCLICK) {
        const fm::SortBy by = g.columns[static_cast<std::size_t>(std::clamp(reinterpret_cast<const NMLISTVIEW*>(n)->iSubItem, 0, static_cast<int>(g.columns.size()) - 1))];
        sort_rows(by, by == g.sort_by ? !g.descending : by == fm::SortBy::date || by == fm::SortBy::size); // newest and biggest first
    } else if (n->code == LVN_BEGINDRAG) {
        if (in_folder_now()) { // drives are not dragged anywhere, nor what lies in the bin
            fm::ops::drag(g.main, selected_paths());
        }
    } else if (n->code == NM_DBLCLK) {
        const auto* click = reinterpret_cast<const NMITEMACTIVATE*>(n);
        if (click->iItem >= 0) {
            open_row(static_cast<std::size_t>(click->iItem));
        }
    } else if (n->code == LVN_ITEMCHANGED || n->code == LVN_ODSTATECHANGED) {
        if (!g_box.drawn) {
            show_status();
        }
    } else if (n->code == NM_RCLICK) {
        POINT at{};
        GetCursorPos(&at);
        context_menu(at);
    }
    return 0;
}

/// The Windows 11 look: tabs, then the way and the address, then the bar of commands, each a little higher than in the other looks.
void lay_out_fluent(int width, int height) {
    const int strip = px(40), way = px(44), tools = px(44), bar = strip + way + tools, foot = px(28), button = px(36), filter = std::min(px(260), width / 4);
    const int plus = px(32), count = static_cast<int>(g.tab_buttons.size());
    const int each = tab_width();
    for (int i = 0; i < count; ++i) {
        place(g.tab_buttons[static_cast<std::size_t>(i)], px(8) + i * each, px(6), each - px(2), strip - px(8));
    }
    place(g.plus, px(8) + count * each, px(6), plus, strip - px(8));
    int x = px(8);
    for (const HWND step : {g.back, g.forward, g.up, g.refresh}) {
        place(step, x, strip + px(6), button, px(32));
        x += button + px(2);
    }
    place(g.address, x + px(8), strip + px(9), std::max(width - x - px(24) - filter, px(40)), px(26));
    place(g.filter, width - px(8) - filter, strip + px(9), filter, px(26));
    // the commands that do not fit go into the menu of the "more" button
    std::vector<int> widths;
    for (const HWND tool : g.tools) {
        widths.push_back(command_width(tool));
    }
    const int more = command_width(g.more), gap = px(2);
    const int views = command_width(g.view_tools[0]) + command_width(g.view_tools[1]) + 2 * gap + px(8);
    const bool bin = is_bin(g.shown);
    const std::size_t shown = bin ? std::size(kTools) : fitting(widths, width - px(16) - more - gap - views, gap, 0); // in the bin none waits in the menu
    g.shown_tools = shown;
    x = px(8);
    for (std::size_t i = 0; i < std::size(g.tools); ++i) {
        ShowWindow(g.tools[i], (bin ? i == kDeleteTool : i < shown) ? SW_SHOW : SW_HIDE);
        if (!bin && i < shown) {
            place(g.tools[i], x, strip + way + px(4), widths[i], px(34));
            x += widths[i] + gap;
        }
    }
    for (const HWND tool : {g.bin_tools[0], g.tools[kDeleteTool], g.bin_tools[1]}) { // Restore, Delete (for good here), Empty
        if (tool != g.tools[kDeleteTool]) {
            ShowWindow(tool, bin ? SW_SHOW : SW_HIDE);
        }
        if (bin) {
            const int wide = command_width(tool);
            place(tool, x, strip + way + px(4), wide, px(34));
            x += wide + gap;
        }
    }
    x += px(8);
    for (const HWND tool : g.view_tools) {
        const int wide = command_width(tool);
        place(tool, x, strip + way + px(4), wide, px(34));
        x += wide + gap;
    }
    place(g.more, x, strip + way + px(4), more, px(34));
    const int tree = std::min(px(250), width / 3);
    place_side(0, bar, tree, std::max(height - bar - foot, 0));
    place(g.list, tree, bar, width - tree, std::max(height - bar - foot, 0));
    place(g.home, tree, bar, width - tree, std::max(height - bar - foot, 0));
    place(g.status, px(14), height - foot, std::max(width - px(28), 0), foot);
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == settings_message() && msg != 0) {
        show_chrome(); // the theme has the new colours already; the bar of commands and the menu change places
        if (g.view != fm::View::details) {
            show_view(); // the rows are as high as the look wants
        }
        return 0;
    }
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        const int width = static_cast<int>(c.cx), height = static_cast<int>(c.cy);
        if (g.bar) {
            lay_out_fluent(width, height);
            return 0;
        }
        const int strip = px(32), bar = strip + px(36), foot = px(24), button = px(32), filter = std::min(px(220), width / 4);
        // the tabs share the strip; many tabs get narrower ones
        const int plus = px(30), count = static_cast<int>(g.tab_buttons.size());
        const int each = tab_width();
        for (int i = 0; i < count; ++i) {
            place(g.tab_buttons[static_cast<std::size_t>(i)], px(4) + i * each, px(4), each - px(2), strip - px(6));
        }
        place(g.plus, px(4) + count * each, px(4), plus, strip - px(6));
        place(g.back, px(4), strip + px(4), button, px(28));
        place(g.forward, px(4) + button, strip + px(4), button, px(28));
        place(g.up, px(4) + button * 2, strip + px(4), button, px(28));
        place(g.address, px(10) + button * 3, strip + px(6), std::max(width - px(20) - button * 3 - filter, px(40)), px(24));
        place(g.filter, width - px(4) - filter, strip + px(6), filter, px(24));
        const int tree = std::min(px(230), width / 3);
        place_side(0, bar, tree, std::max(height - bar - foot, 0));
        place(g.list, tree, bar, width - tree, std::max(height - bar - foot, 0));
        place(g.home, tree, bar, width - tree, std::max(height - bar - foot, 0));
        place(g.status, px(8), height - foot, std::max(width - px(16), 0), foot);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.list);
        return 0;
    case WM_NOTIFY:
        return notify(reinterpret_cast<const NMHDR*>(lp));
    case WM_COMMAND:
        if (LOWORD(wp) == kFilterId) {
            if (HIWORD(wp) == EN_CHANGE) {
                show_rows({});
            }
        } else if (LOWORD(wp) == kNamingId) {
            if (HIWORD(wp) == EN_CHANGE) {
                follow_name(); // as wide as what is typed
            }
        } else if (LOWORD(wp) != kAddressId) {
            if (lp != 0 && LOWORD(wp) != kMoreId) {
                SetFocus(g.list); // a button keeps no focus: the keys go on working on the files
            }
            command(LOWORD(wp));
        }
        return 0;
    case kPacked: {
        const std::unique_ptr<Packed> result(reinterpret_cast<Packed*>(lp));
        g_packing = false;
        const bool looked = fm::packbox::close();
        const bool closing = !IsWindowVisible(h);
        const fm::Done step = result->step.front();
        const bool there = exists(step.to); // unpacked in part, when it was stopped or failed
        if (there) {
            remember(result->step);
        }
        if (result->code != 0 && result->code != ERROR_CANCELLED) {
            os_error(closing ? nullptr : h, result->about, result->code);
        }
        if (closing) { // the user closed the window before: it only waited for this
            DestroyWindow(h);
            return 0;
        }
        if (looked) {
            SetForegroundWindow(h);
            SetFocus(g.list);
        }
        if (there) {
            show_new(fm::parent_of(step.to).value_or(std::wstring()), {std::wstring(fm::leaf_of(step.to))}, result->code == 0);
        } else {
            reload();
        }
        return 0;
    }
    case WM_CLOSE:
        if (g_packing) { // an archive cut off half way would be no use to anyone
            ShowWindow(h, SW_HIDE);
            fm::packbox::show_now();
            return 0;
        }
        DestroyWindow(h);
        return 0;
    case kNamed:
        if (g_naming.edit != nullptr && g_naming.edit == reinterpret_cast<HWND>(lp) && GetFocus() != g_naming.edit) {
            end_naming(true);
        }
        return 0;
    case kSide:
        take_side();
        return 0;
    case kPictures:
        if (fm::pictures::take()) {
            InvalidateRect(g.list, nullptr, FALSE);
        }
        return 0;
    case kPlaces:
        take_places();
        return 0;
    case WM_APPCOMMAND: // the thumb buttons over anything but the list, and a keyboard's browser keys
        if (const UINT asked = GET_APPCOMMAND_LPARAM(lp); asked == APPCOMMAND_BROWSER_BACKWARD || asked == APPCOMMAND_BROWSER_FORWARD) {
            command(asked == APPCOMMAND_BROWSER_BACKWARD ? kBack : kForward);
            return TRUE;
        }
        return DefWindowProcW(h, msg, wp, lp);
    case WM_DEVICECHANGE:
        ask_disks(); // a stick went in or out
        return TRUE;
    case kLoaded:
        take_folder(static_cast<unsigned>(wp));
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && is_bin(g.shown)) {
            reload(); // nothing watches the bin: what another program deleted meanwhile shows now
        }
        return DefWindowProcW(h, msg, wp, lp); // the focus goes back to the control that had it
    case kChanged:
        SetTimer(h, kChangeTimer, 300, nullptr); // a copy of many files is one reload, not hundreds
        return 0;
    case WM_TIMER:
        if (wp == kChangeTimer) {
            KillTimer(h, kChangeTimer);
            reload();
        } else if (wp == kLateTimer) {
            KillTimer(h, kLateTimer);
            input_method(true);
            take_drops();
            AddClipboardFormatListener(h);
            read_cut();
        } else if (wp == kCutTimer) {
            read_cut();
        }
        return 0;
    case WM_CLIPBOARDUPDATE:
        read_cut();
        return 0;
    case WM_DESTROY:
        RemoveClipboardFormatListener(h);
        for (const HWND window : {g.list, g.places, g.tree, g.home}) {
            fm::ops::refuse_drops(window);
        }
        if (g.menu != nullptr && GetMenu(h) != g.menu) {
            DestroyMenu(g.menu); // the one in the window goes with it
        }
        g.side.request_stop();
        g.side_wake.notify_all();
        g.watcher = {};
        g.reader.request_stop();
        g.wake.notify_all();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    // a third of the start is waiting for answers that need no window: the shell's first ones, the program's icon
    // and the font's first use. They are asked for beside the making of the window.
    const std::future<void> icons = std::async(std::launch::async, warm_icons);
    apply_configured_language();
    const std::future<void> early = std::async(std::launch::async, read_early);
    const std::future<void> font = std::async(std::launch::async, [font = ui_font(), sample = std::wstring(t(Text::fm_title))] { warm_font(font, sample); });
    if (FAILED(OleInitialize(nullptr))) { // the clipboard and the shell's file operation need it
        return 1;
    }
    const auto ole = wil::scope_exit([] { OleUninitialize(); });
    WNDCLASSW places = {};
    places.lpfnWndProc = places_proc;
    places.hInstance = GetModuleHandleW(nullptr);
    places.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    places.lpszClassName = kPlacesClass;
    RegisterClassW(&places);
    WNDCLASSW home = places;
    home.lpfnWndProc = home_proc;
    home.style = CS_DBLCLKS;
    home.lpszClassName = kHomeClass;
    RegisterClassW(&home);
    const HWND main = window(L"WinCppFiles", t(Text::fm_title), 1180, 680, window_proc);
    if (main == nullptr) {
        return 1;
    }
    // wincpp-files [folder] | --bin: without one, or with one that is no path, "This PC"
    // Windows hands the shell's own folders over by their numbers: the Recycle Bin is one of ours too, the others
    // show as "This PC". A file's path opens its folder with the file selected ("show in folder").
    std::wstring_view rest = arguments != nullptr ? arguments : L"";
    while (!rest.empty() && rest.front() == L' ') {
        rest.remove_prefix(1);
    }
    if (rest.starts_with(fm::ops::kPickOption)) {
        // wincpp-files --pick "<file>": a window to pick a program in, for another program of ours that waits
        rest.remove_prefix(fm::ops::kPickOption.size());
        while (!rest.empty() && (rest.front() == L'"' || rest.front() == L' ')) {
            rest.remove_prefix(1);
        }
        while (!rest.empty() && (rest.back() == L'"' || rest.back() == L' ')) {
            rest.remove_suffix(1);
        }
        g.pick = rest;
    }
    const auto start = g.pick.empty() ? fm::typed_path(arguments != nullptr ? arguments : L"") : std::optional<std::wstring>(program_files().native());
    if (g.pick.empty() && arguments != nullptr && (std::wstring_view(arguments) == L"--bin" || StrStrIW(arguments, L"{645FF040-5081-101B-9F08-00AA002F954E}") != nullptr)) {
        g.tabs[g.tab] = fm::History(std::wstring(kBinPlace));
    } else if (start) {
        const DWORD attributes = GetFileAttributesW(start->c_str());
        const auto parent = fm::parent_of(*start);
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && parent) {
            g.select = {std::wstring(fm::leaf_of(*start))};
            g.tabs[g.tab] = fm::History(*parent);
        } else {
            g.tabs[g.tab] = fm::History(*start);
        }
    }
    show_place();
    reload();
    take_places();
    SetTimer(main, kLateTimer, USER_TIMER_MINIMUM, nullptr); // timers come after the drawing
    const Key keys[] = {{false, VK_F5, kRefresh}, {true, L'T', kNewTab}, {true, L'W', kCloseTab}, {true, VK_TAB, kNextTab},
        {false, VK_LEFT, kBack, true}, {false, VK_RIGHT, kForward, true}, {false, VK_UP, kUp, true}};
    int code = 0;
    {
        const fm::ops::LetFinish copies; // closed while dropped files are still copied: they arrive all the same
        code = run(main, keys);
    }
    g.reader = {};
    g.side = {};
    fm::pictures::stop();
    return code;
}
