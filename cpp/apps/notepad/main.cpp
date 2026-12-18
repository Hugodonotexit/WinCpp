// wincpp-notepad [file]
// Tabs of RichEdit controls in plain-text mode: many-step undo and redo, find and replace, zoom, font and printing.
// A file keeps the encoding and the line ends it came with. A file that is already open in a running Notepad comes
// forward there instead of opening twice.
#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include <windows.h>
#include <commdlg.h>
#include <richedit.h>
#include <shellapi.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/ui/ui.h>

#include "doc.h"

using namespace wincpp;
using namespace wincpp::ui;
using notepad::Encoding;

namespace {

constexpr wchar_t kClass[] = L"WinCppNotepad";
constexpr std::uintmax_t kMaxFile = 50u << 20;

// tabs on top, then the menu row, the text, the status line
constexpr int kStrip = 42, kRow = 34, kStatus = 28;

// control ids
constexpr UINT kEditId = 1, kPlus = 90, kMenu0 = 91 /* ..93 */, kTab0 = 200;
// commands
enum Command : UINT {
    kNewTab = 1001, kOpen, kSave, kSaveAs, kExit, kFind, kFindNext, kSelectAll, kPrint, kCloseTab,
    kUndo, kRedo, kReplace, kFont, kZoomIn, kZoomOut, kZoomReset, kNextTab,
};

/// WM_COPYDATA's dwData: "open this file" from a Notepad that was just started.
constexpr ULONG_PTR kOpenMagic = 0x5743'4E50;
constexpr UINT kShowMe = WM_APP + 21; // posted to ourselves: come to the front after the sender got its answer

struct Doc {
    HWND edit = nullptr, tab = nullptr;
    std::optional<std::filesystem::path> path;
    Encoding encoding = Encoding::utf8;
    bool lf = false; // the file used bare \n
};

struct State {
    HWND main = nullptr;
    std::vector<Doc> docs;
    std::size_t current = 0;
    std::wstring find, replace_with;
    std::optional<LOGFONTW> face;
    wil::unique_hfont font; // what the edits show; replaced by "Font..."
    unsigned zoom = 100;
    HMENU menus = nullptr; // opened from the buttons under the tabs
    UINT next_tab = kTab0;
};
State g; // one window, one thread

Doc& doc() {
    return g.docs[g.current];
}

HWND edit() {
    return doc().edit;
}

bool modified(HWND e) {
    return SendMessageW(e, EM_GETMODIFY, 0, 0) != 0;
}

std::wstring name_of(const Doc& d) {
    return d.path && d.path->has_filename() ? d.path->filename().native() : std::wstring(t(Text::np_untitled));
}

std::wstring filter() {
    return std::wstring(t(Text::np_filter_text)) + L"|*.txt|" + std::wstring(t(Text::np_filter_all)) + L"|*.*|";
}

void status_redraw() {
    const SIZE c = client(g.main);
    const RECT r{0, c.cy - px(kStatus), c.cx, c.cy};
    InvalidateRect(g.main, &r, FALSE);
}

void titles() {
    for (const Doc& d : g.docs) {
        const std::wstring label_text = (modified(d.edit) ? L"\u25CF " : L"") + name_of(d);
        if (text(d.tab) != label_text) {
            set_text(d.tab, label_text);
        }
    }
    set_text(g.main, (modified(edit()) ? L"*" : L"") + name_of(doc()) + L" \u2014 " + std::wstring(t(Text::np_title)));
    status_redraw();
}

void apply_font(HWND e) {
    const LRESULT dirty = SendMessageW(e, EM_GETMODIFY, 0, 0);
    // the font first, then the colours: WM_SETFONT replaces a rich edit's default character format, text colour included
    SendMessageW(e, WM_SETFONT, reinterpret_cast<WPARAM>(g.font.get()), TRUE);
    SendMessageW(e, EM_SETZOOM, g.zoom, 100);
    const Palette& p = palette();
    SendMessageW(e, EM_SETBKGNDCOLOR, 0, static_cast<LPARAM>(p.bg));
    CHARFORMATW format = {};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_COLOR;
    format.crTextColor = p.text;
    SendMessageW(e, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
    SendMessageW(e, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format));
    SendMessageW(e, EM_SETMODIFY, static_cast<WPARAM>(dirty), 0);
}

void layout() {
    if (g.docs.empty()) {
        return;
    }
    const SIZE c = client(g.main);
    const int strip = px(kStrip), row = px(kRow), status = px(kStatus), plus = px(36);
    const int count = static_cast<int>(g.docs.size());
    const int width = std::min((static_cast<int>(c.cx) - plus - px(16)) / count, px(220));
    for (int i = 0; i < count; ++i) {
        place(g.docs[static_cast<std::size_t>(i)].tab, px(8) + i * width, px(8), width - px(2), strip - px(8));
        place(g.docs[static_cast<std::size_t>(i)].edit, 0, strip + row + 1, c.cx, c.cy - strip - row - 1 - status);
    }
    place(GetDlgItem(g.main, kPlus), px(10) + count * width, px(10), plus - px(4), strip - px(14));
    for (int i = 0; i < 3; ++i) {
        place(GetDlgItem(g.main, static_cast<int>(kMenu0) + i), px(6) + i * px(72), strip + px(3), px(68), row - px(6));
    }
    InvalidateRect(g.main, nullptr, FALSE);
}

void drop_menu(UINT index) {
    RECT r = {};
    GetWindowRect(GetDlgItem(g.main, static_cast<int>(kMenu0 + index)), &r);
    popup(GetSubMenu(g.menus, static_cast<int>(index)), g.main, r.left, r.bottom + px(2));
}

LONG text_length(HWND e) {
    GETTEXTLENGTHEX query = {GTL_NUMCHARS | GTL_PRECISE, 1200};
    return static_cast<LONG>(SendMessageW(e, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&query), 0));
}

