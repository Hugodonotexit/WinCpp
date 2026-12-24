// wincpp-disks: disks, partitions and volumes; open, rename, re-letter, format, delete, resize and create (all but
// open need administrator). Format is Windows' own dialog, the rest its Storage cmdlets, so their refusals apply too.
// On top of that: only lettered volumes can be destroyed (never EFI, recovery or the like), never the system
// drive or the one this program runs from, and only after the letter is typed.
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/mft.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include <shellapi.h>
#include <shlobj.h>
#include <winioctl.h>

#include "diskrules.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace dk = wincpp::disks;

namespace {

constexpr UINT kListId = 1;
enum Command : UINT { kOpen = 1001, kRename, kLetter, kRefresh, kElevate, kFormat, kResize, kCreate, kDelete };

struct Volume {
    std::wstring guid;  // \\?\Volume{..}\ as Windows names it
    std::wstring mount; // "C:\" or empty
    std::wstring label, file_system;
    std::uint64_t free = 0;
    std::optional<std::pair<DWORD, LONGLONG>> disk; // disk number and starting offset
};

struct Row {
    std::optional<Volume> volume;
    std::optional<DWORD> disk; // set on a disk line
};

struct State {
    HWND main = nullptr, list = nullptr;
    std::vector<Row> rows; // one per list row
};
State g;

using FindVolume = wil::unique_any<HANDLE, decltype(&::FindVolumeClose), ::FindVolumeClose, wil::details::pointer_access_all, HANDLE, INT_PTR, -1>;

/// Opened with no access rights: the queries below need none, so no administrator either.
wil::unique_hfile device(const std::wstring& path) {
    return wil::unique_hfile(CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
}

/// The result of an ioctl in a buffer aligned for its structures; empty when it failed.
std::vector<std::uint64_t> ioctl(HANDLE h, DWORD code, const void* input = nullptr, DWORD input_size = 0) {
    std::vector<std::uint64_t> out(4096);
    DWORD used = 0;
    if (!DeviceIoControl(h, code, const_cast<void*>(input), input_size, out.data(), static_cast<DWORD>(out.size() * sizeof(std::uint64_t)), &used, nullptr)) {
        out.clear();
    }
    return out;
}

std::vector<Volume> volumes() {
    std::vector<Volume> all;
    wchar_t name[64] = {};
    const FindVolume find(FindFirstVolumeW(name, static_cast<DWORD>(std::size(name))));
    if (!find) {
        return all;
    }
    do {
        Volume v;
        v.guid = name;
        wchar_t paths[1024] = {};
        DWORD used = 0;
        if (GetVolumePathNamesForVolumeNameW(name, paths, static_cast<DWORD>(std::size(paths)), &used)) {
            v.mount = paths; // the first of the list
        }
        wchar_t label[MAX_PATH + 1] = {}, file_system[MAX_PATH + 1] = {};
        if (GetVolumeInformationW(name, label, static_cast<DWORD>(std::size(label)), nullptr, nullptr, nullptr, file_system, static_cast<DWORD>(std::size(file_system)))) {
            v.label = label;
            v.file_system = file_system;
        }
        ULARGE_INTEGER free{};
        if (GetDiskFreeSpaceExW(name, &free, nullptr, nullptr)) {
            v.free = free.QuadPart;
        }
        std::wstring path = v.guid;
        if (!path.empty() && path.back() == L'\\') {
            path.pop_back(); // with the slash it is the volume's root folder, without it the volume
        }
        if (const wil::unique_hfile h = device(path)) {
            const auto buffer = ioctl(h.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS);
            if (!buffer.empty()) {
                const auto* extents = reinterpret_cast<const VOLUME_DISK_EXTENTS*>(buffer.data());
                if (extents->NumberOfDiskExtents > 0) {
                    v.disk = {extents->Extents[0].DiskNumber, extents->Extents[0].StartingOffset.QuadPart};
                }
            }
        }
        all.push_back(std::move(v));
    } while (FindNextVolumeW(find.get(), name, static_cast<DWORD>(std::size(name))));
    return all;
}

std::wstring model(HANDLE disk) {
    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;
    const auto buffer = ioctl(disk, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query));
    if (buffer.empty()) {
        return {};
    }
    const std::size_t size = buffer.size() * sizeof(std::uint64_t);
    const std::size_t offset = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buffer.data())->ProductIdOffset;
    if (offset == 0 || offset >= size) {
        return {};
    }
    const char* text = reinterpret_cast<const char*>(buffer.data()) + offset;
    std::string name(text, strnlen(text, size - offset));
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
    return to_wide(name);
}

