// wincpp-dock: the settings of the taskbar's look that go beyond the style: a bar from edge to edge or a floating
// dock, glass or solid, and how strongly the glass is tinted. Each click is written to the settings file at once
// and every WinCpp window follows; there is nothing to save and nothing else is changed.

#include <array>
#include <string>

#include <windows.h>

#include <wincpp/config.h>
#include <wincpp/text.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

using namespace wincpp;
using namespace wincpp::ui;

namespace {

constexpr wchar_t kClass[] = L"WinCppDock";
// three buttons a row: as the style has it, the one, the other
constexpr UINT kShape = 100, kGlass = 110, kLess = 120, kMore = 121, kTintText = 122, kNote = 123, kShapeLabel = 124, kGlassLabel = 125, kTintLabel = 126;
constexpr int kStep = 5;

struct {
    HWND main = nullptr;
    std::array<HWND, 3> shape{}, glass{};
    HWND less = nullptr, more = nullptr, tint = nullptr, note = nullptr;
} g;

std::size_t place_of(Choice choice) {
    return choice == Choice::by_style ? 0 : choice == Choice::on ? 1 : 2;
}

Choice choice_at(std::size_t place) {
    return place == 0 ? Choice::by_style : place == 1 ? Choice::on : Choice::off;
}

void show() {
    const Look look = current_look();
    const Style style = current_style();
    for (std::size_t i = 0; i < 3; ++i) {
        set_active(g.shape[i], place_of(look.dock) == i);
        set_active(g.glass[i], place_of(look.glass) == i);
    }
    SetWindowTextW(g.tint, tf<Text::dock_tint_value>(look.tint).c_str());
    EnableWindow(g.less, look.tint > kMinTint);
    EnableWindow(g.more, look.tint < kMaxTint);
    // what all of it comes to with the style in use
    const std::wstring now = std::wstring(t(dock_on(look, style) ? Text::dock_now_dock : Text::dock_now_bar)) + L"\n" +
                             std::wstring(t(glass_on(look, style) ? Text::dock_now_glass : is_square(style) ? Text::dock_now_square : Text::dock_now_solid));
    SetWindowTextW(g.note, now.c_str());
}

void change(const Look& look) {
    set_look(look);
    reload_settings();
    show();
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == settings_message()) {
        show(); // another program changed the style or the look
        return 0;
    }
    switch (msg) {
    case WM_COMMAND: {
        const UINT id = LOWORD(wp);
        Look look = current_look();
        if (id >= kShape && id < kShape + 3) {
            look.dock = choice_at(id - kShape);
        } else if (id >= kGlass && id < kGlass + 3) {
            look.glass = choice_at(id - kGlass);
        } else if (id == kLess || id == kMore) {
            look.tint = std::clamp(look.tint + (id == kMore ? kStep : -kStep), kMinTint, kMaxTint);
        } else {
            return 0;
        }
        change(look);
        return 0;
    }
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
    g.main = window(kClass, t(Text::dock_title), 600, 330, proc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN);
    if (g.main == nullptr) {
        return 1;
    }
    const int pad = px(16), row = px(34), label = px(130), button = px(140), gap = px(6);
    const auto line = [&](int y, UINT label_id, Text label_text, UINT first, std::array<HWND, 3>& buttons, std::array<Text, 3> names) {
        place(ctl(g.main, L"STATIC", t(label_text), SS_CENTERIMAGE, 0, label_id), pad, y, label, row);
        for (std::size_t i = 0; i < 3; ++i) {
            buttons[i] = ctl(g.main, L"BUTTON", t(names[i]), WS_TABSTOP, 0, first + static_cast<UINT>(i));
            set_kind(buttons[i], Kind::page);
            place(buttons[i], pad + label + static_cast<int>(i) * (button + gap), y, button, row);
        }
    };
    line(pad, kShapeLabel, Text::dock_shape, kShape, g.shape, {Text::dock_by_style, Text::dock_shape_dock, Text::dock_shape_bar});
    line(pad + row + gap * 2, kGlassLabel, Text::dock_glass, kGlass, g.glass, {Text::dock_by_style, Text::dock_on, Text::dock_off});
    const int y = pad + 2 * (row + gap * 2);
    place(ctl(g.main, L"STATIC", t(Text::dock_tint), SS_CENTERIMAGE, 0, kTintLabel), pad, y, label, row);
    g.less = ctl(g.main, L"BUTTON", L"\x2212", WS_TABSTOP, 0, kLess);
    g.more = ctl(g.main, L"BUTTON", L"+", WS_TABSTOP, 0, kMore);
    g.tint = ctl(g.main, L"STATIC", L"", SS_CENTER | SS_CENTERIMAGE, 0, kTintText);
    place(g.less, pad + label, y, row, row);
    place(g.tint, pad + label + row, y, px(70), row);
    place(g.more, pad + label + row + px(70), y, row, row);
    g.note = ctl(g.main, L"STATIC", L"", 0, 0, kNote);
    place(g.note, pad, y + row + gap * 3, client(g.main).cx - 2 * pad, px(96));
    show();
    return ui::run(g.main);
}
