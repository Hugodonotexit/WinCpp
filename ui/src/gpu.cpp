#include <wincpp/ui/gpu.h>

#include <algorithm>
#include <cwchar>
#include <map>
#include <tuple>
#include <vector>

#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <dwrite.h>

#include <wil/resource.h>

#include "gpu_core.h"

namespace wincpp::ui::gpu {

namespace {

/// What every canvas of the process shares.
struct Core {
    wil::com_ptr_nothrow<ID3D11Device> device;
    wil::com_ptr_nothrow<ID2D1Factory1> factory;
    wil::com_ptr_nothrow<ID2D1Device> device2d;
    wil::com_ptr_nothrow<ID2D1DeviceContext> maker; // makes pictures; they can be drawn on every canvas
    wil::com_ptr_nothrow<IDXGIFactory2> dxgi;
    wil::com_ptr_nothrow<IDWriteFactory> write;
    std::map<std::tuple<std::wstring, int, int>, wil::com_ptr_nothrow<IDWriteTextFormat>> formats;
};
std::unique_ptr<Core> g_core;
bool g_tried = false;

bool switched_off() {
    wchar_t value[8] = {};
    const DWORD n = GetEnvironmentVariableW(L"WINCPP_GPU", value, 8);
    return n > 0 && n < 8 && std::wstring_view(value) == L"off";
}

Core* core() {
    if (g_core || g_tried) {
        return g_core.get();
    }
    g_tried = true;
    if (switched_off()) {
        return nullptr;
    }
    auto made = std::make_unique<Core>();
    // a real graphics card only: the software device would cost more than GDI does. No worker threads of the
    // driver's: it starts dozens of them for games, and a window of buttons and text draws no faster with them
    constexpr UINT kind = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, kind, nullptr, 0, D3D11_SDK_VERSION, &made->device, nullptr, nullptr))) {
        return nullptr;
    }
    const auto as_dxgi = made->device.try_query<IDXGIDevice>();
    wil::com_ptr_nothrow<IDXGIAdapter> adapter;
    const D2D1_FACTORY_OPTIONS options = {};
    if (!as_dxgi || FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options, made->factory.put_void()))
        || FAILED(made->factory->CreateDevice(as_dxgi.get(), &made->device2d))
        || FAILED(made->device2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &made->maker)) || FAILED(as_dxgi->GetAdapter(&adapter))
        || FAILED(adapter->GetParent(IID_PPV_ARGS(&made->dxgi)))
        || FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(made->write.put())))) {
        return nullptr;
    }
    g_core = std::move(made);
    return g_core.get();
}

D2D1_COLOR_F colour_of(COLORREF c, float alpha) {
    return {GetRValue(c) / 255.0F, GetGValue(c) / 255.0F, GetBValue(c) / 255.0F, alpha};
}

D2D1_RECT_F rect_of(const RECT& r) {
    return {static_cast<float>(r.left), static_cast<float>(r.top), static_cast<float>(r.right), static_cast<float>(r.bottom)};
}

D2D1_BITMAP_PROPERTIES1 picture_kind(bool opaque, D2D1_BITMAP_OPTIONS options = D2D1_BITMAP_OPTIONS_NONE) {
    D2D1_BITMAP_PROPERTIES1 kind = {};
    kind.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, opaque ? D2D1_ALPHA_MODE_IGNORE : D2D1_ALPHA_MODE_PREMULTIPLIED};
    kind.dpiX = kind.dpiY = 96.0F;
    kind.bitmapOptions = options;
    return kind;
}

IDWriteTextFormat* format_of(Core& c, const Font& font, bool centred) {
    const auto key = std::make_tuple(font.face, static_cast<int>(font.size * 4.0F) * 2 + (centred ? 1 : 0), font.weight);
    if (const auto found = c.formats.find(key); found != c.formats.end()) {
        return found->second.get();
    }
    wil::com_ptr_nothrow<IDWriteTextFormat> format;
    if (FAILED(c.write->CreateTextFormat(font.face.c_str(), nullptr, static_cast<DWRITE_FONT_WEIGHT>(font.weight), DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            std::max(font.size, 1.0F), L"", &format))) {
        return nullptr;
    }
    format->SetTextAlignment(centred ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    wil::com_ptr_nothrow<IDWriteInlineObject> dots;
    if (SUCCEEDED(c.write->CreateEllipsisTrimmingSign(format.get(), &dots))) {
        const DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        format->SetTrimming(&trimming, dots.get());
    }
    return c.formats.emplace(key, std::move(format)).first->second.get();
}

} // namespace

