// The file dialogs of Windows, and a one-line input box and a form of our own.
#include <wincpp/ui/ui.h>

#include <algorithm>

#include <commctrl.h>
#include <commdlg.h>

#include <wincpp/text.h>

namespace wincpp::ui {

namespace {

constexpr UINT kPromptEdit = 100; // not 1: that is IDOK, and the edit's focus notice would press it

enum class Answer { open, ok, cancel };
Answer g_answer = Answer::open; // one prompt at a time, on the UI thread

LRESULT CALLBACK prompt_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            g_answer = LOWORD(wp) == IDOK ? Answer::ok : Answer::cancel;
            return 0;
        }
        break;
    case WM_CLOSE:
        g_answer = Answer::cancel;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/// Shows `h` over its owner and runs it until OK, Cancel or the end of the program. True on OK; the caller reads
/// the controls and destroys the window.
bool run_modal(HWND h, HWND owner, HWND focus) {
    attach_theme(h);
    g_answer = Answer::open;
    RECT r = {};
    if (owner != nullptr && GetWindowRect(owner, &r)) {
        SetWindowPos(h, nullptr, r.left + px(80), r.top + px(80), 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
    if (owner != nullptr) {
        EnableWindow(owner, FALSE);
    }
    animate_open(h);
    ShowWindow(h, SW_SHOW);
    SetFocus(focus);
    SendMessageW(focus, EM_SETSEL, 0, -1);
    MSG m = {};
    while (g_answer == Answer::open && GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(h, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    if (g_answer == Answer::open) {
        PostQuitMessage(static_cast<int>(m.wParam)); // WM_QUIT arrived while we asked: the program's own loop must see it too
    }
    if (owner != nullptr) {
        EnableWindow(owner, TRUE);
    }
    return g_answer == Answer::ok;
}

void end_modal(HWND h, HWND owner) {
    DestroyWindow(h);
    if (owner != nullptr) {
        SetForegroundWindow(owner);
    }
}

constexpr UINT kFirstAnswer = 300;

LRESULT CALLBACK ask_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COMMAND && HIWORD(wp) == BN_CLICKED && LOWORD(wp) >= kFirstAnswer) {
        SetWindowLongPtrW(h, GWLP_USERDATA, LOWORD(wp) - kFirstAnswer);
        g_answer = Answer::ok;
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        return 0; // no such button: Enter without one that has the keyboard
    }
    return prompt_proc(h, msg, wp, lp);
}

constexpr UINT kListSearch = 200, kListItems = 201;

/// The dialog of pick_from_list while it is open.
struct LongList {
    std::span<const std::wstring> items;
    std::vector<std::size_t> shown; // the item of each line
    HWND search = nullptr, list = nullptr;
};

/// Fills the list with what fits the box, `wanted` or else the first line marked.
void fill_list(LongList& of, std::optional<std::size_t> wanted) {
    of.shown = matching(of.items, text(of.search));
    SendMessageW(of.list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(of.list, LB_RESETCONTENT, 0, 0);
    std::size_t mark = 0;
    for (std::size_t i = 0; i < of.shown.size(); ++i) {
        SendMessageW(of.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(of.items[of.shown[i]].c_str()));
        if (wanted == of.shown[i]) {
            mark = i;
        }
    }
    SendMessageW(of.list, WM_SETREDRAW, TRUE, 0);
    if (!of.shown.empty()) {
        SendMessageW(of.list, LB_SETTOPINDEX, mark > 4 ? mark - 4 : 0, 0);
        SendMessageW(of.list, LB_SETCURSEL, mark, 0);
    }
    InvalidateRect(of.list, nullptr, TRUE);
}

/// One line, on the colours the theme gives the list; the marked one as the current page of a list of pages.
void draw_line(HWND h, const DRAWITEMSTRUCT& d) {
    const HWND list = d.hwndItem;
    if (const auto back = reinterpret_cast<HBRUSH>(SendMessageW(h, WM_CTLCOLORLISTBOX, reinterpret_cast<WPARAM>(d.hDC), reinterpret_cast<LPARAM>(list))); back != nullptr) {
        FillRect(d.hDC, &d.rcItem, back);
    }
    if (d.itemID == static_cast<UINT>(-1)) {
        return;
    }
    Colour ink = palette().text;
    if ((d.itemState & ODS_SELECTED) != 0) {
        const RECT mark = {d.rcItem.left + px(3), d.rcItem.top + px(1), d.rcItem.right - px(3), d.rcItem.bottom - px(1)};
        const bool fluent = is_fluent(current_style());
        ink = ink_on(palette().active);
        round_rect(d.hDC, mark, fluent ? px(8) : 0, palette().active);
        if (fluent) {
            round_rect(d.hDC, {mark.left, mark.top + px(7), mark.left + px(3), mark.bottom - px(7)}, px(3), palette().accent);
        }
    }
    std::wstring line(static_cast<std::size_t>(std::max<LRESULT>(SendMessageW(list, LB_GETTEXTLEN, d.itemID, 0), 0)) + 1, L'\0');
    SendMessageW(list, LB_GETTEXT, d.itemID, reinterpret_cast<LPARAM>(line.data()));
    line.pop_back();
    label(d.hDC, line, {d.rcItem.left + px(14), d.rcItem.top, d.rcItem.right - px(10), d.rcItem.bottom}, ink, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
}

LRESULT CALLBACK list_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COMMAND) {
        auto* of = reinterpret_cast<LongList*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (LOWORD(wp) == kListSearch && HIWORD(wp) == EN_CHANGE && of != nullptr) {
            fill_list(*of, std::nullopt);
            return 0;
        }
        if (LOWORD(wp) == kListItems && HIWORD(wp) == LBN_DBLCLK) {
            g_answer = Answer::ok;
            return 0;
        }
    }
    if (const auto* d = reinterpret_cast<const DRAWITEMSTRUCT*>(lp); msg == WM_DRAWITEM && d != nullptr && d->CtlID == kListItems) {
        draw_line(h, *d);
        return TRUE;
    }
    return prompt_proc(h, msg, wp, lp);
}

/// The arrow keys move through the list while the box keeps the keyboard.
LRESULT CALLBACK list_search_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR list) {
    if (msg == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN || wp == VK_PRIOR || wp == VK_NEXT)) {
        return SendMessageW(reinterpret_cast<HWND>(list), msg, wp, lp);
    }
    return DefSubclassProc(h, msg, wp, lp);
}

std::optional<std::filesystem::path> file_dialog(HWND owner, bool save, const std::filesystem::path& initial, std::wstring_view filter) {
    std::wstring buffer(32768, L'\0');
    const std::wstring& start = initial.native();
    if (start.size() < buffer.size() - 1) {
        start.copy(buffer.data(), start.size());
    }
    std::wstring parts(filter);
    for (wchar_t& c : parts) {
        if (c == L'|') {
            c = L'\0';
        }
    }
    parts.push_back(L'\0'); // the list ends with an empty string
    OPENFILENAMEW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = parts.c_str();
    dialog.lpstrFile = buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(buffer.size());
    dialog.Flags = OFN_NOCHANGEDIR | OFN_HIDEREADONLY | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    const BOOL ok = save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog);
    if (!ok) {
        return std::nullopt;
    }
    return std::filesystem::path(buffer.c_str());
}

} // namespace

