#include "image.h"

#include <algorithm>
#include <climits>
#include <string>

#include <windows.h>
#include <objbase.h>
#include <propidl.h>
#include <wincodec.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/utf16.h>

namespace wincpp::photo {

namespace {

constexpr std::wstring_view kExtensions[] = {L".jpg", L".jpeg", L".jfif", L".png", L".bmp", L".gif", L".tif", L".tiff", L".webp", L".heic", L".avif"};

Error failed(HRESULT hr) {
    if (std::wstring why = system_text(static_cast<unsigned long>(hr)); !why.empty()) {
        return Error{std::move(why)};
    }
    wchar_t code[16] = {};
    swprintf_s(code, L"0x%08X", static_cast<unsigned>(hr));
    return Error{code};
}

wil::com_ptr_nothrow<IWICImagingFactory> factory() {
    wil::com_ptr_nothrow<IWICImagingFactory> f;
    (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f;
}

/// Whether w x h BGRA pixels fit the 32-bit sizes WIC and GDI take.
bool fits(UINT w, UINT h) noexcept {
    return w > 0 && h > 0 && w <= INT_MAX / 4 && static_cast<std::uint64_t>(w) * h * 4 <= INT_MAX;
}

} // namespace

bool is_picture(const std::filesystem::path& file) {
    const std::wstring extension = file.extension().native();
    return std::any_of(std::begin(kExtensions), std::end(kExtensions), [&](std::wstring_view known) { return iequals(extension, known); });
}

int exif_transform(unsigned orientation) noexcept {
    switch (orientation) {
    case 2: return WICBitmapTransformFlipHorizontal;
    case 3: return WICBitmapTransformRotate180;
    case 4: return WICBitmapTransformFlipVertical;
    case 5: return WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal; // transpose
    case 6: return WICBitmapTransformRotate90;
    case 7: return WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal; // transverse
    case 8: return WICBitmapTransformRotate270;
    default: return WICBitmapTransformRotate0;
    }
}

ComScope::ComScope(bool single_threaded) : started_(SUCCEEDED(CoInitializeEx(nullptr, single_threaded ? COINIT_APARTMENTTHREADED : COINIT_MULTITHREADED))) {}

ComScope::~ComScope() {
    if (started_) {
        CoUninitialize();
    }
}

Result<Image> decode(const std::filesystem::path& file, std::array<std::uint8_t, 3> background) {
    const auto wic = factory();
    if (!wic) {
        return failed(E_NOINTERFACE);
    }
    wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
    HRESULT hr = wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) {
        return failed(hr);
    }
    wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
    if (FAILED(hr = decoder->GetFrame(0, &frame))) {
        return failed(hr);
    }
    unsigned orientation = 1;
    wil::com_ptr_nothrow<IWICMetadataQueryReader> metadata;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&metadata))) {
        wil::unique_prop_variant value;
        if (SUCCEEDED(metadata->GetMetadataByName(L"/app1/ifd/{ushort=274}", &value)) && value.vt == VT_UI2) {
            orientation = value.uiVal;
        }
    }
    wil::com_ptr_nothrow<IWICFormatConverter> converter;
    if (FAILED(hr = wic->CreateFormatConverter(&converter)) ||
        FAILED(hr = converter->Initialize(frame.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return failed(hr);
    }
    wil::com_ptr_nothrow<IWICBitmapSource> source = converter;
    if (const int transform = exif_transform(orientation); transform != WICBitmapTransformRotate0) {
        wil::com_ptr_nothrow<IWICBitmapFlipRotator> rotator;
        if (FAILED(hr = wic->CreateBitmapFlipRotator(&rotator)) || FAILED(hr = rotator->Initialize(source.get(), static_cast<WICBitmapTransformOptions>(transform)))) {
            return failed(hr);
        }
        source = rotator;
    }
    UINT w = 0, h = 0;
    if (FAILED(hr = source->GetSize(&w, &h))) {
        return failed(hr);
    }
    if (!fits(w, h)) {
        return failed(E_OUTOFMEMORY);
    }
    Image image{static_cast<int>(w), static_cast<int>(h), {}};
    image.bgra.resize(static_cast<std::size_t>(w) * h * 4);
    if (FAILED(hr = source->CopyPixels(nullptr, w * 4, static_cast<UINT>(image.bgra.size()), image.bgra.data()))) {
        return failed(hr);
    }
    for (std::size_t i = 0; i < image.bgra.size(); i += 4) {
        std::uint8_t* p = image.bgra.data() + i;
        const unsigned rest = 255u - p[3]; // premultiplied: result = colour + background * (1 - alpha)
        for (std::size_t c = 0; c < 3; ++c) {
            p[c] = static_cast<std::uint8_t>(std::min(255u, p[c] + background[c] * rest / 255u));
        }
        p[3] = 255;
    }
    return image;
}

std::optional<std::vector<std::uint8_t>> scaled(const Image& image, int w, int h) {
    if (image.w <= 0 || image.h <= 0 || w <= 0 || h <= 0 || !fits(static_cast<UINT>(w), static_cast<UINT>(h)) ||
        image.bgra.size() != static_cast<std::size_t>(image.w) * static_cast<std::size_t>(image.h) * 4) {
        return std::nullopt;
    }
    const auto wic = factory();
    if (!wic) {
        return std::nullopt;
    }
    wil::com_ptr_nothrow<IWICBitmap> bitmap;
    // WIC only reads from the buffer, but its signature is not const
    if (FAILED(wic->CreateBitmapFromMemory(static_cast<UINT>(image.w), static_cast<UINT>(image.h), GUID_WICPixelFormat32bppBGRA, static_cast<UINT>(image.w) * 4,
                                           static_cast<UINT>(image.bgra.size()), const_cast<BYTE*>(image.bgra.data()), &bitmap))) {
        return std::nullopt;
    }
    wil::com_ptr_nothrow<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(&scaler))) {
        return std::nullopt;
    }
    if (FAILED(scaler->Initialize(bitmap.get(), static_cast<UINT>(w), static_cast<UINT>(h), WICBitmapInterpolationModeHighQualityCubic)) &&
        FAILED(scaler->Initialize(bitmap.get(), static_cast<UINT>(w), static_cast<UINT>(h), WICBitmapInterpolationModeFant))) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    if (FAILED(scaler->CopyPixels(nullptr, static_cast<UINT>(w) * 4, static_cast<UINT>(out.size()), out.data()))) {
        return std::nullopt;
    }
    return out;
}