void paint(HWND h) {
    std::wstring left[2], right[3];
    if (g.current < g.docs.size()) {
        const Doc& d = doc();
        CHARRANGE sel = {};
        SendMessageW(d.edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&sel));
        const LRESULT line = SendMessageW(d.edit, EM_EXLINEFROMCHAR, 0, sel.cpMax);
        const LRESULT column = sel.cpMax - SendMessageW(d.edit, EM_LINEINDEX, static_cast<WPARAM>(line), 0);
        left[0] = tf<Text::np_ln_col>(line + 1, column + 1);
        left[1] = tf<Text::np_chars>(text_length(d.edit));
        right[0] = notepad::encoding_name(d.encoding);
        right[1] = d.lf ? L"Unix (LF)" : L"Windows (CRLF)";
        right[2] = std::to_wstring(g.zoom) + L"%";
    }
    paint_buffered(h, [&](HDC dc, const RECT& r) {
        const Palette& p = palette();
        fill(dc, r, p.bg);
        fill(dc, RECT{r.left, r.top, r.right, px(kStrip)}, strip_colour());
        const int y = px(kStrip) + px(kRow);
        fill(dc, RECT{r.left, y, r.right, y + 1}, p.line);
        const RECT s{r.left, r.bottom - px(kStatus), r.right, r.bottom};
        fill(dc, RECT{s.left, s.top, s.right, s.top + 1}, p.line);
        const auto old = wil::SelectObject(dc, ui_font());
        int x = px(16);
        for (const std::wstring& part : left) {
            const int w = text_width(dc, part);
            label(dc, part, RECT{x, s.top, x + w + px(2), s.bottom}, p.dim, DT_LEFT | DT_NOPREFIX);
            x += w + px(32);
        }
        x = s.right - px(16);
        for (int i = 0; i < 3; ++i) {
            const int w = text_width(dc, right[i]);
            label(dc, right[i], RECT{x - w - px(2), s.top, x, s.bottom}, p.dim, DT_RIGHT | DT_NOPREFIX);
            x -= w + px(16);
            if (i < 2) {
                fill(dc, RECT{x, s.top + px(8), x + 1, s.bottom - px(7)}, p.line);
                x -= px(16);
            }
        }
    });
}

void switch_to(std::size_t index) {
    g.current = index;
    for (std::size_t k = 0; k < g.docs.size(); ++k) {
        ShowWindow(g.docs[k].edit, k == index ? SW_SHOW : SW_HIDE);
        set_active(g.docs[k].tab, k == index);
    }
    titles();
    SetFocus(edit());
}

