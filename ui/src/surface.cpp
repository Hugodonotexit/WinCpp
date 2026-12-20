#include <wincpp/ui/surface.h>

#include <cmath>
#include <string>

#include <wil/resource.h>

#include <wincpp/ui/ui.h>

namespace wincpp::ui {

void GdiSurface::fill(const RECT& r, Colour colour) {
    ui::fill(dc_, r, colour);
}

void GdiSurface::round(const RECT& r, int diameter, Colour back, std::optional<Colour> border) {
    round_rect(dc_, r, diameter, back, border);
}

void GdiSurface::label(std::wstring_view s, const RECT& r, Colour colour, UINT format, HFONT font) {
    const auto old = wil::SelectObject(dc_, font != nullptr ? font : ui_font());
    ui::label(dc_, s, r, colour, format | DT_NOPREFIX);
}

void GdiSurface::glyph(std::wstring_view g, const RECT& r, Colour colour, int pt) {
    ui::glyph(dc_, g, r, colour, pt);
}

void GdiSurface::icon(HICON icon, int x, int y, int size) {
    if (icon != nullptr) {
        DrawIconEx(dc_, x, y, icon, size, size, 0, nullptr, DI_NORMAL);
    }
}

int GdiSurface::width(std::wstring_view s, HFONT font) {
    const auto old = wil::SelectObject(dc_, font != nullptr ? font : ui_font());
    return text_width(dc_, s);
}

void GdiSurface::clip(const RECT& r) {
    IntersectClipRect(dc_, r.left, r.top, r.right, r.bottom);
}

void GdiSurface::unclip() {
    SelectClipRgn(dc_, nullptr);
}

namespace {

/// The same face, size and weight for the graphics card's text as GDI's font has.
gpu::Font font_of(HFONT font) {
    LOGFONTW made = {};
    gpu::Font out{L"Segoe UI", static_cast<float>(px(12)), 400};
    if (GetObjectW(font != nullptr ? font : ui_font(), sizeof(made), &made) != 0) {
        out.face = made.lfFaceName;
        out.size = static_cast<float>(made.lfHeight < 0 ? -made.lfHeight : made.lfHeight);
        out.weight = made.lfWeight > 0 ? made.lfWeight : 400;
    }
    return out;
}

} // namespace

void GpuSurface::fill(const RECT& r, Colour colour) {
    canvas_.fill(r, colour);
}

void GpuSurface::round(const RECT& r, int diameter, Colour back, std::optional<Colour> border) {
    const COLORREF line = border.value_or(back);
    canvas_.round(r, static_cast<float>(diameter) / 2.0F, back, 1.0F, border ? &line : nullptr);
}

void GpuSurface::label(std::wstring_view s, const RECT& r, Colour colour, UINT format, HFONT font) {
    canvas_.line(s, r, font_of(font), colour, format);
}

void GpuSurface::glyph(std::wstring_view g, const RECT& r, Colour colour, int pt) {
    canvas_.line(g, r, gpu::Font{std::wstring(icon_face()), static_cast<float>(px(pt * 96 / 72)), 400}, colour, DT_CENTER);
}

void GpuSurface::icon(HICON icon, int x, int y, int size) {
    canvas_.icon(icon, RECT{x, y, x + size, y + size});
}

void GpuSurface::clip(const RECT& r) {
    canvas_.clip(r);
}

void GpuSurface::unclip() {
    canvas_.unclip();
}

int GpuSurface::width(std::wstring_view s, HFONT font) {
    return static_cast<int>(std::ceil(canvas_.width(s, font_of(font))));
}

} // namespace wincpp::ui
