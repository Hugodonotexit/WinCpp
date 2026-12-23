// wincpp-openwith "<file>": which program should open this file? Windows starts it where it would show "Pick an app":
// for a file whose kind no program is registered for (installer component `openwith`). A program that is ticked to
// be used always is written down for this user; a kind of file that has a program already is Windows' to change.
// The links of Xbox Game Bar come here as well and end without a window.

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <windows.h>

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/text.h>
#include <wincpp/ui/ui.h>

#include "openers.h"
#include "openwithcore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace ow = wincpp::openwith;
namespace ops = wincpp::files::ops;

namespace {

constexpr UINT kList = 1, kAlways = 2, kOther = 3, kOpen = 4, kCancel = 5, kName = 6, kAbout = 7;
constexpr int kIcon = 24;
constexpr wchar_t kClasses[] = LR"(HKCU\Software\Classes\)";

struct Row {
    std::wstring name, program; // `program`: its exe, where Windows tells it
    std::optional<ops::Opener> opener; // nothing: the program is started with the file
};

struct {
    HWND main = nullptr, name = nullptr, about = nullptr, list = nullptr, always = nullptr, other = nullptr, open = nullptr, cancel = nullptr;
    std::wstring path, asked; // the file, and the program that asked for it
    std::optional<std::wstring> extension; // the kind that can be given to a program for good
    std::vector<Row> rows;
    wil::unique_hfont title_font;
} g;

/// The name of the program that asked: the one that started this one. Not when that is Explorer or one of ours,
/// where the person clicked the file.
std::wstring asked_by() {
    const std::vector<ProcessInfo> all = list_processes();
    const auto find = [&all](unsigned long pid) { return std::find_if(all.begin(), all.end(), [pid](const ProcessInfo& one) { return one.pid == pid; }); };
    const auto self = find(GetCurrentProcessId());
    const auto parent = self != all.end() ? find(self->parent) : all.end();
    if (parent == all.end() || CompareStringOrdinal(parent->exe.c_str(), -1, L"explorer.exe", -1, TRUE) == CSTR_EQUAL ||
        CompareStringOrdinal(parent->exe.c_str(), std::min(static_cast<int>(parent->exe.size()), 7), L"wincpp-", 7, TRUE) == CSTR_EQUAL) {
        return {};
    }
    return parent->exe;
}

/// The kind of the file, when no program is there for it: only then is a choice written down.
std::optional<std::wstring> free_kind(const std::wstring& path) {
    const auto extension = ow::extension_of(path);
    wchar_t known[256] = {};
    DWORD size = static_cast<DWORD>(std::size(known));
    if (!extension || (SUCCEEDED(AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_COMMAND, extension->c_str(), nullptr, known, &size)) && known[0] != 0)) {
        return std::nullopt;
    }
    return extension;
}

/// From now on the program opens files of this kind, for this user.
bool remember(const std::wstring& extension, const std::wstring& program) {
    const std::wstring name = ow::class_of(extension);
    // the class first: the extension never names one that is not there
    const bool done = reg_write(kClasses + name + LR"(\shell\open\command)", L"", reg_sz(ow::command_of(program))) && reg_write(kClasses + extension, L"", reg_sz(name));
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return done;
}

/// Where another program of ours is: beside this one in a build folder, or installed.
std::optional<std::wstring> ours(std::wstring_view component, std::wstring_view exe) {
    const std::filesystem::path folder = exe_path().parent_path();
    std::error_code ec;
    for (const std::filesystem::path& candidate : {folder / exe, folder.parent_path() / component / exe}) {
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return candidate.native();
        }
    }
    return std::nullopt;
}

void read_rows() {
    // a file of an unknown kind is a text more often than anything else
    if (const auto notepad = ours(L"notepad", L"wincpp-notepad.exe")) {
        g.rows.push_back({std::wstring(t(Text::np_title)) + L" (WinCpp)", *notepad, std::nullopt});
    }
    ops::Openers openers = ops::openers_of(g.path);
    for (std::vector<ops::Opener>* some : {&openers.recommended, &openers.others}) {
        for (ops::Opener& one : *some) {
            wil::unique_cotaskmem_string program;
            Row row{one.name, SUCCEEDED(one.handler->GetName(&program)) && program ? std::wstring(program.get()) : std::wstring(), std::nullopt};
            row.opener = std::move(one);
            g.rows.push_back(std::move(row));
        }
    }
}