namespace detail {

ID3D11Device* device() {
    Core* c = core();
    return c != nullptr ? c->device.get() : nullptr;
}

ID2D1DeviceContext* maker() {
    Core* c = core();
    return c != nullptr ? c->maker.get() : nullptr;
}

} // namespace detail

bool asked_for() {
    wchar_t value[8] = {};
    const DWORD n = GetEnvironmentVariableW(L"WINCPP_GPU", value, 8);
    return n > 0 && n < 8 && std::wstring_view(value) == L"on";
}

bool available() {
    return core() != nullptr;
}

bool see_through_works() {
    static const bool works = [] {
        if (!available()) {
            return false;
        }
        const HWND probe = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (probe == nullptr) {
            return false;
        }
        const bool made = Canvas::make(probe, true) != nullptr;
        DestroyWindow(probe);
        return made;
    }();
    return works;
}

Picture from_pixels(const std::uint8_t* bgra, int w, int h, bool opaque) {
    Core* c = core();
    Picture out;
    if (c == nullptr || bgra == nullptr || w <= 0 || h <= 0) {
        return out;
    }
    const D2D1_BITMAP_PROPERTIES1 kind = picture_kind(opaque);
    (void)c->maker->CreateBitmap({static_cast<UINT32>(w), static_cast<UINT32>(h)}, bgra, static_cast<UINT32>(w) * 4, &kind, &out);
    return out;
}

Picture from_icon(HICON icon) {
    ICONINFO parts = {};
    if (icon == nullptr || !GetIconInfo(icon, &parts)) {
        return {};
    }
    const wil::unique_hbitmap colour(parts.hbmColor), mask(parts.hbmMask);
    BITMAP shape = {};
    if (!colour || GetObjectW(colour.get(), sizeof(shape), &shape) == 0 || shape.bmWidth <= 0 || shape.bmHeight <= 0) {
        return {}; // a black-and-white icon: nothing the desktop shows today
    }
    const int w = shape.bmWidth, h = shape.bmHeight;
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    const std::size_t count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    std::vector<std::uint8_t> pixels(count * 4), holes(count * 4);
    const wil::unique_hdc dc(CreateCompatibleDC(nullptr));
    if (!dc || GetDIBits(dc.get(), colour.get(), 0, static_cast<UINT>(h), pixels.data(), &info, DIB_RGB_COLORS) == 0) {
        return {};
    }
    bool has_alpha = false;
    for (std::size_t i = 0; i < count && !has_alpha; ++i) {
        has_alpha = pixels[i * 4 + 3] != 0;
    }
    if (!has_alpha) {
        // an icon of the old kind: its second bitmap says which pixels are see-through (white there)
        const bool masked = mask && GetDIBits(dc.get(), mask.get(), 0, static_cast<UINT>(h), holes.data(), &info, DIB_RGB_COLORS) != 0;
        for (std::size_t i = 0; i < count; ++i) {
            pixels[i * 4 + 3] = masked && holes[i * 4] != 0 ? 0 : 255;
        }
    }
    for (std::size_t i = 0; i < count; ++i) { // the card wants the colours multiplied by the alpha
        const unsigned a = pixels[i * 4 + 3];
        for (std::size_t k = 0; k < 3; ++k) {
            pixels[i * 4 + k] = static_cast<std::uint8_t>(pixels[i * 4 + k] * a / 255);
        }
    }
    return from_pixels(pixels.data(), w, h, false);
}