void new_tab() {
    const HWND e = ctl(g.main, MSFTEDIT_CLASS, L"", WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL | ES_WANTRETURN, 0, kEditId);
    SendMessageW(e, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
    SendMessageW(e, EM_EXLIMITTEXT, 0, 0x7FFF'FFFE);
    SendMessageW(e, EM_SETUNDOLIMIT, 1000, 0);
    SendMessageW(e, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_SELCHANGE);
    SendMessageW(e, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(px(14), px(14)));
    apply_font(e);
    const HWND tab = ctl(g.main, L"BUTTON", L"", BS_PUSHBUTTON, 0, g.next_tab++);
    set_kind(tab, Kind::tab);
    g.docs.push_back(Doc{e, tab, std::nullopt, Encoding::utf8, false});
    layout();
    switch_to(g.docs.size() - 1);
}

bool save(bool ask);

/// True when the current text may be thrown away (saved, or the user said so).
bool may_discard() {
    if (!modified(edit())) {
        return true;
    }
    switch (msg_box(g.main, tf<Text::np_save_changes>(name_of(doc())), MB_YESNOCANCEL | MB_ICONQUESTION)) {
    case IDYES: return save(false);
    case IDNO: return true;
    default: return false;
    }
}

void close_tab() {
    if (!may_discard()) {
        return;
    }
    if (g.docs.size() == 1) {
        DestroyWindow(g.main);
        return;
    }
    const Doc gone = doc();
    g.docs.erase(g.docs.begin() + static_cast<std::ptrdiff_t>(g.current));
    DestroyWindow(gone.edit);
    DestroyWindow(gone.tab);
    layout();
    switch_to(std::min(g.current, g.docs.size() - 1));
}

void close_all() {
    for (std::size_t i = 0; i < g.docs.size(); ++i) {
        if (modified(g.docs[i].edit)) {
            switch_to(i);
            if (!may_discard()) {
                return;
            }
        }
    }
    DestroyWindow(g.main);
}

bool save(bool ask) {
    Doc d = doc();
    if (ask || !d.path) {
        const auto chosen = save_file(g.main, d.path.value_or(std::filesystem::path()), filter());
        if (!chosen) {
            return false;
        }
        d.path = *chosen;
    }
    const std::wstring content = notepad::with_line_ends(text(d.edit), !d.lf);
    auto bytes = notepad::encode(content, d.encoding);
    if (!bytes) {
        if (!confirm(g.main, t(Text::np_ansi_ask))) {
            return false;
        }
        d.encoding = Encoding::utf8;
        bytes = notepad::encode(content, d.encoding);
        if (!bytes) {
            return false;
        }
    }
    if (const auto written = write_file_atomic(*d.path, *bytes); !written) {
        info(g.main, written.error().message);
        return false;
    }
    doc() = d;
    SendMessageW(d.edit, EM_SETMODIFY, FALSE, 0);
    titles();
    return true;
}

/// The tab of this window that has `path` open.
std::optional<std::size_t> tab_of(const std::filesystem::path& path) {
    const std::wstring key = notepad::file_key(path);
    for (std::size_t i = 0; i < g.docs.size(); ++i) {
        if (g.docs[i].path && notepad::file_key(*g.docs[i].path) == key) {
            return i;
        }
    }
    return std::nullopt;
}

/// Another Notepad asks whether a file is open here: switch to its tab and come forward (1), or say no (0).
LRESULT open_request(HWND h, LPARAM lp) {
    const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lp);
    if (data == nullptr || data->dwData != kOpenMagic || data->lpData == nullptr || data->cbData < sizeof(wchar_t) || data->cbData > 0x10000) {
        return 0;
    }
    // the sender is any process that can reach our window: the length is theirs, the text ends where it says
    std::wstring path(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t));
    if (const std::size_t end = path.find(L'\0'); end != std::wstring::npos) {
        path.resize(end);
    }
    const auto index = path.empty() ? std::nullopt : tab_of(path);
    if (!index) {
        return 0;
    }
    switch_to(*index);
    PostMessageW(h, kShowMe, 0, 0);
    return 1;
}

/// Asks the running Notepad windows whether one has `path` open. True when it does and has come forward.
bool hand_over(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path full = std::filesystem::absolute(path, ec);
    std::wstring name = (ec ? path : full).native();
    name.push_back(L'\0');
    HWND other = nullptr;
    while ((other = FindWindowExW(nullptr, other, kClass, nullptr)) != nullptr) {
        DWORD pid = 0;
        GetWindowThreadProcessId(other, &pid);
        AllowSetForegroundWindow(pid);
        COPYDATASTRUCT data = {kOpenMagic, static_cast<DWORD>(name.size() * sizeof(wchar_t)), name.data()};
        DWORD_PTR answer = 0;
        if (SendMessageTimeoutW(other, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 2000, &answer) != 0 && answer == 1) {
            return true;
        }
    }
    return false;
}

