// wincpp-files: the file manager. One folder as a list with icons; an address box, a filter, back/forward/up;
// open, cut, copy, paste, rename, delete into the Recycle Bin and properties, all through the shell's own file
// operation. A folder is read on a worker thread and read again when something in it changes.
// shortcut: one folder per window (no tabs, no tree), icons by file type (an .exe shows the generic program icon),
// and no drag and drop yet.
#include <algorithm>
#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

#include <commctrl.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/mft.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include "filecore.h"
#include "fileops.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace fm = wincpp::files;

namespace {

constexpr UINT kLoaded = WM_APP + 1;  // from the reader: wParam is the request's number
constexpr UINT kChanged = WM_APP + 2; // from the watcher: wParam is the number of the folder it watches
constexpr UINT_PTR kChangeTimer = 1;
constexpr UINT kBackId = 1, kForwardId = 2, kUpId = 3, kAddressId = 4, kFilterId = 5, kListId = 6, kStatusId = 7;
enum Command : UINT {
    kNewFolder = 1001, kNewWindow, kClose, kCut, kCopy, kPaste, kSelectAll, kRename, kDelete, kDeleteForGood, kHidden, kRefresh, kBack, kForward, kUp, kThisPc, kHome,
    kOpen, kCopyPath, kProperties,
};

struct Folder {
    unsigned number = 0;
    std::wstring path;
    std::vector<fm::Entry> entries;
    DWORD error = 0;
};

struct State {
    HWND main = nullptr, back = nullptr, forward = nullptr, up = nullptr, address = nullptr, filter = nullptr, list = nullptr, status = nullptr;
    fm::History history{std::wstring(fm::kThisPc)};
    std::vector<fm::Entry> entries; // of the folder shown
    std::vector<std::size_t> rows;  // list row -> entry
    std::wstring shown;             // the folder the entries belong to
    fm::SortBy sort_by = fm::SortBy::name;
    bool descending = false, show_hidden = false;
    unsigned asked = 0; // the number of the newest request
    std::map<std::wstring, int> icons;         // by extension; "\\" is a folder
    std::map<std::wstring, std::wstring> types; // by extension

