// Drawing with the graphics card: Direct2D and DirectWrite on a Direct3D 11 device, shown through a flip swap
// chain. For the windows that repaint often or show video; the rest of the library paints with GDI. Everything
// here is used from the window thread only.
//
// A program asks Canvas::make() for its window. Nothing comes back on a PC without a usable graphics card, or
// with WINCPP_GPU=off: the program then paints with GDI as before.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include <windows.h>

#include <d2d1_1.h>
#include <dxgi1_2.h>

#include <wil/com.h>

namespace wincpp::ui::gpu {

/// A picture that lives on the graphics card. Empty when it could not be made.
using Picture = wil::com_ptr_nothrow<ID2D1Bitmap1>;

/// 32-bit pixels, blue first, top row first. `opaque`: the fourth byte means nothing; else it is the alpha the
/// colours are already multiplied by.
Picture from_pixels(const std::uint8_t* bgra, int w, int h, bool opaque);
/// An icon at its own size, with its transparency.
Picture from_icon(HICON icon);

/// A texture another Direct3D device shares with this one (the video decoder's): the picture, and the lock that
/// must be held while it is drawn.
struct Shared {
    Picture picture;
    wil::com_ptr_nothrow<IDXGIKeyedMutex> lock;
};
Shared open_shared(HANDLE texture);

/// After end() said the device is lost: every picture and canvas made before is void. The next make() or picture
/// starts a new device.
void forget();

struct Font {
    std::wstring face;
    float size = 12; // pixels
    int weight = 400;
};

class Canvas {
public:
    static std::unique_ptr<Canvas> make(HWND window);
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    /// Starts a picture of the window at its size now. False: nothing can be drawn (no size, or the device is lost).
    bool begin();
    /// Shows it. False: the device is lost, see forget().
    bool end();
    SIZE size() const noexcept { return size_; }

    void clear(COLORREF colour);
    void fill(const RECT& r, COLORREF colour, float alpha = 1.0F);
    /// `from`: the part of the picture, all of it when null.
    void draw(const Picture& picture, const RECT& to, const RECT* from = nullptr, float alpha = 1.0F);
    /// Wrapped at words inside `r`, cut with "..." where the box ends.
    void text(std::wstring_view text, const RECT& r, const Font& font, COLORREF colour, bool centred);

    /// What is drawn between begin_layer() and end_layer() goes into a picture of the window's size that is kept:
    /// draw_layer() puts it on top in later frames without drawing its parts again.
    bool begin_layer();
    void end_layer();
    bool has_layer() const noexcept;
    void draw_layer();

private:
    Canvas() = default;
    bool resize();

    HWND window_ = nullptr;
    SIZE size_{};
    wil::com_ptr_nothrow<IDXGISwapChain1> chain_;
    wil::com_ptr_nothrow<ID2D1DeviceContext> context_;
    wil::com_ptr_nothrow<ID2D1Bitmap1> back_, layer_;
    wil::com_ptr_nothrow<ID2D1SolidColorBrush> brush_;
    bool drawing_ = false;
};

} // namespace wincpp::ui::gpu