/// Into the current tab when it is new and untouched, else into a new one.
void open(const std::filesystem::path& path) {
    if (const auto index = tab_of(path)) {
        switch_to(*index);
        return;
    }
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (!ec && size > kMaxFile) {
        info(g.main, tf<Text::np_too_big>(path.native()));
        return;
    }
    const auto bytes = read_file(path);
    if (!bytes || !bytes.value()) {
        info(g.main, bytes ? io_error(path.native(), ERROR_FILE_NOT_FOUND).message : bytes.error().message);
        return;
    }
    const auto decoded = notepad::decode(*bytes.value());
    if (!decoded) {
        info(g.main, tf<Text::np_not_text>(path.native()));
        return;
    }
    if (doc().path || modified(edit()) || GetWindowTextLengthW(edit()) != 0) {
        new_tab();
    }
    const HWND e = edit();
    set_text(e, decoded->text);
    SendMessageW(e, EM_EMPTYUNDOBUFFER, 0, 0);
    SendMessageW(e, EM_SETMODIFY, FALSE, 0);
    doc().path = path;
    doc().encoding = decoded->encoding;
    doc().lf = notepad::uses_lf(decoded->text);
    titles();
}

/// The next match after the selection, wrapping around. False when there is none.
bool find_next() {
    if (g.find.empty()) {
        return false;
    }
    const HWND e = edit();
    CHARRANGE sel = {};
    SendMessageW(e, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&sel));
    for (const LONG from : {sel.cpMax, LONG{0}}) {
        FINDTEXTEXW query = {};
        query.chrg = {from, -1};
        query.lpstrText = g.find.c_str();
        if (SendMessageW(e, EM_FINDTEXTEXW, FR_DOWN, reinterpret_cast<LPARAM>(&query)) >= 0) {
            SendMessageW(e, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&query.chrgText));
            SendMessageW(e, EM_SCROLLCARET, 0, 0);
            SetFocus(e);
            return true;
        }
    }
    return false;
}

bool ask_find() {
    auto answer = prompt(g.main, t(Text::np_find), g.find);
    if (!answer) {
        return false;
    }
    g.find = std::move(*answer);
    return true;
}

void replace() {
    if (!ask_find()) {
        return;
    }
    auto with = prompt(g.main, t(Text::np_replace_with), g.replace_with);
    if (!with) {
        return;
    }
    g.replace_with = std::move(*with);
    const HWND e = edit();
    const auto done = notepad::replace_all(notepad::with_line_ends(text(e), false), g.find, g.replace_with);
    if (done.count == 0) {
        info(g.main, t(Text::np_not_found));
        return;
    }
    if (confirm(g.main, tf<Text::np_replace_ask>(done.count))) {
        // one replacement of everything, so one Ctrl+Z takes it all back
        SendMessageW(e, EM_SETSEL, 0, -1);
        SendMessageW(e, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(done.text.c_str()));
        titles();
    }
}

void choose_font() {
    LOGFONTW chosen = {};
    if (g.face) {
        chosen = *g.face;
    } else {
        GetObjectW(g.font.get(), sizeof(chosen), &chosen);
    }
    CHOOSEFONTW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = g.main;
    dialog.lpLogFont = &chosen;
    dialog.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT;
    if (!ChooseFontW(&dialog)) {
        return;
    }
    wil::unique_hfont made(CreateFontIndirectW(&chosen));
    if (!made) {
        return;
    }
    g.face = chosen;
    wil::unique_hfont old = std::move(g.font);
    g.font = std::move(made);
    for (const Doc& d : g.docs) {
        apply_font(d.edit);
    } // the old font goes here, after every edit let go of it
}

void zoom(int step) {
    g.zoom = step == 0 ? 100u : static_cast<unsigned>(std::clamp(static_cast<int>(g.zoom) + step, 20, 500));
    for (const Doc& d : g.docs) {
        SendMessageW(d.edit, EM_SETZOOM, g.zoom, 100);
    }
    status_redraw();
}

