// The file dialogs of Windows, and a one-line input box and a form of our own.
#include <wincpp/ui/ui.h>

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