    std::mutex lock; // what follows is shared with the reader
    std::condition_variable_any wake;
    std::optional<std::pair<unsigned, std::wstring>> request;
    std::optional<Folder> answer;
    std::jthread reader, watcher;
};
State g;

// ---- the reader: a folder on a slow disk or a sleeping network share must not freeze the window ----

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

Folder read_folder(unsigned number, const std::wstring& path) {
    Folder out{number, path, {}, 0};
    if (path.empty()) {
        out.entries = read_drives();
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

/// The icon and the type's name come from the extension alone: no file is opened for them.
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
    if (type != nullptr) {
        *type = g.types[key];
    }
}

std::wstring date_text(std::uint64_t written) {
    if (written == 0) {
        return {};
    }
    const FILETIME utc = {static_cast<DWORD>(written), static_cast<DWORD>(written >> 32)};
    SYSTEMTIME universal = {}, local = {};
    if (!FileTimeToSystemTime(&utc, &universal) || !SystemTimeToTzSpecificLocalTime(nullptr, &universal, &local)) {
        return {};
    }
    wchar_t date[64] = {}, time[64] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, time, 64);
    return std::wstring(date) + L" " + time;
}

std::wstring cell(const fm::Entry& entry, int column) {
    const bool drive = g.shown.empty();
    switch (column) {
    case 0:
        return entry.name;
    case 1:
        return drive ? std::wstring() : date_text(entry.written);
    case 2: {
        if (drive && !entry.detail.empty()) {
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
        return fm::size_text(entry);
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
    for (const std::size_t row : selected_rows()) {
        if (const fm::Entry* entry = entry_at(row)) {
            out.push_back(fm::join(g.shown, entry->name));
        }
    }
    return out;
}

void show_status() {
    const std::vector<std::size_t> picked = selected_rows();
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
    set_text(g.status, folders || g.shown.empty() ? tf<Text::fm_selected>(picked.size()) : tf<Text::fm_selected_size>(picked.size(), mft::human_size(bytes)));
}

/// Sorts and filters what is loaded and shows it; the rows named in `keep` stay selected.
void show_rows(const std::vector<std::wstring>& keep) {
    fm::sort_entries(g.entries, g.sort_by, g.descending);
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
    show_sort(g.list, static_cast<int>(g.sort_by), g.descending);
    InvalidateRect(g.list, nullptr, FALSE);
    show_status();
}

// ---- going places ----

void ask(const std::wstring& path) {
    {
        const std::lock_guard guard(g.lock);
        g.request.emplace(++g.asked, path);
    }
    g.wake.notify_one();
}

void show_place() {
    const std::wstring& path = g.history.current();
    set_text(g.address, path.empty() ? std::wstring(t(Text::fm_this_pc)) : path);
    set_text(g.main, std::wstring(path.empty() ? t(Text::fm_this_pc) : fm::leaf_of(path)) + L" - " + std::wstring(t(Text::fm_title)));
    EnableWindow(g.back, g.history.can_back());
    EnableWindow(g.forward, g.history.can_forward());
    EnableWindow(g.up, fm::parent_of(path).has_value());
}

void go(const std::wstring& path) {
    g.history.go(path);
    set_text(g.filter, L"");
    show_place();
    ask(path);
}

void reload() {
    ask(g.history.current());
}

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
            if (g.history.back()) {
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
        g.watcher = {};
        if (!folder->path.empty()) {
            g.watcher = std::jthread(watch, folder->path, number);
        }
    }
    g.shown = std::move(folder->path);
    g.entries = std::move(folder->entries);
    show_rows(keep);
    if (!same) {
        ListView_EnsureVisible(g.list, 0, FALSE);
    }
}

void open_row(std::size_t row) {
    const fm::Entry* entry = entry_at(row);
    if (entry == nullptr) {
        return;
    }
    const std::wstring path = fm::join(g.shown, entry->name);
    if (entry->folder) {
        go(path);
    } else {
        ShellExecuteW(g.main, nullptr, path.c_str(), nullptr, g.shown.c_str(), SW_SHOWNORMAL);
    }
}

void go_typed() {
    const std::wstring typed = text(g.address);
    if (typed == t(Text::fm_this_pc)) {
        go(std::wstring(fm::kThisPc));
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

// ---- commands ----

void rename_selected() {
    const std::vector<std::size_t> picked = selected_rows();
    const fm::Entry* entry = picked.size() == 1 ? entry_at(picked[0]) : nullptr;
    if (entry == nullptr || g.shown.empty()) {
        return;
    }
    const std::wstring old_name = entry->name;
    const auto name = prompt(g.main, t(Text::fm_m_rename), old_name);
    if (!name || *name == old_name) {
        return;
    }
    if (const auto problem = fm::name_problem(*name)) {
        info(g.main, t(*problem));
        return;
    }
    if (fm::ops::rename(g.main, fm::join(g.shown, old_name), *name)) {
        reload();
    }
}

void new_folder() {
    if (g.shown.empty()) {
        return;
    }
    const std::wstring suggested = fm::free_name(t(Text::fm_new_folder), [](const std::wstring& name) {
        return GetFileAttributesW(fm::join(g.shown, name).c_str()) != INVALID_FILE_ATTRIBUTES;
    });
    const auto name = prompt(g.main, t(Text::fm_m_new_folder), suggested);
    if (!name) {
        return;
    }
    if (const auto problem = fm::name_problem(*name)) {
        info(g.main, t(*problem));
        return;
    }
    if (fm::ops::new_folder(g.main, g.shown, *name)) {
        reload();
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

void command(UINT id) {
    const std::vector<std::wstring> paths = selected_paths();
    const bool in_folder = !g.shown.empty(); // "This PC" lists drives: nothing there is cut, renamed or deleted
    switch (id) {
    case kBackId:
    case kBack:
        if (g.history.back()) {
            set_text(g.filter, L"");
            show_place();
            reload();
        }
        break;
    case kForwardId:
    case kForward:
        if (g.history.forward()) {
            set_text(g.filter, L"");
            show_place();
            reload();
        }
        break;
    case kUpId:
    case kUp:
        if (const auto parent = fm::parent_of(g.history.current())) {
            go(*parent);
        }
        break;
    case kThisPc:
        go(std::wstring(fm::kThisPc));
        break;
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
    case kHidden:
        g.show_hidden = !g.show_hidden;
        CheckMenuItem(GetMenu(g.main), kHidden, MF_BYCOMMAND | (g.show_hidden ? MF_CHECKED : MF_UNCHECKED));
        show_rows({});
        break;
    case kOpen:
        if (const std::vector<std::size_t> picked = selected_rows(); picked.size() == 1) {
            open_row(picked[0]);
        }
        break;
    case kNewFolder:
        new_folder();
        break;
    case kNewWindow: {
        wchar_t exe[MAX_PATH * 2] = {};
        if (GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe))) != 0) {
            const std::wstring argument = L"\"" + g.history.current() + (g.history.current().ends_with(L'\\') ? L"\\\"" : L"\"");
            ShellExecuteW(g.main, nullptr, exe, g.history.current().empty() ? nullptr : argument.c_str(), nullptr, SW_SHOWNORMAL);
        }
        break;
    }
    case kClose:
        DestroyWindow(g.main);
        break;
    case kCut:
    case kCopy:
        if (in_folder && !paths.empty()) {
            fm::ops::to_clipboard(paths, id == kCut);
        }
        break;
    case kPaste:
        if (in_folder && fm::ops::paste(g.main, g.shown)) {
            reload();
        }
        break;
    case kSelectAll:
        ListView_SetItemState(g.list, -1, LVIS_SELECTED, LVIS_SELECTED);
        break;
    case kRename:
        rename_selected();
        break;
    case kDelete:
    case kDeleteForGood:
        if (in_folder && !paths.empty() && fm::ops::remove(g.main, paths, id == kDeleteForGood)) {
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
        break;
    }
}

/// The right-click menu of the selection, or of the folder when nothing is selected.
void context_menu(POINT at) {
    const std::size_t picked = selected_rows().size();
    const bool in_folder = !g.shown.empty();
    std::vector<std::wstring> labels;
    std::vector<UINT> commands;
    const auto offer = [&](Text label, UINT id) {
        labels.emplace_back(t(label));
        commands.push_back(id);
    };
    if (picked == 1) {
        offer(Text::fm_m_open, kOpen);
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
    }
    if (picked == 0 && in_folder) {
        offer(Text::fm_m_new_folder, kNewFolder);
        offer(Text::fm_m_refresh, kRefresh);
    }
    if (picked <= 1 && (in_folder || picked == 1)) {
        offer(Text::fm_m_properties, kProperties);
    }
    if (labels.empty()) {
        return;
    }
    if (const auto choice = pick(g.main, labels, std::nullopt, at.x, at.y)) {
        command(commands[*choice]);
    }
}

// ---- the window ----

/// The keys of the list that are not letters to jump to.
LRESULT CALLBACK list_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    const bool control = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (msg == WM_SYSKEYDOWN && (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP)) {
        command(wp == VK_LEFT ? kBack : wp == VK_RIGHT ? kForward : kUp);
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
        } else if (control && shift && wp == L'N') {
            id = kNewFolder;
        } else if (control && wp == L'N') {
            id = kNewWindow;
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

void create(HWND h) {
    g.main = h;
    hook_theme(h);
    const Menu menus[] = {
        {std::wstring(t(Text::fm_m_file)), {{kNewFolder, std::wstring(t(Text::fm_m_new_folder)) + L"\tCtrl+Shift+N"}, {kNewWindow, std::wstring(t(Text::fm_m_new_window)) + L"\tCtrl+N"},
            {0, {}}, {kProperties, std::wstring(t(Text::fm_m_properties)) + L"\tAlt+Enter"}, {0, {}}, {kClose, std::wstring(t(Text::fm_m_close)) + L"\tAlt+F4"}}},
        {std::wstring(t(Text::fm_m_edit)), {{kCut, std::wstring(t(Text::fm_m_cut)) + L"\tCtrl+X"}, {kCopy, std::wstring(t(Text::fm_m_copy)) + L"\tCtrl+C"},
            {kPaste, std::wstring(t(Text::fm_m_paste)) + L"\tCtrl+V"}, {kCopyPath, std::wstring(t(Text::fm_m_copy_path)) + L"\tCtrl+Shift+C"}, {0, {}},
            {kSelectAll, std::wstring(t(Text::fm_m_select_all)) + L"\tCtrl+A"}, {0, {}}, {kRename, std::wstring(t(Text::fm_m_rename)) + L"\tF2"},
            {kDelete, std::wstring(t(Text::fm_m_delete)) + L"\tDel"}}},
        {std::wstring(t(Text::fm_m_view)), {{kHidden, std::wstring(t(Text::fm_m_hidden))}, {kRefresh, std::wstring(t(Text::fm_m_refresh)) + L"\tF5"}}},
        {std::wstring(t(Text::fm_m_go)), {{kBack, std::wstring(t(Text::fm_m_back)) + L"\tAlt+Left"}, {kForward, std::wstring(t(Text::fm_m_forward)) + L"\tAlt+Right"},
            {kUp, std::wstring(t(Text::fm_m_up)) + L"\tBackspace"}, {0, {}}, {kThisPc, std::wstring(t(Text::fm_this_pc))}, {kHome, std::wstring(t(Text::fm_m_home))}}},
    };
    set_menu(h, menus);
    g.back = ctl(h, L"BUTTON", L"\x2190", WS_TABSTOP, 0, kBackId);
    g.forward = ctl(h, L"BUTTON", L"\x2192", WS_TABSTOP, 0, kForwardId);
    g.up = ctl(h, L"BUTTON", L"\x2191", WS_TABSTOP, 0, kUpId);
    for (const HWND button : {g.back, g.forward, g.up}) {
        set_kind(button, Kind::flat);
    }
    g.address = ctl(h, L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, kAddressId);
    g.filter = ctl(h, L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, kFilterId);
    SendMessageW(g.filter, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(t(Text::fm_filter).data()));
    const Column columns[] = {{std::wstring(t(Text::fm_col_name)), 400}, {std::wstring(t(Text::fm_col_date)), 150}, {std::wstring(t(Text::fm_col_type)), 190},
        {std::wstring(t(Text::fm_col_size)), 200, true}};
    g.list = virtual_list(h, kListId, columns);
    // the system's icon list is shared by every program: the list must not destroy it
    SetWindowLongPtrW(g.list, GWL_STYLE, (GetWindowLongPtrW(g.list, GWL_STYLE) | LVS_SHAREIMAGELISTS) & ~static_cast<LONG_PTR>(LVS_SINGLESEL));
    SHFILEINFOW info = {};
    const auto system_icons = reinterpret_cast<HIMAGELIST>(SHGetFileInfoW(L"C:\\", FILE_ATTRIBUTE_DIRECTORY, &info, sizeof(info), SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES));
    ListView_SetImageList(g.list, system_icons, LVSIL_SMALL);
    g.status = ctl(h, L"STATIC", L"", SS_LEFTNOWORDWRAP | SS_CENTERIMAGE, 0, kStatusId);
    SetWindowSubclass(g.list, list_proc, 1, 0);
    SetWindowSubclass(g.address, edit_proc, 1, 0);
    SetWindowSubclass(g.filter, edit_proc, 1, 0);
    attach_theme(h);
    g.reader = std::jthread(read);
}

void notify(const NMHDR* n) {
    if (n->idFrom != kListId) {
        return;
    }
    if (n->code == LVN_GETDISPINFOW) {
        auto* info = reinterpret_cast<NMLVDISPINFOW*>(const_cast<NMHDR*>(n));
        const fm::Entry* entry = entry_at(static_cast<std::size_t>(info->item.iItem));
        if (entry == nullptr) {
            return;
        }
        if ((info->item.mask & LVIF_TEXT) != 0 && info->item.cchTextMax > 0) {
            const std::wstring value = cell(*entry, info->item.iSubItem);
            const std::size_t fits = std::min(value.size(), static_cast<std::size_t>(info->item.cchTextMax) - 1);
            std::copy_n(value.data(), fits, info->item.pszText);
            info->item.pszText[fits] = L'\0';
        }
        if ((info->item.mask & LVIF_IMAGE) != 0) {
            describe(*entry, info->item.iImage, nullptr);
        }
    } else if (n->code == LVN_COLUMNCLICK) {
        const auto by = static_cast<fm::SortBy>(std::clamp(reinterpret_cast<const NMLISTVIEW*>(n)->iSubItem, 0, 3));
        g.descending = by == g.sort_by ? !g.descending : by == fm::SortBy::date || by == fm::SortBy::size; // newest and biggest first
        g.sort_by = by;
        std::vector<std::wstring> keep;
        for (const std::size_t row : selected_rows()) {
            if (const fm::Entry* entry = entry_at(row)) {
                keep.push_back(entry->name);
            }
        }
        show_rows(keep);
    } else if (n->code == NM_DBLCLK) {
        const auto* click = reinterpret_cast<const NMITEMACTIVATE*>(n);
        if (click->iItem >= 0) {
            open_row(static_cast<std::size_t>(click->iItem));
        }
    } else if (n->code == LVN_ITEMCHANGED || n->code == LVN_ODSTATECHANGED) {
        show_status();
    } else if (n->code == NM_RCLICK) {
        POINT at{};
        GetCursorPos(&at);
        context_menu(at);
    }
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        const int width = static_cast<int>(c.cx), height = static_cast<int>(c.cy);
        const int bar = px(36), foot = px(24), button = px(32), filter = std::min(px(220), width / 4);
        place(g.back, px(4), px(4), button, px(28));
        place(g.forward, px(4) + button, px(4), button, px(28));
        place(g.up, px(4) + button * 2, px(4), button, px(28));
        place(g.address, px(10) + button * 3, px(6), std::max(width - px(20) - button * 3 - filter, px(40)), px(24));
        place(g.filter, width - px(4) - filter, px(6), filter, px(24));
        place(g.list, 0, bar, width, std::max(height - bar - foot, 0));
        place(g.status, px(8), height - foot, std::max(width - px(16), 0), foot);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.list);
        return 0;
    case WM_NOTIFY:
        notify(reinterpret_cast<const NMHDR*>(lp));
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == kFilterId) {
            if (HIWORD(wp) == EN_CHANGE) {
                show_rows({});
            }
        } else if (LOWORD(wp) != kAddressId) {
            command(LOWORD(wp));
        }
        return 0;
    case kLoaded:
        take_folder(static_cast<unsigned>(wp));
        return 0;
    case kChanged:
        SetTimer(h, kChangeTimer, 300, nullptr); // a copy of many files is one reload, not hundreds
        return 0;
    case WM_TIMER:
        if (wp == kChangeTimer) {
            KillTimer(h, kChangeTimer);
            reload();
        }
        return 0;
    case WM_DESTROY:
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
    apply_configured_language();
    if (FAILED(OleInitialize(nullptr))) { // the clipboard and the shell's file operation need it
        return 1;
    }
    const auto ole = wil::scope_exit([] { OleUninitialize(); });
    const HWND main = window(L"WinCppFiles", t(Text::fm_title), 1000, 640, window_proc);
    if (main == nullptr) {
        return 1;
    }
    // wincpp-files [folder]: without one, or with one that is no path, "This PC"
    const auto start = fm::typed_path(arguments != nullptr ? arguments : L"");
    if (start) {
        g.history = fm::History(*start);
    }
    show_place();
    reload();
    const Key keys[] = {{false, VK_F5, kRefresh}};
    const int code = run(main, keys);
    g.reader = {};
    return code;
}
