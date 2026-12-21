// Drawing with the graphics card: Direct2D and DirectWrite on a Direct3D 11 device, shown through a flip swap
// chain. For the windows that repaint often or show video; the rest of the library paints with GDI. Everything
// here is used from the window thread only.
//
// A program asks Canvas::make() for its window. Nothing comes back on a PC without a usable graphics card, or
// with WINCPP_GPU=off: the program then paints with GDI as before.
#pragma once
#include <cstdint>
#include <map>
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

/// True when there is a graphics card to draw with (and WINCPP_GPU is not "off"). A window that wants a
/// see-through canvas must know before it is made: such a window has WS_EX_NOREDIRECTIONBITMAP.
bool available();
/// WINCPP_GPU=on: the programs that are there all day (taskbar, Start menu, desktop) draw with the card as well.
/// They do not by themselves: the card's driver keeps some 70 MB and forty threads for a program that uses it.
bool asked_for();

/// Whether a see-through canvas can be made here: tried once, on a window nobody sees. A window is made with
/// WS_EX_NOREDIRECTIONBITMAP exactly when this says yes.
bool see_through_works();

/// How glass looks. Sizes are pixels.
struct Glass {
    COLORREF tint = 0;
    float tint_part = 0.6F; // 0 clear, 1 the tint alone
    float corner = 0;       // the radius of the corners; half the height makes a pill
    float bezel = 14;       // how far in from the outline the glass curves and bends what is behind it
    float bend = 10;        // how far it bends it, at the outline
    float rim = 0.35F;      // the light on the outline
};
/// Glass over a copy of the screen: blurred, bent near the outline, tinted, lit at the rim, with soft corners
/// cut in. `bgra`: the screen behind the surface and `margin` pixels more on every side, top row first, `w` x `h`
/// with the margins. The picture is the surface alone. Empty without a graphics card that can.
Picture glass(const std::uint8_t* bgra, int w, int h, int margin, const Glass& look);

/// After end() said the device is lost: every picture and canvas made before is void. The next make() or picture
/// starts a new device.
void forget();
/// Asks the driver and Direct2D to give back what they keep for the next drawing; that drawing is then slower once.
/// For a program that waits; does nothing before the first canvas.
void rest();

struct Font {
    std::wstring face;
    float size = 12; // pixels
    int weight = 400;
};

class Canvas {
public:
    /// `see_through`: for a window made with WS_EX_NOREDIRECTIONBITMAP. What is left clear (clear_through) shows
    /// what lies behind the window, and edges drawn here are soft against it.
    static std::unique_ptr<Canvas> make(HWND window, bool see_through = false);
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    /// Starts a picture of the window at its size now. False: nothing can be drawn (no size, or the device is lost).
    bool begin();
    /// Shows it. False: the device is lost, see forget().
    bool end();
    SIZE size() const noexcept { return size_; }

    void clear(COLORREF colour);
    /// Nothing drawn anywhere: on a see-through canvas the screen behind shows.
    void clear_through();
    void fill(const RECT& r, COLORREF colour, float alpha = 1.0F);
    /// A rectangle with round corners of `radius`; `border` draws a line of that colour around it.
    void round(const RECT& r, float radius, COLORREF colour, float alpha = 1.0F, const COLORREF* border = nullptr);
    /// One line, in the middle of `r` from top to bottom. `format`: DT_CENTER, DT_RIGHT, DT_END_ELLIPSIS.
    void line(std::wstring_view text, const RECT& r, const Font& font, COLORREF colour, UINT format);
    float width(std::wstring_view text, const Font& font);
    /// An icon stretched into `to`. Its picture is kept by the handle: forget_icons() when handles may be reused.
    void icon(HICON icon, const RECT& to);
    void forget_icons();
    /// Until unclip(), nothing is drawn outside `r`.
    void clip(const RECT& r);
    void unclip();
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
    wil::com_ptr_nothrow<IUnknown> composer_, target_, visual_; // DirectComposition, of a see-through canvas
    std::map<HICON, Picture> icons_;
    bool drawing_ = false, see_through_ = false;
};

} // namespace wincpp::ui::gpu