/// The icon of `file`, or the program's own first one, or the plain one of Windows.
void add_file_icon(HIMAGELIST icons, const std::wstring& file, int index, const std::wstring& program) {
    wil::unique_hicon icon;
    const auto side = static_cast<UINT>(px(kIcon));
    if ((SHDefExtractIconW(file.c_str(), index, 0, &icon, nullptr, side) != S_OK || !icon) && (SHDefExtractIconW(program.c_str(), 0, 0, &icon, nullptr, side) != S_OK || !icon)) {
        ImageList_ReplaceIcon(icons, -1, LoadIconW(nullptr, IDI_APPLICATION));
        return;
    }
    ImageList_ReplaceIcon(icons, -1, icon.get());
}

/// The program's picture at the end of `icons`; always adds exactly one.
void add_icon(HIMAGELIST icons, const Row& row) {
    if (!row.opener) {
        add_file_icon(icons, row.program, 0, row.program);
        return;
    }
    wil::unique_cotaskmem_string where;
    int index = 0;
    if (FAILED(row.opener->handler->GetIconLocation(&where, &index)) || !where) {
        add_file_icon(icons, row.program, 0, row.program);
        return;
    }
    if (where.get()[0] != L'@') {
        add_file_icon(icons, where.get(), index, row.program);
        return;
    }
    // a Store app names a resource of its package: a picture file
    wchar_t file[1024] = {};
    wil::com_ptr_nothrow<IShellItemImageFactory> picture;
    wil::unique_hbitmap bitmap;
    const int side = px(kIcon);
    if (SUCCEEDED(SHLoadIndirectString(where.get(), file, static_cast<UINT>(std::size(file)), nullptr)) && SUCCEEDED(SHCreateItemFromParsingName(file, nullptr, IID_PPV_ARGS(&picture))) &&
        SUCCEEDED(picture->GetImage({side, side}, SIIGBF_THUMBNAILONLY | SIIGBF_SCALEUP, &bitmap))) {
        BITMAP facts = {};
        if (GetObjectW(bitmap.get(), sizeof(facts), &facts) != 0 && facts.bmWidth == side && facts.bmHeight == side && ImageList_Add(icons, bitmap.get(), nullptr) >= 0) {
            return;
        }
    }
    ImageList_ReplaceIcon(icons, -1, LoadIconW(nullptr, IDI_APPLICATION));
}

void fill() {
    const HIMAGELIST icons = ImageList_Create(px(kIcon), px(kIcon), ILC_COLOR32 | ILC_MASK, static_cast<int>(g.rows.size()), 4);
    for (const Row& row : g.rows) {
        add_icon(icons, row);
    }
    SendMessageW(g.list, LVM_SETIMAGELIST, LVSIL_SMALL, reinterpret_cast<LPARAM>(icons)); // the list frees it
    int index = 0;
    for (const Row& row : g.rows) {
        std::wstring name = row.name;
        LVITEMW item = {};
        item.mask = LVIF_TEXT | LVIF_IMAGE;
        item.iItem = item.iImage = index++;
        item.pszText = name.data();
        SendMessageW(g.list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));
    }
}

const Row* chosen() {
    const auto row = selected_row(g.list);
    return row && *row < g.rows.size() ? &g.rows[*row] : nullptr;
}

void selection_changed() {
    const Row* row = chosen();
    EnableWindow(g.open, row != nullptr);
    // a Store app cannot be started as "program file": what is written down would not work
    EnableWindow(g.always, row == nullptr || ow::startable(row->program));
}

