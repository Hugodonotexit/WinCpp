// wincpp-calc: standard, scientific, programmer and unit converter modes, with history and memory.
// The field takes typed expressions; the buttons only write into it. The arithmetic is in calc.cpp.
#include <string>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/text.h>
#include <wincpp/ui/ui.h>

#include "calc.h"

using namespace wincpp;
using namespace wincpp::ui;

namespace {

enum class Mode { standard, scientific, programmer, converter };

constexpr std::wstring_view kBase[] = {L"(", L")", L"%", L"C", L"sqrt", L"^", L"\u232B", L"/", L"7", L"8", L"9", L"*",
                                       L"4", L"5", L"6", L"-", L"1", L"2", L"3", L"+", L"\u00B1", L"0", L".", L"="};
constexpr std::wstring_view kMemory[] = {L"MC", L"MR", L"M+", L"M\u2212"};
constexpr std::wstring_view kScientific[] = {L"sin", L"cos", L"tan", L"asin", L"acos", L"atan", L"ln", L"log", L"exp", L"\u03C0", L"e", L"!"};
// "C " is the hex digit, apart from the C that clears
constexpr std::wstring_view kProgrammer[] = {L"A", L"B", L"C ", L"D", L"E", L"F", L"and", L"or", L"xor", L"~", L"<<", L">>"};
constexpr UINT kBaseCount = static_cast<UINT>(std::size(kBase)), kMemoryCount = static_cast<UINT>(std::size(kMemory)), kExtraCount = 12;

// control ids
constexpr UINT kField = 1, kHistory = 2, kBases = 3, kCategory = 4, kFrom = 5, kTo = 6, kResult = 7;
constexpr UINT kEquals = 8, kClear = 9, kModeFirst = 10; // commands, also from the keyboard
constexpr UINT kKey0 = 100; // kBase, then kMemory
constexpr UINT kExtra0 = 200; // kScientific or kProgrammer

/// What a key's button says: the signs of a calculator where the expression has a word or a keyboard's sign.
std::wstring_view face(std::wstring_view key) {
    static constexpr std::pair<std::wstring_view, std::wstring_view> kFaces[] = {{L"sqrt", L"\u221A"}, {L"/", L"\u00F7"}, {L"*", L"\u00D7"}, {L"-", L"\u2212"}};
    for (const auto& [from, to] : kFaces) {
        if (key == from) {
            return to;
        }
    }
    return key;
}

struct State {
    HWND main = nullptr;
    Mode mode = Mode::standard;
    double stored = 0.0;
    std::vector<std::wstring> results; // as the history list shows them, newest first
    wil::unique_hfont big, mono;
};
State g; // one window, one thread

HWND item(UINT id) {
    return GetDlgItem(g.main, static_cast<int>(id));
}

void put(std::wstring_view s) {
    const HWND field = item(kField);
    set_text(field, s);
    SendMessageW(field, EM_SETSEL, s.size(), static_cast<LPARAM>(s.size()));
}

std::size_t selected(UINT combo) {
    const LRESULT i = SendMessageW(item(combo), CB_GETCURSEL, 0, 0);
    return i > 0 ? static_cast<std::size_t>(i) : 0;
}

void equals() {
    const std::wstring s = text(item(kField));
    if (s.empty()) {
        return;
    }
    const auto value = calc::eval(s);
    if (!value) {
        info(g.main, t(Text::calc_cannot));
        return;
    }
    const std::wstring r = calc::show(*value);
    if (r != s) {
        const std::wstring line = s + L" = " + r;
        SendMessageW(item(kHistory), LB_INSERTSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
        g.results.insert(g.results.begin(), r);
        // the bar under the list comes with the first line that is too long for it
        const wil::unique_hdc_window dc(GetDC(item(kHistory)));
        const auto old = wil::SelectObject(dc.get(), reinterpret_cast<HFONT>(SendMessageW(item(kHistory), WM_GETFONT, 0, 0)));
        const LRESULT wide = text_width(dc.get(), line) + px(12);
        if (wide > SendMessageW(item(kHistory), LB_GETHORIZONTALEXTENT, 0, 0)) {
            SendMessageW(item(kHistory), LB_SETHORIZONTALEXTENT, static_cast<WPARAM>(wide), 0);
        }
    }
    put(r);
}

/// The live read-outs under the field: the four bases, or the converted value.
void update() {
    const auto value = calc::eval(text(item(kField)));
    if (g.mode == Mode::programmer) {
        set_text(item(kBases), value ? calc::bases(*value) : std::wstring());
    }
    if (g.mode == Mode::converter) {
        const auto out = value ? calc::convert(selected(kCategory), *value, selected(kFrom), selected(kTo)) : std::nullopt;
        set_text(item(kResult), out ? calc::show(*out) : std::wstring());
    }
}

void fill_units() {
    const auto all = calc::categories();
    const std::size_t category = selected(kCategory) < all.size() ? selected(kCategory) : 0;
    for (const auto& [id, first] : {std::pair<UINT, WPARAM>{kFrom, 0}, {kTo, 1}}) {
        SendMessageW(item(id), CB_RESETCONTENT, 0, 0);
        for (const calc::Unit& unit : all[category].units) {
            SendMessageW(item(id), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(std::wstring(unit.name).c_str()));
        }
        SendMessageW(item(id), CB_SETCURSEL, first, 0);
    }
}

std::wstring_view extra_label(UINT index) {
    return g.mode == Mode::programmer ? kProgrammer[index] : kScientific[index];
}

std::wstring_view trimmed(std::wstring_view s) {
    while (!s.empty() && s.back() == L' ') {
        s.remove_suffix(1);
    }
    return s;
}

void set_mode(Mode mode) {
    g.mode = mode;
    const auto visible = [](UINT id, bool on) { ShowWindow(item(id), on ? SW_SHOW : SW_HIDE); };
    const bool keys = mode != Mode::converter;
    for (UINT i = 0; i < kBaseCount + kMemoryCount; ++i) {
        visible(kKey0 + i, keys);
    }
    for (UINT i = 0; i < kExtraCount; ++i) {
        set_text(item(kExtra0 + i), trimmed(extra_label(i)));
        visible(kExtra0 + i, mode == Mode::scientific || mode == Mode::programmer);
    }
    visible(kHistory, keys);
    visible(kBases, mode == Mode::programmer);
    for (const UINT id : {kCategory, kFrom, kTo, kResult}) {
        visible(id, !keys);
    }
    const SIZE size = mode == Mode::standard ? SIZE{560, 500} : mode == Mode::scientific ? SIZE{760, 500} : mode == Mode::programmer ? SIZE{760, 580} : SIZE{440, 260};
    SetWindowPos(g.main, nullptr, 0, 0, px(size.cx), px(size.cy), SWP_NOMOVE | SWP_NOZORDER);
    SendMessageW(g.main, WM_SIZE, 0, 0);
    InvalidateRect(g.main, nullptr, TRUE);
    update();
}

void layout() {
    const SIZE c = client(g.main);
    const int gap = px(4);
    place(item(kField), gap, gap, c.cx - 2 * gap, px(52));
    int top = px(60);
    if (g.mode == Mode::converter) {
        place(item(kCategory), gap, top, c.cx - 2 * gap, px(200));
        place(item(kFrom), gap, top + px(34), c.cx / 2 - 2 * gap, px(240));
        place(item(kTo), c.cx / 2 + gap, top + px(34), c.cx / 2 - 2 * gap, px(240));
        place(item(kResult), gap, top + px(72), c.cx - 2 * gap, px(52));
        return;
    }
    if (g.mode == Mode::programmer) {
        place(item(kBases), gap, top, c.cx - 2 * gap, px(76));
        top += px(80);
    }
    const int history = px(170);
    const int columns = g.mode == Mode::standard ? 4 : 7;
    const int area = c.cx - history - 2 * gap;
    const int kw = area / columns, kh = (c.cy - top - gap) / 7;
    for (int i = 0; i < static_cast<int>(kMemoryCount); ++i) {
        place(item(kKey0 + kBaseCount + static_cast<UINT>(i)), gap + i * (area / 4), top, area / 4 - gap, kh - gap);
    }
    const int left = columns == 4 ? 0 : 3; // the extra keys take the three columns on the left
    for (int i = 0; i < static_cast<int>(kBaseCount); ++i) {
        place(item(kKey0 + static_cast<UINT>(i)), gap + (left + i % 4) * kw, top + (i / 4 + 1) * kh, kw - gap, kh - gap);
    }
    for (int i = 0; i < static_cast<int>(kExtraCount); ++i) {
        place(item(kExtra0 + static_cast<UINT>(i)), gap + (i % 3) * kw, top + (i / 3 + 1) * kh, kw - gap, kh - gap);
    }
    place(item(kHistory), c.cx - history, top, history - gap, c.cy - top - gap);
}

bool hex_digit(wchar_t c) noexcept {
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

void press(std::wstring_view key) {
    const std::wstring s = text(item(kField));
    if (key == L"C") {
        put(L"");
    } else if (key == L"=") {
        equals();
    } else if (key == L"\u232B") { // erase to the left
        put(s.substr(0, s.empty() ? 0 : s.size() - 1));
    } else if (key == L"\u00B1") { // change the sign: wraps in -( ) or takes the wrap off again
        put(s.starts_with(L"-(") && s.ends_with(L")") ? s.substr(2, s.size() - 3) : L"-(" + s + L")");
    } else if (key == L"MC") {
        g.stored = 0.0;
    } else if (key == L"MR") {
        put(s + calc::show(g.stored));
    } else if (key == L"M+" || key == L"M\u2212") {
        if (const auto value = calc::eval(s)) {
            g.stored += key == L"M+" ? *value : -*value;
        }
    } else if (calc::is_function(key)) {
        put(s + std::wstring(key) + L"(");
    } else if (g.mode == Mode::programmer && key.size() <= 2 && key.front() >= L'A' && key.front() <= L'F') {
        // a hex digit starts a 0x literal when none is open
        const std::size_t at = s.rfind(L"0x");
        bool open = at != std::wstring::npos;
        for (std::size_t i = open ? at + 2 : s.size(); i < s.size() && open; ++i) {
            open = hex_digit(s[i]);
        }
        put(s + (open ? L"" : L"0x") + static_cast<wchar_t>(key.front() - L'A' + L'a'));
    } else {
        put(s + std::wstring(key));
    }
}

void create(HWND h) {
    g.main = h;
    g.big = make_font(L"Segoe UI", 20);
    g.mono = make_font(L"Consolas", 11);
    const HWND field = ctl(h, L"EDIT", L"", WS_TABSTOP | ES_RIGHT | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kField);
    SendMessageW(field, WM_SETFONT, reinterpret_cast<WPARAM>(g.big.get()), TRUE);
    SendMessageW(field, EM_SETLIMITTEXT, 1000, 0);
    ctl(h, L"LISTBOX", L"", WS_VSCROLL | WS_HSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, WS_EX_CLIENTEDGE, kHistory);
    const HWND bases = ctl(h, L"EDIT", L"", ES_MULTILINE | ES_READONLY, 0, kBases);
    SendMessageW(bases, WM_SETFONT, reinterpret_cast<WPARAM>(g.mono.get()), TRUE);
    for (UINT i = 0; i < kBaseCount + kMemoryCount; ++i) {
        const std::wstring_view key = i < kBaseCount ? kBase[i] : kMemory[i - kBaseCount];
        const HWND button = ctl(h, L"BUTTON", face(key), WS_TABSTOP, 0, kKey0 + i);
        set_kind(button, key == L"=" ? Kind::accent : i >= kBaseCount ? Kind::flat : Kind::normal);
    }
    for (UINT i = 0; i < kExtraCount; ++i) {
        ctl(h, L"BUTTON", L"", WS_TABSTOP, 0, kExtra0 + i);
    }
    const HWND category = ctl(h, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, 0, kCategory);
    for (const calc::Category& c : calc::categories()) {
        SendMessageW(category, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(std::wstring(t(c.name)).c_str()));
    }
    SendMessageW(category, CB_SETCURSEL, 0, 0);
    for (const UINT id : {kFrom, kTo}) {
        ctl(h, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, id);
    }
    const HWND result = ctl(h, L"EDIT", L"", ES_RIGHT | ES_READONLY, WS_EX_CLIENTEDGE, kResult);
    SendMessageW(result, WM_SETFONT, reinterpret_cast<WPARAM>(g.big.get()), TRUE);
    fill_units();
    const Menu menus[] = {{std::wstring(t(Text::calc_mode)), {
        {kModeFirst, std::wstring(t(Text::calc_standard)) + L"\tCtrl+1"},
        {kModeFirst + 1, std::wstring(t(Text::calc_scientific)) + L"\tCtrl+2"},
        {kModeFirst + 2, std::wstring(t(Text::calc_programmer)) + L"\tCtrl+3"},
        {kModeFirst + 3, std::wstring(t(Text::calc_converter)) + L"\tCtrl+4"},
    }}};
    set_menu(h, menus);
}

/// Typed or pasted letters vanish, the caret stays where it was.
void field_changed() {
    const HWND field = item(kField);
    const std::wstring s = text(field);
    const std::wstring good = calc::clean(s, g.mode == Mode::programmer);
    if (good != s) {
        DWORD end = 0;
        SendMessageW(field, EM_GETSEL, 0, reinterpret_cast<LPARAM>(&end));
        const std::size_t dropped = s.size() - good.size();
        const std::size_t at = end > dropped ? end - dropped : 0;
        set_text(field, good); // comes back here once more, clean
        SendMessageW(field, EM_SETSEL, at, static_cast<LPARAM>(at));
    }
    update();
}

void command(UINT id, UINT code) {
    if (id == kField && code == EN_CHANGE) {
        field_changed();
    } else if (id == kCategory && code == CBN_SELCHANGE) {
        fill_units();
        update();
    } else if ((id == kFrom || id == kTo) && code == CBN_SELCHANGE) {
        update();
    } else if (id == kHistory && code == LBN_DBLCLK) {
        const LRESULT i = SendMessageW(item(kHistory), LB_GETCURSEL, 0, 0);
        if (i >= 0 && static_cast<std::size_t>(i) < g.results.size()) {
            put(g.results[static_cast<std::size_t>(i)]);
        }
    } else if (id == kEquals) {
        equals();
    } else if (id == kClear) {
        put(L"");
    } else if (id >= kModeFirst && id < kModeFirst + 4) {
        set_mode(static_cast<Mode>(id - kModeFirst));
    } else if (id >= kKey0 && code == BN_CLICKED) {
        std::wstring_view key;
        if (id >= kExtra0 && id < kExtra0 + kExtraCount) {
            key = extra_label(id - kExtra0);
        } else if (id < kKey0 + kBaseCount) {
            key = kBase[id - kKey0];
        } else if (id < kKey0 + kBaseCount + kMemoryCount) {
            key = kMemory[id - kKey0 - kBaseCount];
        }
        if (!key.empty()) {
            press(key);
        }
        const HWND field = item(kField);
        SetFocus(field);
        const std::size_t n = text(field).size();
        SendMessageW(field, EM_SETSEL, n, static_cast<LPARAM>(n));
    }
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE:
        if (g.main != nullptr) {
            layout();
        }
        return 0;
    case WM_SETFOCUS:
        SetFocus(item(kField));
        return 0;
    case WM_COMMAND:
        command(LOWORD(wp), HIWORD(wp));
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
    const HWND main = window(L"WinCppCalc", t(Text::calc_title), 560, 500, window_proc);
    if (main == nullptr) {
        return 1;
    }
    set_mode(Mode::standard);
    const Key keys[] = {{false, VK_RETURN, kEquals}, {false, VK_ESCAPE, kClear}, {true, '1', kModeFirst},
                        {true, '2', kModeFirst + 1}, {true, '3', kModeFirst + 2}, {true, '4', kModeFirst + 3}};
    return run(main, keys);
}