Image turned(const Image& image, bool clockwise) {
    const std::size_t w = static_cast<std::size_t>(std::max(image.w, 0)), h = static_cast<std::size_t>(std::max(image.h, 0));
    Image out{image.h, image.w, std::vector<std::uint8_t>(image.bgra.size())};
    if (image.bgra.size() != w * h * 4) {
        return out;
    }
    for (std::size_t y = 0; y < h; ++y) {
        for (std::size_t x = 0; x < w; ++x) {
            // the new picture is h wide and w tall
            const std::size_t nx = clockwise ? h - 1 - y : y, ny = clockwise ? x : w - 1 - x;
            std::copy_n(image.bgra.data() + (y * w + x) * 4, 4, out.bgra.data() + (ny * h + nx) * 4);
        }
    }
    return out;
}

std::span<const std::uint8_t> ScaledCache::get(unsigned shot, int w, int h) const noexcept {
    if (valid_ && shot_ == shot && w_ == w && h_ == h) {
        return pixels_;
    }
    return {};
}

void ScaledCache::set(unsigned shot, int w, int h, std::vector<std::uint8_t> pixels) {
    valid_ = true;
    shot_ = shot;
    w_ = w;
    h_ = h;
    pixels_ = std::move(pixels);
}

void ScaledCache::clear() noexcept {
    valid_ = false;
    pixels_ = {};
}

} // namespace wincpp::photo