std::optional<std::filesystem::path> open_file(HWND owner, std::wstring_view filter) {
    return file_dialog(owner, false, {}, filter);
}

std::optional<std::filesystem::path> save_file(HWND owner, const std::filesystem::path& initial, std::wstring_view filter) {
    return file_dialog(owner, true, initial, filter);
}

std::optional<std::wstring> prompt(HWND owner, std::wstring_view title, std::wstring_view initial) {
    const HWND h = window(L"WinCppPrompt", title, 420, 140, prompt_proc, WS_POPUP | WS_CAPTION | WS_SYSMENU, WS_EX_DLGMODALFRAME);
    if (h == nullptr) {
        return std::nullopt;
    }
    const HWND edit = ctl(h, L"EDIT", initial, WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kPromptEdit);
    SendMessageW(edit, EM_SETLIMITTEXT, 0x10000, 0);
    const HWND ok = ctl(h, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, IDOK);
    const HWND cancel = ctl(h, L"BUTTON", t(Text::ui_cancel), WS_TABSTOP, 0, IDCANCEL);
    const SIZE c = client(h);
    place(edit, px(12), px(16), c.cx - px(24), px(24));
    place(ok, c.cx - px(196), c.cy - px(40), px(90), px(28));
    place(cancel, c.cx - px(100), c.cy - px(40), px(90), px(28));
    std::optional<std::wstring> out;
    if (run_modal(h, owner, edit)) {
        out = text(edit);
    }
    end_modal(h, owner);
    return out;
}