void add(const std::wstring& what, const std::wstring& size, const Volume* v, Row row) {
    const std::wstring cells[] = {what, v ? v->mount : L"", v ? v->label : L"", v ? v->file_system : L"", size,
        v && !v->file_system.empty() ? mft::human_size(v->free) : L""};
    add_row(g.list, cells);
    g.rows.push_back(std::move(row));
}

void load() {
    std::vector<Volume> left = volumes();
    clear_list(g.list);
    g.rows.clear();
    for (DWORD n = 0; n < 64; ++n) {
        const wil::unique_hfile h = device(L"\\\\.\\PhysicalDrive" + std::to_wstring(n));
        if (!h) {
            continue;
        }
        const auto geometry = ioctl(h.get(), IOCTL_DISK_GET_DRIVE_GEOMETRY_EX);
        const std::uint64_t size = geometry.empty() ? 0 : static_cast<std::uint64_t>(reinterpret_cast<const DISK_GEOMETRY_EX*>(geometry.data())->DiskSize.QuadPart);
        add(tf<Text::dk_disk>(std::to_wstring(n), model(h.get())), mft::human_size(size), nullptr, Row{std::nullopt, n});
        const auto buffer = ioctl(h.get(), IOCTL_DISK_GET_DRIVE_LAYOUT_EX);
        if (buffer.empty()) {
            continue;
        }
        const auto* layout = reinterpret_cast<const DRIVE_LAYOUT_INFORMATION_EX*>(buffer.data());
        const DWORD count = std::min<DWORD>(layout->PartitionCount, 128); // 128 entries fit the buffer with room to spare
        for (DWORD i = 0; i < count; ++i) {
            const PARTITION_INFORMATION_EX& p = layout->PartitionEntry[i];
            if (p.PartitionLength.QuadPart == 0 || p.PartitionNumber == 0) {
                continue;
            }
            std::optional<Volume> volume;
            const auto found = std::find_if(left.begin(), left.end(), [&](const Volume& v) { return v.disk && v.disk->first == n && v.disk->second == p.StartingOffset.QuadPart; });
            if (found != left.end()) {
                volume = std::move(*found);
                left.erase(found);
            }
            const std::wstring what = L"    " + std::wstring(t(Text::dk_partition)) + L" " + std::to_wstring(p.PartitionNumber);
            const std::wstring length = mft::human_size(static_cast<std::uint64_t>(p.PartitionLength.QuadPart));
            add(what, length, volume ? &*volume : nullptr, Row{volume, std::nullopt});
        }
    }
    // optical drives, RAM disks: volumes on no listed disk
    for (Volume& v : left) {
        add(std::wstring(t(Text::dk_other)), L"", &v, Row{v, std::nullopt});
    }
}

std::optional<Volume> current() {
    const auto row = selected_row(g.list);
    if (row && *row < g.rows.size() && g.rows[*row].volume) {
        return g.rows[*row].volume;
    }
    info(g.main, t(Text::dk_select_volume));
    return std::nullopt;
}

/// Why a change did not happen: without administrator rights that is the reason worth showing.
void failed(std::wstring_view what, DWORD code) {
    if (!is_elevated()) {
        if (confirm(g.main, t(Text::dk_need_admin))) {
            PostMessageW(g.main, WM_COMMAND, kElevate, 0); // posted: the caller is not through with its row yet
        }
    } else {
        os_error(g.main, what, code);
    }
}

