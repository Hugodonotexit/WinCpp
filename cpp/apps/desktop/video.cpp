#include "video.h"

#include <algorithm>
#include <cstring>

#include <d3d11.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propidl.h>

#include <wil/com.h>

#include <wincpp/livewall.h>

namespace wincpp::desktop {

namespace {

constexpr DWORD kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

struct Format {
    int w = 0, h = 0;
    LONG stride = 0; // bytes from one row to the next; below zero: the bottom row comes first
};

Format format_of(IMFSourceReader* reader) {
    Format out;
    wil::com_ptr_nothrow<IMFMediaType> type;
    UINT32 w = 0, h = 0;
    if (FAILED(reader->GetCurrentMediaType(kStream, &type)) || FAILED(MFGetAttributeSize(type.get(), MF_MT_FRAME_SIZE, &w, &h))) {
        return out;
    }
    out.w = static_cast<int>(w);
    out.h = static_cast<int>(h);
    UINT32 stride = 0;
    if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride))) {
        out.stride = static_cast<LONG>(stride);
    } else if (FAILED(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, w, &out.stride))) {
        out.stride = static_cast<LONG>(w) * 4;
    }
    return out;
}

/// Asks for 32-bit pictures, scaled to cover the screen when the decoder can do that.
bool choose_output(IMFSourceReader* reader, int width, int height) {
    wil::com_ptr_nothrow<IMFMediaType> native;
    UINT32 w = 0, h = 0;
    if (SUCCEEDED(reader->GetNativeMediaType(kStream, 0, &native))) {
        (void)MFGetAttributeSize(native.get(), MF_MT_FRAME_SIZE, &w, &h);
    }
    const livewall::Box size = livewall::decode_size(static_cast<int>(w), static_cast<int>(h), width, height);
    // 32 bits with an alpha byte first: that is the kind every drawing on the card takes; the same bytes without
    // the alpha's meaning otherwise
    for (const GUID& kind : {MFVideoFormat_ARGB32, MFVideoFormat_RGB32}) {
        for (const bool scaled : {true, false}) {
            wil::com_ptr_nothrow<IMFMediaType> wanted;
            if (FAILED(MFCreateMediaType(&wanted)) || FAILED(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) || FAILED(wanted->SetGUID(MF_MT_SUBTYPE, kind))) {
                return false;
            }
            if (scaled) {
                if (size.w <= 0 || FAILED(MFSetAttributeSize(wanted.get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(size.w), static_cast<UINT32>(size.h)))) {
                    continue;
                }
            }
            if (SUCCEEDED(reader->SetCurrentMediaType(kStream, nullptr, wanted.get()))) {
                return true;
            }
        }
    }
    return false;
}

/// A graphics device for the decoder: with it the frames are decoded and scaled by the graphics card. Nothing
/// when there is no such card; the processor does it all then. A device of its own, not the window's: Media
/// Foundation uses it from its threads, and the window's drawing must not meet that.
wil::com_ptr_nothrow<IMFDXGIDeviceManager> graphics(wil::com_ptr_nothrow<ID3D11Device>& device) {
    constexpr UINT kFlags = D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, kFlags, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr))) {
        return {};
    }
    if (const auto shared = device.try_query<ID3D10Multithread>()) {
        shared->SetMultithreadProtected(TRUE); // the decoder uses the device from threads of its own
    }
    UINT token = 0;
    wil::com_ptr_nothrow<IMFDXGIDeviceManager> manager;
    if (FAILED(MFCreateDXGIDeviceManager(&token, &manager)) || FAILED(manager->ResetDevice(device.get(), token))) {
        return {};
    }
    return manager;
}

} // namespace

Video::Video(std::wstring file, int speed, int width, int height, HWND window, UINT message)
    : file_(std::move(file)), speed_(speed), width_(width), height_(height), window_(window), message_(message) {
    if (!wake_.try_create(wil::EventOptions::None, nullptr)) {
        failed_ = true;
        return;
    }
    thread_ = std::thread([this] { work(); });
}