std::optional<std::size_t> ask(HWND owner, std::wstring_view title, std::wstring_view question, std::span<const std::wstring> answers) {
    const HWND h = window(L"WinCppAsk", title, 440, 200, ask_proc, WS_POPUP | WS_CAPTION | WS_SYSMENU, WS_EX_DLGMODALFRAME);
    if (h == nullptr) {
        return std::nullopt;
    }
    const int side = px(20), wide = static_cast<int>(client(h).cx) - 2 * side, high = px(34), step = high + px(8);
    RECT words = {0, 0, wide, 0};
    {
        const wil::unique_hdc_window dc = wil::GetDC(h);
        const auto font = wil::SelectObject(dc.get(), ui_font());
        DrawTextW(dc.get(), question.data(), static_cast<int>(question.size()), &words, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
    }
    int y = px(18);
    place(ctl(h, L"STATIC", question, SS_LEFT | SS_NOPREFIX | SS_EDITCONTROL, 0, 0), side, y, wide, words.bottom + px(4));
    y += words.bottom + px(18);
    HWND first = nullptr;
    for (std::size_t i = 0; i < answers.size(); ++i, y += step) {
        const HWND button = ctl(h, L"BUTTON", answers[i], WS_TABSTOP | (i == 0 ? BS_DEFPUSHBUTTON : 0), 0, kFirstAnswer + static_cast<UINT>(i));
        place(button, side, y, wide, high);
        first = first != nullptr ? first : button;
    }
    const HWND cancel = ctl(h, L"BUTTON", t(Text::ui_cancel), WS_TABSTOP, 0, IDCANCEL);
    place(cancel, side, y, wide, high);
    RECT all = {};
    GetWindowRect(h, &all);
    const int frame = all.bottom - all.top - static_cast<int>(client(h).cy);
    SetWindowPos(h, nullptr, 0, 0, all.right - all.left, frame + y + high + px(18), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    std::optional<std::size_t> out;
    if (run_modal(h, owner, first != nullptr ? first : cancel)) {
        out = static_cast<std::size_t>(GetWindowLongPtrW(h, GWLP_USERDATA));
    }
    end_modal(h, owner);
    return out;
}

std::vector<std::size_t> matching(std::span<const std::wstring> items, std::wstring_view typed) {
    std::vector<std::wstring_view> words;
    for (std::size_t at = 0; (at = typed.find_first_not_of(L" \t", at)) != std::wstring_view::npos;) {
        const std::size_t end = std::min(typed.find_first_of(L" \t", at), typed.size());
        words.push_back(typed.substr(at, end - at));
        at = end;
    }
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto holds = [&item = items[i]](std::wstring_view word) {
            return !item.empty() && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | LINGUISTIC_IGNORECASE | LINGUISTIC_IGNOREDIACRITIC, item.data(), static_cast<int>(item.size()),
                                        word.data(), static_cast<int>(word.size()), nullptr, nullptr, nullptr, 0) >= 0;
        };
        if (std::all_of(words.begin(), words.end(), holds)) {
            out.push_back(i);
        }
    }
    return out;
}

