// Motion: windows rise and fade in, button hover fades. All off when Windows' "animation effects" is off.
#include <wincpp/ui/ui.h>

#include <algorithm>
#include <unordered_map>

namespace wincpp::ui {

namespace {

constexpr float kOpenMs = 220.0f, kHoverMs = 140.0f;
constexpr UINT_PTR kOpenTimer = 0xA11, kHoverTimer = 0xA12;

struct Opening {
    ULONGLONG start;
    int x, y; // where the window ends up
};
struct Hover {
    float level, target;
    ULONGLONG last;
};
// windows live on the UI thread only
std::unordered_map<HWND, Opening> g_opening;
std::unordered_map<HWND, Hover> g_hover;

bool enabled() noexcept {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return on != FALSE;
}

/// Fast start, soft landing.
float ease(float t) noexcept {
    const float rest = 1.0f - std::clamp(t, 0.0f, 1.0f);
    return 1.0f - rest * rest * rest;
}

void CALLBACK open_step(HWND h, UINT, UINT_PTR id, DWORD) {
    const auto it = g_opening.find(h);
    if (it == g_opening.end()) {
        KillTimer(h, id);
        return;
    }
    const float t = ease(static_cast<float>(GetTickCount64() - it->second.start) / kOpenMs);
    SetLayeredWindowAttributes(h, 0, static_cast<BYTE>(t * 255.0f), LWA_ALPHA);
    SetWindowPos(h, nullptr, it->second.x, it->second.y + static_cast<int>((1.0f - t) * static_cast<float>(px(18))), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (t >= 1.0f) {
        KillTimer(h, id);
        // a plain window draws faster than a layered one
        SetWindowLongPtrW(h, GWL_EXSTYLE, GetWindowLongPtrW(h, GWL_EXSTYLE) & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
        g_opening.erase(it);
    }
}

void CALLBACK hover_step(HWND h, UINT, UINT_PTR id, DWORD) {
    const auto it = g_hover.find(h);
    if (it == g_hover.end() || !IsWindow(h)) {
        KillTimer(h, id);
        return;
    }
    Hover& v = it->second;
    const ULONGLONG now = GetTickCount64();
    const float step = static_cast<float>(now - v.last) / kHoverMs;
    v.last = now;
    v.level = v.target > v.level ? std::min(v.level + step, v.target) : std::max(v.level - step, v.target);
    InvalidateRect(h, nullptr, FALSE);
    if (v.level == v.target) {
        KillTimer(h, id);
        if (v.target == 0.0f) {
            g_hover.erase(it); // nothing to remember about a control at rest
        }
    }
}

} // namespace

void animate_open(HWND h) {
    if (!enabled()) {
        return;
    }
    RECT r = {};
    GetWindowRect(h, &r);
    SetWindowLongPtrW(h, GWL_EXSTYLE, GetWindowLongPtrW(h, GWL_EXSTYLE) | WS_EX_LAYERED);
    SetLayeredWindowAttributes(h, 0, 0, LWA_ALPHA);
    g_opening[h] = {GetTickCount64(), r.left, r.top};
    SetTimer(h, kOpenTimer, 10, open_step);
}

float hover_level(HWND h, bool hot) {
    const float target = hot ? 1.0f : 0.0f;
    if (!enabled()) {
        return target;
    }
    auto it = g_hover.find(h);
    if (it == g_hover.end()) {
        if (!hot) {
            return 0.0f;
        }
        it = g_hover.emplace(h, Hover{0.0f, 0.0f, GetTickCount64()}).first;
    }
    Hover& v = it->second;
    if (v.target != target) {
        v.target = target;
        v.last = GetTickCount64();
        SetTimer(h, kHoverTimer, 10, hover_step);
    }
    return v.level;
}

} // namespace wincpp::ui