bool always_ticked() {
    return g.extension && IsWindowEnabled(g.always) != FALSE && SendMessageW(g.always, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void finish(bool opened, const std::wstring& program, bool always) {
    if (!opened) {
        info(g.main, t(Text::ow_failed));
        return;
    }
    if (always && !remember(*g.extension, program)) {
        info(g.main, t(Text::ow_not_kept));
    }
    DestroyWindow(g.main);
}

void open_chosen() {
    if (const Row* row = chosen(); row != nullptr) {
        finish(row->opener ? ops::open_file(*row->opener, g.path) : ops::open_file(g.main, row->program, g.path), row->program, always_ticked());
    }
}

void open_other() {
    const bool always = g.extension && SendMessageW(g.always, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (const auto program = ops::pick_program(g.main)) {
        finish(ops::open_file(g.main, *program, g.path), *program, always && ow::startable(*program));
    }
}

void lay_out() {
    const SIZE c = client(g.main);
    const int side = px(20), width = c.cx - 2 * side, foot = c.cy - px(48);
    place(g.name, side, px(16), width, px(28));
    place(g.about, side, px(46), width, px(22));
    const int below = g.extension ? foot - px(40) : foot - px(12);
    place(g.list, side, px(80), width, below - px(80));
    place(g.always, side, foot - px(32), width, px(24));
    place(g.other, side, foot, px(220), px(32));
    place(g.open, c.cx - side - px(198), foot, px(94), px(32));
    place(g.cancel, c.cx - side - px(94), foot, px(94), px(32));
    SendMessageW(g.list, LVM_SETCOLUMNWIDTH, 0, client(g.list).cx - px(4));
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g.main = h;
        g.name = ctl(h, L"STATIC", PathFindFileNameW(g.path.c_str()), SS_NOPREFIX | SS_ENDELLIPSIS, 0, kName);
        g.about = ctl(h, L"STATIC", g.asked.empty() ? std::wstring(t(Text::ow_question)) : tf<Text::ow_asked>(g.asked), SS_NOPREFIX | SS_ENDELLIPSIS, 0, kAbout);
        const Column column[] = {{L"", 400}};
        g.list = list(h, kList, column);
        SetWindowLongPtrW(g.list, GWL_STYLE, GetWindowLongPtrW(g.list, GWL_STYLE) | LVS_NOCOLUMNHEADER);
        g.always = ctl(h, L"BUTTON", g.extension ? tf<Text::ow_always>(*g.extension) : std::wstring(), WS_TABSTOP | BS_AUTOCHECKBOX, 0, kAlways);
        ShowWindow(g.always, g.extension ? SW_SHOW : SW_HIDE);
        g.other = ctl(h, L"BUTTON", t(Text::fm_open_with_other), WS_TABSTOP, 0, kOther);
        g.open = ctl(h, L"BUTTON", t(Text::fm_m_open), WS_TABSTOP | BS_DEFPUSHBUTTON, 0, kOpen);
        g.cancel = ctl(h, L"BUTTON", t(Text::ui_cancel), WS_TABSTOP, 0, kCancel);
        set_kind(g.open, Kind::accent);
        set_tip(g.name, g.path);
        g.title_font = make_font(font_face(current_style()), 13, FW_SEMIBOLD);
        SendMessageW(g.name, WM_SETFONT, reinterpret_cast<WPARAM>(g.title_font.get()), TRUE);
        fill();
        lay_out(); // before the choice: a list without a height scrolls to the chosen row and stays there
        if (!g.rows.empty()) {
            select_row(g.list, 0);
        }
        selection_changed();
        return 0;
    }
    case WM_SIZE:
        lay_out();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lp);
        limits->ptMinTrackSize = {px(500), px(360)};
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.list);
        return 0;
    case WM_NOTIFY:
        if (const auto* n = reinterpret_cast<const NMHDR*>(lp); n->hwndFrom == g.list) {
            if (n->code == LVN_ITEMCHANGED) {
                selection_changed();
            } else if (n->code == NM_DBLCLK) {
                open_chosen();
            }
        }
        break;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case kOpen:
            open_chosen();
            return 0;
        case kOther:
            open_other();
            return 0;
        case kCancel:
            DestroyWindow(h);
            return 0;
        default:
            break;
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    g.path = ow::argument(arguments != nullptr ? arguments : L"");
    if (ow::dead_link(g.path)) {
        return 0;
    }
    apply_configured_language();
    if (g.path.empty() || ow::is_link(g.path)) {
        info(nullptr, t(Text::ow_usage));
        return 2;
    }
    const HRESULT ole = OleInitialize(nullptr);
    if (FAILED(ole)) {
        return 1;
    }
    const auto end = wil::scope_exit([] {
        g.rows.clear(); // before COM goes
        OleUninitialize();
    });
    g.asked = asked_by();
    g.extension = free_kind(g.path);
    read_rows();
    const HWND main = window(L"WinCppOpenWith", t(Text::ow_title), 540, 560, proc);
    if (main == nullptr) {
        return 1;
    }
    const Key keys[] = {{false, VK_RETURN, kOpen}, {false, VK_ESCAPE, kCancel}};
    SetForegroundWindow(main);
    return run(main, keys);
}