void print() {
    const HWND e = edit();
    PRINTDLGW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = g.main;
    dialog.Flags = PD_RETURNDC | PD_NOSELECTION | PD_NOPAGENUMS;
    if (!PrintDlgW(&dialog)) {
        return;
    }
    const wil::unique_hdc dc(dialog.hDC);
    const wil::unique_hglobal mode(dialog.hDevMode), names(dialog.hDevNames);
    if (!dc) {
        return;
    }
    const std::wstring title = name_of(doc());
    DOCINFOW job = {};
    job.cbSize = sizeof(job);
    job.lpszDocName = title.c_str();
    // a rich edit measures pages in twips (1/1440 inch)
    const auto twips = [&](int size_index, int dpi_index) {
        return MulDiv(GetDeviceCaps(dc.get(), size_index), 1440, std::max(GetDeviceCaps(dc.get(), dpi_index), 1));
    };
    const LONG width = twips(HORZRES, LOGPIXELSX), height = twips(VERTRES, LOGPIXELSY), margin = 1134; // 2 cm
    const RECT area{margin, margin, width - margin, height - margin};
    const LONG length = text_length(e);
    if (StartDocW(dc.get(), &job) > 0) {
        LONG at = 0;
        while (at < length) {
            StartPage(dc.get());
            FORMATRANGE range = {};
            range.hdc = range.hdcTarget = dc.get();
            range.rc = range.rcPage = area;
            range.chrg = {at, -1};
            const LONG next = static_cast<LONG>(SendMessageW(e, EM_FORMATRANGE, TRUE, reinterpret_cast<LPARAM>(&range)));
            EndPage(dc.get());
            if (next <= at) {
                break;
            }
            at = next;
        }
        EndDoc(dc.get());
    }
    SendMessageW(e, EM_FORMATRANGE, FALSE, 0); // frees what the edit cached for the printer
}

void command(UINT id) {
    switch (id) {
    case kNewTab: new_tab(); break;
    case kOpen:
        if (const auto path = open_file(g.main, filter())) {
            open(*path);
        }
        break;
    case kSave: save(false); break;
    case kSaveAs: save(true); break;
    case kExit: close_all(); break;
    case kFind:
        if (ask_find() && !find_next()) {
            info(g.main, t(Text::np_not_found));
        }
        break;
    case kFindNext:
        if (!find_next()) {
            info(g.main, t(Text::np_not_found));
        }
        break;
    case kSelectAll: SendMessageW(edit(), EM_SETSEL, 0, -1); break;
    case kPrint: print(); break;
    case kCloseTab: close_tab(); break;
    case kUndo: SendMessageW(edit(), EM_UNDO, 0, 0); break;
    case kRedo: SendMessageW(edit(), EM_REDO, 0, 0); break;
    case kReplace: replace(); break;
    case kFont: choose_font(); break;
    case kZoomIn: zoom(10); break;
    case kZoomOut: zoom(-10); break;
    case kZoomReset: zoom(0); break;
    case kNextTab: switch_to((g.current + 1) % g.docs.size()); break;
    default: break;
    }
}

void create(HWND h) {
    g.main = h;
    g.font = make_font(L"Consolas", 11);
    set_kind(ctl(h, L"BUTTON", L"+", BS_PUSHBUTTON, 0, kPlus), Kind::flat_strip);
    strip_caption(h);
    const auto item = [](UINT id, Text name, const wchar_t* key = L"") { return MenuItem{id, std::wstring(t(name)) + key}; };
    const Menu menus[] = {
        {std::wstring(t(Text::np_file)), {item(kNewTab, Text::np_new_tab, L"\tCtrl+N"), item(kOpen, Text::np_open, L"\tCtrl+O"), item(kSave, Text::np_save, L"\tCtrl+S"),
            item(kSaveAs, Text::np_save_as), item(kPrint, Text::np_print, L"\tCtrl+P"), {0, L""}, item(kCloseTab, Text::np_close_tab, L"\tCtrl+W"), item(kExit, Text::np_exit)}},
        {std::wstring(t(Text::np_edit)), {item(kUndo, Text::np_undo, L"\tCtrl+Z"), item(kRedo, Text::np_redo, L"\tCtrl+Y"), {0, L""}, item(kFind, Text::np_find_item, L"\tCtrl+F"),
            item(kFindNext, Text::np_find_next, L"\tF3"), item(kReplace, Text::np_replace_item, L"\tCtrl+H"), {0, L""}, item(kSelectAll, Text::np_select_all, L"\tCtrl+A")}},
        {std::wstring(t(Text::np_view)), {item(kFont, Text::np_font), item(kZoomIn, Text::np_zoom_in, L"\tCtrl++"), item(kZoomOut, Text::np_zoom_out, L"\tCtrl+-"),
            item(kZoomReset, Text::np_zoom_reset, L"\tCtrl+0")}},
    };
    // the menus open from buttons under the tabs, not from a bar above them
    hook_theme(h);
    g.menus = make_menu(menus);
    const Text names[] = {Text::np_file, Text::np_edit, Text::np_view};
    for (UINT i = 0; i < 3; ++i) {
        set_kind(ctl(h, L"BUTTON", t(names[i]), BS_PUSHBUTTON, 0, kMenu0 + i), Kind::flat);
    }
    DragAcceptFiles(h, TRUE);
}