std::wstring environment(const wchar_t* name, const wchar_t* fallback) {
    wchar_t value[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(name, value, MAX_PATH);
    return n == 0 || n >= MAX_PATH ? std::wstring(fallback) : std::wstring(value, n);
}

void rename() {
    const auto v = current();
    if (!v) {
        return;
    }
    const auto label = prompt(g.main, t(Text::dk_new_label), v->label);
    if (!label) {
        return;
    }
    if (!SetVolumeLabelW(v->guid.c_str(), label->c_str())) {
        failed(v->guid, GetLastError());
    }
    load();
}

void change_letter() {
    const auto v = current();
    if (!v) {
        return;
    }
    if (iequals(v->mount, environment(L"SystemDrive", L"C:") + L"\\")) {
        info(g.main, t(Text::dk_system_letter));
        return;
    }
    if (!v->mount.empty() && v->mount.size() != 3) {
        info(g.main, t(Text::dk_folder_mount));
        return;
    }
    const auto typed = prompt(g.main, t(Text::dk_new_letter), v->mount.substr(0, 1));
    if (!typed) {
        return;
    }
    std::optional<std::wstring> next;
    if (typed->find_first_not_of(L" \t") != std::wstring::npos) {
        next = dk::mount_point(*typed);
        if (!next || (GetLogicalDrives() & (1U << ((*next)[0] - L'A'))) != 0) {
            info(g.main, t(Text::dk_letter_taken));
            return;
        }
    }
    if (!v->mount.empty() && !confirm(g.main, tf<Text::dk_letter_ask>(v->mount))) {
        return;
    }
    // a volume holds one letter here: free the old one first and give it back if the new one fails
    if (!v->mount.empty() && !DeleteVolumeMountPointW(v->mount.c_str())) {
        failed(v->mount, GetLastError());
        return;
    }
    if (next && !SetVolumeMountPointW(next->c_str(), v->guid.c_str())) {
        const DWORD code = GetLastError();
        if (!v->mount.empty()) {
            SetVolumeMountPointW(v->mount.c_str(), v->guid.c_str());
        }
        failed(*next, code);
    }
    load();
}

void open() {
    const auto v = current();
    if (v && !v->mount.empty()) {
        ShellExecuteW(g.main, L"open", v->mount.c_str(), nullptr, nullptr, SW_SHOW);
    }
}

struct Target {
    Volume volume;
    wchar_t letter;
};
/// The selected volume when it may be destroyed; says why not otherwise.
std::optional<Target> target() {
    auto v = current();
    if (!v) {
        return std::nullopt;
    }
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const auto letter = dk::destructible(v->mount, environment(L"SystemDrive", L"C:"), exe);
    if (!letter) {
        info(g.main, t(Text::dk_only_lettered));
        return std::nullopt;
    }
    return Target{std::move(*v), *letter};
}

bool typed_letter(const std::wstring& what, wchar_t letter) {
    const auto typed = prompt(g.main, tf<Text::dk_type_letter>(what, std::wstring(1, letter)), L"");
    return typed && dk::confirms(*typed, letter);
}

/// Runs one Storage command and reloads the list.
void storage(const std::wstring& command) {
    wchar_t system[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(system, MAX_PATH);
    const std::filesystem::path shell = std::filesystem::path(std::wstring(system, n < MAX_PATH ? n : 0)) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
    // shortcut: the window waits for the command; move to a thread if a resize takes too long to sit through
    const HCURSOR before = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    const auto ran = run_captured(shell, dk::powershell_arguments(command));
    SetCursor(before);
    if (!ran) {
        info(g.main, ran.error().message);
    } else if (ran.value().code != 0) {
        const std::wstring reason = dk::failure_reason(to_wide(ran.value().output));
        const std::wstring more = reason.empty() ? std::wstring() : L"\n\n" + reason;
        if (is_elevated()) {
            info(g.main, std::wstring(t(Text::dk_refused)) + more);
        } else if (confirm(g.main, std::wstring(t(Text::dk_need_admin)) + more)) {
            PostMessageW(g.main, WM_COMMAND, kElevate, 0);
        }
    }
    load();
}

void format_volume() {
    const auto chosen = target();
    if (!chosen) {
        return;
    }
    // Windows' own dialog: it shows what will be lost and asks again
    const DWORD code = SHFormatDrive(g.main, static_cast<UINT>(chosen->letter - L'A'), SHFMT_ID_DEFAULT, 0);
    if (code == SHFMT_ERROR || code == SHFMT_NOFORMAT) {
        info(g.main, t(Text::dk_not_formatted));
    }
    load();
}

void remove() {
    const auto chosen = target();
    if (!chosen) {
        return;
    }
    const std::wstring what = tf<Text::dk_delete_ask>(std::wstring(1, chosen->letter), chosen->volume.label);
    if (confirm(g.main, what) && typed_letter(what, chosen->letter)) {
        storage(dk::remove_command(chosen->letter));
    }
}

void resize() {
    const auto chosen = target();
    if (!chosen) {
        return;
    }
    const std::wstring letter(1, chosen->letter);
    const auto typed = prompt(g.main, tf<Text::dk_new_size>(letter), L"");
    if (!typed) {
        return;
    }
    const auto bytes = dk::gigabytes(*typed);
    if (!bytes) {
        info(g.main, t(Text::dk_not_a_size));
        return;
    }
    const std::wstring what = tf<Text::dk_resize_ask>(letter, *typed);
    if (confirm(g.main, what) && typed_letter(what, chosen->letter)) {
        storage(dk::resize_command(chosen->letter, *bytes));
    }
}

/// A new NTFS volume in the free space of the selected disk; nothing existing is touched.
void create_volume() {
    const auto row = selected_row(g.list);
    if (!row || *row >= g.rows.size() || !g.rows[*row].disk) {
        info(g.main, t(Text::dk_select_disk));
        return;
    }
    const DWORD disk = *g.rows[*row].disk;
    const auto typed = prompt(g.main, t(Text::dk_create_size), L"");
    if (!typed) {
        return;
    }
    std::optional<std::uint64_t> bytes;
    if (typed->find_first_not_of(L" \t") != std::wstring::npos) {
        bytes = dk::gigabytes(*typed);
        if (!bytes) {
            info(g.main, t(Text::dk_not_a_size));
            return;
        }
    }
    if (confirm(g.main, tf<Text::dk_create_ask>(std::to_wstring(disk)))) {
        storage(dk::create_command(disk, bytes));
    }
}

void create(HWND h) {
    g.main = h;
    const Column columns[] = {{std::wstring(t(Text::dk_col_what)), 260}, {std::wstring(t(Text::dk_col_letter)), 60}, {std::wstring(t(Text::dk_col_label)), 150},
        {std::wstring(t(Text::dk_col_fs)), 110}, {std::wstring(t(Text::dk_col_size)), 90}, {std::wstring(t(Text::dk_col_free)), 90}};
    g.list = list(h, kListId, columns);
    const auto item = [](UINT id, Text name, const wchar_t* key = L"") { return MenuItem{id, std::wstring(t(name)) + key}; };
    const Menu menus[] = {{std::wstring(t(Text::dk_action)), {item(kOpen, Text::dk_open), item(kRename, Text::dk_rename), item(kLetter, Text::dk_letter), {0, L""},
        item(kFormat, Text::dk_format), item(kResize, Text::dk_resize), item(kCreate, Text::dk_create), item(kDelete, Text::dk_delete), {0, L""},
        item(kRefresh, Text::dk_refresh, L"\tF5"), item(kElevate, Text::dk_elevate)}}};
    set_menu(h, menus);
    load();
}

void command(HWND h, UINT id) {
    switch (id) {
    case kOpen: open(); break;
    case kRename: rename(); break;
    case kLetter: change_letter(); break;
    case kRefresh: load(); break;
    case kElevate:
        if (relaunch_elevated(L"")) {
            DestroyWindow(h);
        }
        break;
    case kFormat: format_volume(); break;
    case kResize: resize(); break;
    case kCreate: create_volume(); break;
    case kDelete: remove(); break;
    default: break;
    }
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        place(g.list, 0, 0, c.cx, c.cy);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.list);
        return 0;
    case WM_NOTIFY: {
        const auto* n = reinterpret_cast<const NMHDR*>(lp);
        if (n->idFrom == kListId && n->code == NM_DBLCLK && selected_row(g.list)) {
            const auto row = selected_row(g.list);
            if (*row < g.rows.size() && g.rows[*row].volume) {
                open();
            }
        }
        return 0;
    }
    case WM_COMMAND:
        if (lp == 0) { // menu and keys only
            command(h, LOWORD(wp));
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    apply_configured_language();
    const HWND main = window(L"WinCppDisks", t(Text::dk_title), 840, 480, window_proc);
    const Key keys[] = {{false, VK_F5, kRefresh}};
    return run(main, keys);
}