Shared open_shared(HANDLE texture) {
    Core* c = core();
    Shared out;
    wil::com_ptr_nothrow<ID3D11Texture2D> opened;
    if (c == nullptr || texture == nullptr || FAILED(c->device->OpenSharedResource(texture, IID_PPV_ARGS(&opened)))) {
        return out;
    }
    const auto surface = opened.try_query<IDXGISurface>();
    D2D1_BITMAP_PROPERTIES1 kind = picture_kind(true);
    kind.pixelFormat.format = DXGI_FORMAT_UNKNOWN; // the texture's own: with or without a meaning for the fourth byte
    if (!surface || FAILED(c->maker->CreateBitmapFromDxgiSurface(surface.get(), &kind, &out.picture))) {
        out.picture.reset();
        return out;
    }
    out.lock = opened.try_query<IDXGIKeyedMutex>();
    return out;
}

void rest() {
    if (!g_core) {
        return;
    }
    g_core->device2d->ClearResources(0);
    if (const auto as_dxgi = g_core->device.try_query<IDXGIDevice3>()) {
        as_dxgi->Trim();
    }
}

void forget() {
    detail::forget_glass();
    g_core.reset();
    g_tried = false;
}

std::unique_ptr<Canvas> Canvas::make(HWND window, bool see_through) {
    Core* c = core();
    if (c == nullptr || window == nullptr) {
        return nullptr;
    }
    std::unique_ptr<Canvas> out(new Canvas());
    out->window_ = window;
    out->see_through_ = see_through;
    RECT r = {};
    GetClientRect(window, &r);
    DXGI_SWAP_CHAIN_DESC1 chain = {};
    chain.Width = static_cast<UINT>(std::max<LONG>(r.right, 1));
    chain.Height = static_cast<UINT>(std::max<LONG>(r.bottom, 1));
    chain.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    chain.SampleDesc.Count = 1;
    chain.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    chain.BufferCount = 2;
    chain.Scaling = see_through ? DXGI_SCALING_STRETCH : DXGI_SCALING_NONE;
    chain.SwapEffect = see_through ? DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL : DXGI_SWAP_EFFECT_FLIP_DISCARD;
    chain.AlphaMode = see_through ? DXGI_ALPHA_MODE_PREMULTIPLIED : DXGI_ALPHA_MODE_IGNORE;
    if (see_through) {
        // a picture with see-through parts cannot belong to the window itself: Windows lays it over the screen
        const auto as_dxgi = c->device.try_query<IDXGIDevice>();
        wil::com_ptr_nothrow<IDCompositionDevice> composer;
        wil::com_ptr_nothrow<IDCompositionTarget> target;
        wil::com_ptr_nothrow<IDCompositionVisual> visual;
        if (!as_dxgi || FAILED(c->dxgi->CreateSwapChainForComposition(c->device.get(), &chain, nullptr, &out->chain_))
            || FAILED(DCompositionCreateDevice(as_dxgi.get(), IID_PPV_ARGS(&composer))) || FAILED(composer->CreateTargetForHwnd(window, TRUE, &target))
            || FAILED(composer->CreateVisual(&visual)) || FAILED(visual->SetContent(out->chain_.get())) || FAILED(target->SetRoot(visual.get()))
            || FAILED(composer->Commit())) {
            return nullptr;
        }
        out->composer_ = composer;
        out->target_ = target;
        out->visual_ = visual;
    } else if (FAILED(c->dxgi->CreateSwapChainForHwnd(c->device.get(), window, &chain, nullptr, nullptr, &out->chain_))) {
        return nullptr;
    }
    if (FAILED(c->device2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &out->context_))
        || FAILED(out->context_->CreateSolidColorBrush(D2D1_COLOR_F{0, 0, 0, 1}, &out->brush_))) {
        return nullptr;
    }
    (void)c->dxgi->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER); // Alt+Enter is not ours to take
    out->context_->SetDpi(96.0F, 96.0F); // every number here is a pixel
    out->context_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return out;
}

Canvas::~Canvas() {
    if (context_) {
        context_->SetTarget(nullptr);
    }
}

