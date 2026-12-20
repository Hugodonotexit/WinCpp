#include <wincpp/ui/place.h>

#include <algorithm>

#include <windows.h>

namespace wincpp::ui {

Place fit(Area work, int w, int h) noexcept {
    if (work.w <= 0 || work.h <= 0) {
        return {work.left, work.top, std::max(w, 1), std::max(h, 1)};
    }
    const int margin = std::max(std::min(work.w, work.h) / 24, 24); // about 4% of the shorter side
    const int max_w = std::max(work.w - 2 * margin, work.w / 2), max_h = std::max(work.h - 2 * margin, work.h / 2);
    w = std::clamp(w, 1, std::max(max_w, 1));
    h = std::clamp(h, 1, std::max(max_h, 1));
    return {work.left + (work.w - w) / 2, work.top + (work.h - h) / 2, w, h};
}

std::size_t fitting(std::span<const int> widths, int available, int gap, int more) noexcept {
    const auto count_within = [&](int room) {
        std::size_t count = 0;
        int used = 0;
        for (const int width : widths) {
            const int next = used + (count > 0 ? gap : 0) + width;
            if (next > room) {
                break;
            }
            used = next;
            ++count;
        }
        return count;
    };
    const std::size_t all = count_within(available);
    return all == widths.size() ? all : count_within(available - more - gap);
}

Knob scroll_knob(int scroll, int content, int view, int track, int least) noexcept {
    if (content <= view || view <= 0 || track <= 0) {
        return {};
    }
    const int length = std::min(track, std::max(least, static_cast<int>(static_cast<long long>(track) * view / content)));
    const int range = content - view;
    return {static_cast<int>(static_cast<long long>(track - length) * std::clamp(scroll, 0, range) / range), length};
}

int scroll_of_knob(int start, int content, int view, int track, int least) noexcept {
    const Knob knob = scroll_knob(0, content, view, track, least);
    const int room = track - knob.length;
    if (knob.length == 0 || room <= 0) {
        return 0;
    }
    return static_cast<int>(static_cast<long long>(std::clamp(start, 0, room)) * (content - view) / room);
}

Place centered(int w, int h) noexcept {
    POINT pointer = {};
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    // before there is a window, where the user clicked is the best guess at the monitor they look at
    if (!GetCursorPos(&pointer) || !GetMonitorInfoW(MonitorFromPoint(pointer, MONITOR_DEFAULTTONEAREST), &info)) {
        return {CW_USEDEFAULT, CW_USEDEFAULT, w, h}; // leave it to Windows
    }
    const RECT& r = info.rcWork;
    return fit({r.left, r.top, r.right - r.left, r.bottom - r.top}, w, h);
}

} // namespace wincpp::ui