void control(HWND h, UINT id, UINT code, HWND from) {
    if (code == EN_CHANGE && id == kEditId) {
        titles();
    } else if (code != BN_CLICKED) {
        return;
    } else if (id == kPlus) {
        new_tab();
    } else if (id >= kMenu0 && id < kMenu0 + 3) {
        drop_menu(id - kMenu0);
    } else {
        for (std::size_t i = 0; i < g.docs.size(); ++i) {
            if (g.docs[i].tab == from) {
                // the cross at the tab's right end closes it
                POINT at = {};
                GetCursorPos(&at);
                ScreenToClient(from, &at);
                switch_to(i);
                if (at.x > client(from).cx - px(30)) {
                    close_tab();
                }
                break;
            }
        }
    }
    (void)h;
}

void dropped(HDROP drop) {
    std::vector<std::filesystem::path> files;
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    std::wstring buffer(32768, L'\0');
    for (UINT i = 0; i < count; ++i) {
        const UINT n = DragQueryFileW(drop, i, buffer.data(), static_cast<UINT>(buffer.size()));
        if (n > 0) {
            files.emplace_back(buffer.substr(0, n));
        }
    }
    DragFinish(drop);
    for (const auto& file : files) {
        open(file);
    }
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE:
        layout();
        return 0;
    case WM_PAINT:
        paint(h);
        return 0;
    case WM_ERASEBKGND:
        return 1; // WM_PAINT covers everything, through a buffer
    case WM_NOTIFY:
        if (reinterpret_cast<const NMHDR*>(lp)->code == EN_SELCHANGE) {
            status_redraw();
            return 0;
        }
        break;
    case WM_SETFOCUS:
        if (!g.docs.empty()) {
            SetFocus(edit());
        }
        return 0;
    case WM_COMMAND:
        if (g.docs.empty()) {
            return 0;
        }
        if (lp != 0) {
            control(h, LOWORD(wp), HIWORD(wp), reinterpret_cast<HWND>(lp));
        } else {
            command(LOWORD(wp));
        }
        return 0;
    case WM_COPYDATA:
        return open_request(h, lp);
    case kShowMe:
        bring_forward(h);
        return 0;
    case WM_DROPFILES:
        dropped(reinterpret_cast<HDROP>(wp));
        return 0;
    case WM_CLOSE:
        close_all();
        return 0;
    case WM_QUERYENDSESSION:
        // unsaved text holds the shutdown back: Windows shows the user which program asks
        return std::none_of(g.docs.begin(), g.docs.end(), [](const Doc& d) { return modified(d.edit); });
    case WM_DESTROY:
        if (g.menus != nullptr) {
            DestroyMenu(g.menus);
            g.menus = nullptr;
        }
        g.docs.clear();
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    apply_configured_language();
    std::optional<std::filesystem::path> path;
    int argc = 0;
    if (const wil::unique_hlocal_ptr<wchar_t*[]> argv{CommandLineToArgvW(GetCommandLineW(), &argc)}; argv && argc > 1) {
        path = argv[1];
    }
    // the file is already open in a running Notepad: that window comes forward on its tab, no second copy of it
    if (path && hand_over(*path)) {
        return 0;
    }
    if (LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) == nullptr) {
        return 1;
    }
    const HWND main = window(kClass, L"", 860, 600, window_proc);
    if (main == nullptr) {
        return 1;
    }
    new_tab();
    if (path) {
        std::error_code ec;
        if (std::filesystem::exists(*path, ec)) {
            open(*path);
        } else {
            doc().path = *path; // a new file named on the command line is created on first save
            titles();
        }
    }
    const Key keys[] = {
        {true, 'N', kNewTab}, {true, 'O', kOpen}, {true, 'S', kSave}, {true, 'F', kFind}, {false, VK_F3, kFindNext}, {true, 'A', kSelectAll},
        {true, 'P', kPrint}, {true, 'W', kCloseTab}, {true, 'H', kReplace}, {true, 'Y', kRedo}, {true, VK_OEM_PLUS, kZoomIn},
        {true, VK_OEM_MINUS, kZoomOut}, {true, '0', kZoomReset}, {true, VK_TAB, kNextTab},
    };
    return run(main, keys);
}