bool Canvas::resize() {
    RECT r = {};
    GetClientRect(window_, &r);
    if (r.right <= 0 || r.bottom <= 0) {
        return false;
    }
    if (back_ && size_.cx == r.right && size_.cy == r.bottom) {
        return true;
    }
    context_->SetTarget(nullptr);
    back_.reset();
    layer_.reset();
    if (FAILED(chain_->ResizeBuffers(0, static_cast<UINT>(r.right), static_cast<UINT>(r.bottom), DXGI_FORMAT_UNKNOWN, 0))) {
        return false;
    }
    wil::com_ptr_nothrow<IDXGISurface> surface;
    const D2D1_BITMAP_PROPERTIES1 kind = picture_kind(!see_through_, D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW);
    if (FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&surface))) || FAILED(context_->CreateBitmapFromDxgiSurface(surface.get(), &kind, &back_))) {
        return false;
    }
    size_ = {r.right, r.bottom};
    return true;
}

bool Canvas::begin() {
    if (drawing_ || !resize()) {
        return false;
    }
    context_->SetTarget(back_.get());
    context_->BeginDraw();
    drawing_ = true;
    return true;
}

bool Canvas::end() {
    if (!drawing_) {
        return true;
    }
    drawing_ = false;
    const HRESULT drawn = context_->EndDraw();
    if (drawn == D2DERR_RECREATE_TARGET) {
        return false;
    }
    const HRESULT shown = chain_->Present(0, 0); // no waiting for the screen: the window thread has other work
    return shown != DXGI_ERROR_DEVICE_REMOVED && shown != DXGI_ERROR_DEVICE_RESET;
}

void Canvas::clear(COLORREF colour) {
    context_->Clear(colour_of(colour, 1.0F));
}

void Canvas::clear_through() {
    context_->Clear(D2D1_COLOR_F{0, 0, 0, 0});
}

void Canvas::fill(const RECT& r, COLORREF colour, float alpha) {
    brush_->SetColor(colour_of(colour, alpha));
    context_->FillRectangle(rect_of(r), brush_.get());
}

void Canvas::round(const RECT& r, float radius, COLORREF colour, float alpha, const COLORREF* border) {
    const float most = static_cast<float>(std::min(r.right - r.left, r.bottom - r.top)) / 2.0F;
    const float corner = std::clamp(radius, 0.0F, std::max(most, 0.0F));
    brush_->SetColor(colour_of(colour, alpha));
    context_->FillRoundedRectangle(D2D1_ROUNDED_RECT{rect_of(r), corner, corner}, brush_.get());
    if (border != nullptr) {
        D2D1_RECT_F line = rect_of(r); // a line one pixel wide lies in the middle of its pixels
        line.left += 0.5F;
        line.top += 0.5F;
        line.right -= 0.5F;
        line.bottom -= 0.5F;
        brush_->SetColor(colour_of(*border, alpha));
        context_->DrawRoundedRectangle(D2D1_ROUNDED_RECT{line, std::max(corner - 0.5F, 0.0F), std::max(corner - 0.5F, 0.0F)}, brush_.get(), 1.0F);
    }
}

namespace {

wil::com_ptr_nothrow<IDWriteTextLayout> one_line(Core& c, std::wstring_view text, float w, float h, const Font& font, UINT format) {
    wil::com_ptr_nothrow<IDWriteTextLayout> layout;
    IDWriteTextFormat* base = format_of(c, font, false);
    if (base == nullptr || FAILED(c.write->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), base, std::max(w, 1.0F), std::max(h, 1.0F), &layout))) {
        return nullptr;
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    layout->SetTextAlignment((format & DT_CENTER) != 0 ? DWRITE_TEXT_ALIGNMENT_CENTER : (format & DT_RIGHT) != 0 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    if ((format & DT_END_ELLIPSIS) == 0) {
        const DWRITE_TRIMMING none = {DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0};
        layout->SetTrimming(&none, nullptr);
    }
    return layout;
}

} // namespace