std::optional<std::size_t> pick_from_list(HWND owner, std::wstring_view title, std::span<const std::wstring> items, std::optional<std::size_t> current) {
    const HWND h = window(L"WinCppPickList", title, 480, 520, list_proc, WS_POPUP | WS_CAPTION | WS_SYSMENU, WS_EX_DLGMODALFRAME);
    if (h == nullptr) {
        return std::nullopt;
    }
    LongList of;
    of.items = items;
    of.search = ctl(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kListSearch);
    SendMessageW(of.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(t(Text::ui_find).data()));
    of.list = ctl(h, L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS, WS_EX_CLIENTEDGE, kListItems);
    SendMessageW(of.list, LB_SETITEMHEIGHT, 0, px(32));
    SetWindowSubclass(of.search, list_search_proc, 1, reinterpret_cast<DWORD_PTR>(of.list));
    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&of));
    const HWND ok = ctl(h, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, IDOK);
    const HWND cancel = ctl(h, L"BUTTON", t(Text::ui_cancel), WS_TABSTOP, 0, IDCANCEL);
    const SIZE c = client(h);
    place(of.search, px(12), px(14), c.cx - px(24), px(28));
    place(of.list, px(12), px(52), c.cx - px(24), c.cy - px(106));
    place(ok, c.cx - px(196), c.cy - px(40), px(90), px(28));
    place(cancel, c.cx - px(100), c.cy - px(40), px(90), px(28));
    fill_list(of, current);
    std::optional<std::size_t> out;
    if (run_modal(h, owner, of.search)) {
        if (const LRESULT line = SendMessageW(of.list, LB_GETCURSEL, 0, 0); line >= 0 && static_cast<std::size_t>(line) < of.shown.size()) {
            out = of.shown[static_cast<std::size_t>(line)];
        }
    }
    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    end_modal(h, owner);
    return out;
}

bool form(HWND owner, std::wstring_view title, std::span<Field> fields) {
    if (fields.empty()) {
        return false;
    }
    constexpr int kRow = 34, kLabel = 170;
    const HWND h = window(L"WinCppPrompt", title, 480, static_cast<int>(fields.size()) * kRow + 104, prompt_proc, WS_POPUP | WS_CAPTION | WS_SYSMENU, WS_EX_DLGMODALFRAME);
    if (h == nullptr) {
        return false;
    }
    const SIZE c = client(h);
    std::vector<HWND> controls;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        const Field& field = fields[i];
        const int y = px(14) + static_cast<int>(i) * px(kRow);
        place(ctl(h, L"STATIC", field.label, SS_LEFT | SS_ENDELLIPSIS, 0, 0), px(12), y + px(4), px(kLabel), px(20));
        const UINT id = kPromptEdit + static_cast<UINT>(i);
        HWND control = nullptr;
        if (field.kind == Field::Kind::choice) {
            control = ctl(h, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, id);
            for (const std::wstring& option : field.options) {
                SendMessageW(control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option.c_str()));
            }
            SendMessageW(control, CB_SETCURSEL, field.chosen < field.options.size() ? field.chosen : 0, 0);
            place(control, px(kLabel + 20), y, c.cx - px(kLabel + 32), px(240)); // the height is the open list's
        } else {
            control = ctl(h, L"EDIT", field.value, WS_TABSTOP | ES_AUTOHSCROLL | (field.kind == Field::Kind::secret ? ES_PASSWORD : 0), WS_EX_CLIENTEDGE, id);
            SendMessageW(control, EM_SETLIMITTEXT, 0x1000, 0);
            place(control, px(kLabel + 20), y, c.cx - px(kLabel + 32), px(24));
        }
        controls.push_back(control);
    }
    place(ctl(h, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, IDOK), c.cx - px(196), c.cy - px(40), px(90), px(28));
    place(ctl(h, L"BUTTON", t(Text::ui_cancel), WS_TABSTOP, 0, IDCANCEL), c.cx - px(100), c.cy - px(40), px(90), px(28));
    const bool ok = run_modal(h, owner, controls[0]);
    if (ok) {
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (fields[i].kind == Field::Kind::choice) {
                const LRESULT picked = SendMessageW(controls[i], CB_GETCURSEL, 0, 0);
                fields[i].chosen = picked < 0 ? 0 : static_cast<std::size_t>(picked);
            } else {
                fields[i].value = text(controls[i]);
            }
        }
    }
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].kind == Field::Kind::secret) {
            SetWindowTextW(controls[i], L""); // the edit's own copy of a password does not outlive the dialog
        }
    }
    end_modal(h, owner);
    return ok;
}

} // namespace wincpp::ui
