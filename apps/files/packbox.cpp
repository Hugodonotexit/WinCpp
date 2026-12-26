#include "packbox.h"

#include <algorithm>

#include <wincpp/mft.h>
#include <wincpp/text.h>
#include <wincpp/ui/style.h>
#include <wincpp/ui/ui.h>

namespace wincpp::files::packbox {

namespace {

using namespace wincpp::ui;

constexpr UINT kCancelId = 100;
constexpr UINT_PTR kShowTimer = 1, kTickTimer = 2;

struct {
    HWND window = nullptr, cancel = nullptr;
    std::wstring heading;
    std::shared_ptr<zip::Progress> progress;
    ULONGLONG began = 0; // when the first bytes were done
} g;

void paint(HDC dc, const RECT& all) {
    const Palette& p = palette();
    fill(dc, all, p.bg);
    if (!g.progress) {
        return;
    }
    const std::uint64_t total = g.progress->total, done = std::min<std::uint64_t>(g.progress->done, total);
    const auto font = wil::SelectObject(dc, ui_font());
    const int left = px(20), right = all.right - px(20);
    constexpr UINT kLine = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS;
    label(dc, g.heading, {left, px(14), right, px(38)}, p.text, kLine);
    const RECT track{left, px(48), right, px(54)};
    const int round = is_fluent(current_style()) ? px(6) : 0;
    round_rect(dc, track, round, mix(p.bg, p.dim, 0.3F));
    if (total != 0 && done != 0) {
        RECT filled = track;
        filled.right = track.left + std::max(static_cast<int>(static_cast<double>(track.right - track.left) * static_cast<double>(done) / static_cast<double>(total)), px(6));
        round_rect(dc, filled, round, p.accent);
    }
    std::wstring line(t(g.progress->cancel ? Text::fm_zip_stopping : Text::fm_zip_counting));
    if (total != 0 && !g.progress->cancel) {
        line = std::to_wstring(done * 100 / total) + L"%  \xB7  " + tf<Text::fm_zip_so_far>(mft::human_size(done), mft::human_size(total));
        if (const auto seconds = zip::seconds_left(done, total, g.began != 0 ? GetTickCount64() - g.began : 0)) {
            line += L"  \xB7  " + (*seconds < 60 ? tf<Text::fm_zip_left_s>(std::to_wstring(*seconds)) : tf<Text::fm_zip_left_m>(std::to_wstring((*seconds + 59) / 60)));
        }
    }
    label(dc, line, {left, px(62), right, px(84)}, p.dim, kLine);
}

void stop() {
    if (g.progress) {
        g.progress->cancel = true;
        EnableWindow(g.cancel, FALSE);
        InvalidateRect(g.window, nullptr, FALSE);
    }
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT:
        paint_buffered(h, paint);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == kCancelId) {
            stop();
        }
        return 0;
    case WM_CLOSE:
        stop(); // the window goes when the work has ended
        return 0;
    case WM_TIMER:
        if (wp == kShowTimer) {
            show_now();
        } else {
            if (g.began == 0 && g.progress && g.progress->done != 0) {
                g.began = GetTickCount64();
            }
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

void open(std::wstring heading, std::shared_ptr<zip::Progress> progress) {
    close();
    g.heading = std::move(heading);
    g.progress = std::move(progress);
    g.began = 0;
    g.window = ui::window(L"WinCppPackBox", g.heading, 460, 176, proc, WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN);
    if (g.window == nullptr) {
        return; // the work goes on without it
    }
    g.cancel = ctl(g.window, L"BUTTON", t(Text::ui_cancel), WS_TABSTOP, 0, kCancelId);
    const SIZE inside = client(g.window);
    place(g.cancel, inside.cx - px(20) - px(96), inside.cy - px(14) - px(30), px(96), px(30));
    attach_theme(g.window);
    paints_itself(g.window);
    SetTimer(g.window, kShowTimer, 400, nullptr);
    SetTimer(g.window, kTickTimer, 150, nullptr);
}

void show_now() {
    if (g.window != nullptr) {
        KillTimer(g.window, kShowTimer);
        ShowWindow(g.window, SW_SHOWNORMAL);
    }
}

bool close() {
    const HWND window = std::exchange(g.window, nullptr);
    const bool seen = window != nullptr && GetActiveWindow() == window;
    if (window != nullptr) {
        DestroyWindow(window);
    }
    g.cancel = nullptr;
    g.progress.reset();
    return seen;
}

} // namespace wincpp::files::packbox