void Canvas::line(std::wstring_view text, const RECT& r, const Font& font, COLORREF colour, UINT format) {
    Core* c = core();
    if (c == nullptr || text.empty() || r.right <= r.left || r.bottom <= r.top) {
        return;
    }
    const auto layout = one_line(*c, text, static_cast<float>(r.right - r.left), static_cast<float>(r.bottom - r.top), font, format);
    if (!layout) {
        return;
    }
    brush_->SetColor(colour_of(colour, 1.0F));
    // not clipped: a glyph of an icon font may be a little taller than the box it is centred in
    context_->DrawTextLayout({static_cast<float>(r.left), static_cast<float>(r.top)}, layout.get(), brush_.get(),
        (format & DT_END_ELLIPSIS) != 0 ? D2D1_DRAW_TEXT_OPTIONS_CLIP : D2D1_DRAW_TEXT_OPTIONS_NONE);
}

float Canvas::width(std::wstring_view text, const Font& font) {
    Core* c = core();
    if (c == nullptr || text.empty()) {
        return 0;
    }
    const auto layout = one_line(*c, text, 100000.0F, 1000.0F, font, 0);
    DWRITE_TEXT_METRICS measured = {};
    return layout && SUCCEEDED(layout->GetMetrics(&measured)) ? measured.widthIncludingTrailingWhitespace : 0.0F;
}

void Canvas::icon(HICON icon, const RECT& to) {
    if (icon == nullptr) {
        return;
    }
    auto found = icons_.find(icon);
    if (found == icons_.end()) {
        if (icons_.size() > 512) {
            icons_.clear(); // a program that never forgets must not grow without end
        }
        found = icons_.emplace(icon, from_icon(icon)).first;
    }
    draw(found->second, to);
}

void Canvas::forget_icons() {
    icons_.clear();
}

void Canvas::clip(const RECT& r) {
    context_->PushAxisAlignedClip(rect_of(r), D2D1_ANTIALIAS_MODE_ALIASED);
}

void Canvas::unclip() {
    context_->PopAxisAlignedClip();
}

void Canvas::draw(const Picture& picture, const RECT& to, const RECT* from, float alpha) {
    if (!picture) {
        return;
    }
    const D2D1_RECT_F target = rect_of(to);
    if (from != nullptr) {
        const D2D1_RECT_F part = rect_of(*from);
        context_->DrawBitmap(picture.get(), &target, alpha, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, &part);
    } else {
        context_->DrawBitmap(picture.get(), &target, alpha, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr);
    }
}

void Canvas::text(std::wstring_view text, const RECT& r, const Font& font, COLORREF colour, bool centred) {
    Core* c = core();
    IDWriteTextFormat* format = c != nullptr ? format_of(*c, font, centred) : nullptr;
    if (format == nullptr || text.empty() || r.right <= r.left || r.bottom <= r.top) {
        return;
    }
    wil::com_ptr_nothrow<IDWriteTextLayout> layout;
    if (FAILED(c->write->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, static_cast<float>(r.right - r.left), static_cast<float>(r.bottom - r.top), &layout))) {
        return;
    }
    brush_->SetColor(colour_of(colour, 1.0F));
    context_->DrawTextLayout({static_cast<float>(r.left), static_cast<float>(r.top)}, layout.get(), brush_.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

bool Canvas::begin_layer() {
    if (!drawing_) {
        return false;
    }
    if (!layer_) {
        const D2D1_BITMAP_PROPERTIES1 kind = picture_kind(false, D2D1_BITMAP_OPTIONS_TARGET);
        if (FAILED(context_->CreateBitmap({static_cast<UINT32>(size_.cx), static_cast<UINT32>(size_.cy)}, nullptr, 0, &kind, &layer_))) {
            return false;
        }
    }
    context_->SetTarget(layer_.get());
    context_->Clear(D2D1_COLOR_F{0, 0, 0, 0});
    return true;
}

void Canvas::end_layer() {
    context_->SetTarget(back_.get());
}

bool Canvas::has_layer() const noexcept {
    return layer_ != nullptr;
}

void Canvas::draw_layer() {
    if (layer_) {
        context_->DrawBitmap(layer_.get(), nullptr, 1.0F, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr);
    }
}

} // namespace wincpp::ui::gpu