Video::~Video() {
    stop_ = true;
    if (wake_) {
        wake_.SetEvent();
    }
    if (thread_.joinable()) {
        thread_.join();
    }
}

void Video::pause(bool on) {
    if (paused_.exchange(on) != on && wake_) {
        wake_.SetEvent();
    }
}

HANDLE Video::shared(int& width, int& height) {
    announced_ = false;
    const std::lock_guard lock(lock_);
    width = frame_w_;
    height = frame_h_;
    return shared_;
}

bool Video::frame(const std::function<void(const std::uint8_t*, int, int)>& use) {
    announced_ = false;
    const std::lock_guard lock(lock_);
    if (shared_ != nullptr || pixels_.empty() || frame_w_ <= 0 || frame_h_ <= 0) {
        return false;
    }
    use(pixels_.data(), frame_w_, frame_h_);
    return true;
}

bool Video::wait(DWORD ms) {
    WaitForSingleObject(wake_.get(), ms);
    return !stop_;
}

void Video::work() {
    const auto fail = wil::scope_exit([this] { failed_ = !stop_; });
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        return;
    }
    const auto com = wil::scope_exit([] { CoUninitialize(); });
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        return;
    }
    const auto media = wil::scope_exit([] { MFShutdown(); });

    wil::com_ptr_nothrow<IMFAttributes> options;
    wil::com_ptr_nothrow<IMFSourceReader> reader;
    wil::com_ptr_nothrow<ID3D11Device> device;
    wil::com_ptr_nothrow<ID3D11DeviceContext> device_context;
    const wil::com_ptr_nothrow<IMFDXGIDeviceManager> card = graphics(device);
    if (card) {
        device->GetImmediateContext(&device_context);
    }
    wil::com_ptr_nothrow<ID3D11Texture2D> kept; // the texture the window reads; its lock keeps the two apart
    wil::com_ptr_nothrow<IDXGIKeyedMutex> kept_lock;
    D3D11_TEXTURE2D_DESC kept_kind = {};
    if (FAILED(MFCreateAttributes(&options, 3)) || FAILED(options->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE))
        || FAILED(options->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE))) {
        return;
    }
    if (card) {
        (void)options->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, card.get());
    }
    if (FAILED(MFCreateSourceReaderFromURL(file_.c_str(), options.get(), &reader))) {
        return;
    }
    (void)reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (FAILED(reader->SetStreamSelection(kStream, TRUE)) || !choose_output(reader.get(), width_, height_)) {
        return;
    }
    Format format = format_of(reader.get());

    ULONGLONG began = GetTickCount64(); // when the frame of time 0 of this round was due
    std::int64_t shown = 0;
    int frames_this_round = 0;
    bool rebase = true;
    while (!stop_) {
        if (paused_) {
            wait(INFINITE);
            rebase = true; // the clock stood still with the picture
            continue;
        }
        DWORD flags = 0;
        LONGLONG at = 0;
        wil::com_ptr_nothrow<IMFSample> sample;
        if (FAILED(reader->ReadSample(kStream, 0, nullptr, &flags, &at, &sample))) {
            return;
        }
        if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0) {
            format = format_of(reader.get());
        }
        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
            PROPVARIANT start;
            PropVariantInit(&start);
            start.vt = VT_I8;
            start.hVal.QuadPart = 0;
            // a file that gives no picture in a whole round would spin here for ever
            if (frames_this_round == 0 || FAILED(reader->SetCurrentPosition(GUID_NULL, start))) {
                return;
            }
            frames_this_round = 0;
            shown = 0;
            rebase = true;
            continue;
        }
        if (!sample || format.w <= 0 || format.h <= 0) {
            continue;
        }
        ++frames_this_round;
        const auto due = static_cast<ULONGLONG>(livewall::due_after(at, speed_) / 10'000); // ms into the round
        ULONGLONG now = GetTickCount64();
        if (rebase || now > began + due + 500) { // after a start, a pause or a stall: this frame is due now
            began = now - std::min(now, due);
            rebase = false;
        }
        if (began + due > now && !wait(static_cast<DWORD>(std::min<ULONGLONG>(began + due - now, 1000)))) {
            return;
        }
        if (paused_ || !livewall::frame_due(at, shown) || announced_) {
            continue; // thinned out, or the window has not taken the last one yet: this one is dropped
        }
        if (card && !memory_only_) {
            // the frame is a texture on the card: one copy there, and the window draws it from there
            wil::com_ptr_nothrow<IMFMediaBuffer> first;
            wil::com_ptr_nothrow<ID3D11Texture2D> texture;
            UINT part = 0;
            const auto on_card = SUCCEEDED(sample->GetBufferByIndex(0, &first)) ? first.try_query<IMFDXGIBuffer>() : nullptr;
            if (on_card && SUCCEEDED(on_card->GetResource(IID_PPV_ARGS(&texture))) && SUCCEEDED(on_card->GetSubresourceIndex(&part))) {
                D3D11_TEXTURE2D_DESC kind = {};
                texture->GetDesc(&kind);
                if (!kept || kind.Width != kept_kind.Width || kind.Height != kept_kind.Height || kind.Format != kept_kind.Format) {
                    kept.reset();
                    kept_lock.reset();
                    kept_kind = kind;
                    kept_kind.MipLevels = kept_kind.ArraySize = 1;
                    kept_kind.SampleDesc = {1, 0};
                    kept_kind.Usage = D3D11_USAGE_DEFAULT;
                    kept_kind.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                    kept_kind.CPUAccessFlags = 0;
                    kept_kind.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
                    HANDLE handle = nullptr;
                    wil::com_ptr_nothrow<IDXGIResource> resource;
                    if (SUCCEEDED(device->CreateTexture2D(&kept_kind, nullptr, &kept)) && (resource = kept.try_query<IDXGIResource>()) && SUCCEEDED(resource->GetSharedHandle(&handle))
                        && (kept_lock = kept.try_query<IDXGIKeyedMutex>())) {
                        const std::lock_guard lock(lock_);
                        shared_ = handle;
                        frame_w_ = static_cast<int>(kind.Width);
                        frame_h_ = static_cast<int>(kind.Height);
                    } else {
                        kept.reset();
                        kept_lock.reset();
                    }
                }
                if (kept && kept_lock->AcquireSync(0, 100) == S_OK) {
                    device_context->CopySubresourceRegion(kept.get(), 0, 0, 0, 0, texture.get(), part, nullptr);
                    device_context->Flush();
                    (void)kept_lock->ReleaseSync(0);
                    shown = at;
                    if (!announced_.exchange(true) && !PostMessageW(window_, message_, 0, 0)) {
                        announced_ = false;
                    }
                    continue;
                }
            }
            memory_only_ = true; // this card's frames cannot be shared: through memory from here on
        }
        if (kept) {
            const std::lock_guard lock(lock_);
            shared_ = nullptr;
            kept.reset();
            kept_lock.reset();
        }
        wil::com_ptr_nothrow<IMFMediaBuffer> buffer;
        BYTE* data = nullptr;
        DWORD length = 0;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&data, nullptr, &length))) {
            continue;
        }
        const std::size_t row = static_cast<std::size_t>(format.w) * 4;
        const std::size_t step = static_cast<std::size_t>(format.stride < 0 ? -format.stride : format.stride);
        const std::size_t rows = static_cast<std::size_t>(format.h);
        if (step >= row && length >= step * (rows - 1) + row) {
            const std::lock_guard lock(lock_);
            pixels_.resize(row * rows);
            frame_w_ = format.w;
            frame_h_ = format.h;
            for (std::size_t y = 0; y < rows; ++y) {
                // the buffer begins with the top row, or with the bottom one when the stride is negative
                const std::size_t from = format.stride < 0 ? rows - 1 - y : y;
                std::memcpy(pixels_.data() + y * row, data + from * step, row);
            }
            shown = at;
        }
        (void)buffer->Unlock();
        if (!announced_.exchange(true) && !PostMessageW(window_, message_, 0, 0)) {
            announced_ = false;
        }
    }
}

} // namespace wincpp::desktop
