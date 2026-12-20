// One way to draw for both kinds of window: with GDI into a device context, or with the graphics card onto a
// canvas (gpu.h). A window that paints itself writes its picture once, against Surface, and shows it either way.
#pragma once
#include <optional>
#include <string_view>

#include <windows.h>

#include <wincpp/ui/gpu.h>
#include <wincpp/ui/style.h>

namespace wincpp::ui {

class Surface {
public:
    virtual void fill(const RECT& r, Colour colour) = 0;
    /// `diameter`: of the corner, as round_rect takes it.
    virtual void round(const RECT& r, int diameter, Colour back, std::optional<Colour> border = std::nullopt) = 0;
    /// One line, in the middle of `r` from top to bottom. `format`: DT_CENTER, DT_RIGHT, DT_END_ELLIPSIS.
    /// `font`: the interface font when null.
    virtual void label(std::wstring_view s, const RECT& r, Colour colour, UINT format, HFONT font = nullptr) = 0;
    /// One glyph of the icon font, centred in `r`.
    virtual void glyph(std::wstring_view g, const RECT& r, Colour colour, int pt) = 0;
    virtual void icon(HICON icon, int x, int y, int size) = 0;
    /// How wide `s` is in `font`.
    virtual int width(std::wstring_view s, HFONT font = nullptr) = 0;
    /// Until unclip(), nothing is drawn outside `r`. Not nested.
    virtual void clip(const RECT& r) = 0;
    virtual void unclip() = 0;

protected:
    ~Surface() = default;
};

class GdiSurface final : public Surface {
public:
    explicit GdiSurface(HDC dc) noexcept : dc_(dc) {}
    void fill(const RECT& r, Colour colour) override;
    void round(const RECT& r, int diameter, Colour back, std::optional<Colour> border) override;
    void label(std::wstring_view s, const RECT& r, Colour colour, UINT format, HFONT font) override;
    void glyph(std::wstring_view g, const RECT& r, Colour colour, int pt) override;
    void icon(HICON icon, int x, int y, int size) override;
    int width(std::wstring_view s, HFONT font) override;
    void clip(const RECT& r) override;
    void unclip() override;

private:
    HDC dc_;
};

class GpuSurface final : public Surface {
public:
    explicit GpuSurface(gpu::Canvas& canvas) noexcept : canvas_(canvas) {}
    void fill(const RECT& r, Colour colour) override;
    void round(const RECT& r, int diameter, Colour back, std::optional<Colour> border) override;
    void label(std::wstring_view s, const RECT& r, Colour colour, UINT format, HFONT font) override;
    void glyph(std::wstring_view g, const RECT& r, Colour colour, int pt) override;
    void icon(HICON icon, int x, int y, int size) override;
    int width(std::wstring_view s, HFONT font) override;
    void clip(const RECT& r) override;
    void unclip() override;

private:
    gpu::Canvas& canvas_;
};

} // namespace wincpp::ui
