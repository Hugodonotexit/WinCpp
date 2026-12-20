// wincpp-snip: a picture of part of the screen. The screens are frozen and dimmed; drag over the part to keep (Enter
// takes the whole screen under the pointer, Esc or the right button leaves). The picture goes to the clipboard and
// into the Screenshots folder as a PNG file. `--full` takes the pointer's screen at once, `--to <file>` writes
// that file and leaves the clipboard and the Screenshots folder alone.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <windows.h>
#include <windowsx.h>

#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/text.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

#include "snipcore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace sn = wincpp::snip;

namespace {

constexpr wchar_t kClass[] = L"WinCppSnip";

struct {
    HWND main = nullptr;
    sn::Box all;    // the screens together, in screen coordinates; the window lies on it, so a client point is a point of the picture
    wil::unique_hbitmap bright, dim; // the frozen screens, and the same at half the light
    wil::unique_hdc bright_dc, dim_dc, measure;
    std::uint32_t* bright_bits = nullptr;
    std::uint32_t* dim_bits = nullptr;
    bool dragging = false;
    bool was_active = false;
    sn::Point from;
    sn::Box chosen; // in the picture
    sn::Box hint;   // the screen the hint is written on, in the picture
    bool stay = false; // --stay: for a look; a made-up picture in a small window that takes no keyboard and writes nothing
    std::filesystem::path to; // --to
    wil::unique_hfont font;
} g;

[[nodiscard]] RECT rect_of(sn::Box b) noexcept {
    return {b.left, b.top, b.right, b.bottom};
}
[[nodiscard]] sn::Box whole() noexcept {
    return {0, 0, g.all.width(), g.all.height()};
}

/// The screen a box of the picture lies on most, in the picture.
[[nodiscard]] sn::Box screen_of(sn::Box box) noexcept {
    if (g.stay) {
        return whole();
    }
    const RECT on_screen{box.left + g.all.left, box.top + g.all.top, box.right + g.all.left, box.bottom + g.all.top};
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(MonitorFromRect(&on_screen, MONITOR_DEFAULTTONEAREST), &info) == 0) {
        return whole();
    }
    return {info.rcMonitor.left - g.all.left, info.rcMonitor.top - g.all.top, info.rcMonitor.right - g.all.left, info.rcMonitor.bottom - g.all.top};
}
[[nodiscard]] sn::Box pointer_screen() noexcept {
    POINT at{};
    GetCursorPos(&at);
    return screen_of({at.x - g.all.left, at.y - g.all.top, at.x - g.all.left + 1, at.y - g.all.top + 1});
}

// ---- the picture ----

[[nodiscard]] std::uint32_t* make_picture(wil::unique_hbitmap& bitmap, wil::unique_hdc& dc) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = g.all.width();
    info.bmiHeader.biHeight = -g.all.height(); // rows from the top
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    bitmap.reset(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
    dc.reset(CreateCompatibleDC(nullptr));
    if (!bitmap || !dc) {
        return nullptr;
    }
    SelectObject(dc.get(), bitmap.get()); // for as long as the program runs
    return static_cast<std::uint32_t*>(bits);
}

/// Freezes the screens: one copy as they are, one dimmed.
[[nodiscard]] bool take_screens() {
    g.bright_bits = make_picture(g.bright, g.bright_dc);
    g.dim_bits = make_picture(g.dim, g.dim_dc);
    if (g.bright_bits == nullptr || g.dim_bits == nullptr) {
        return false;
    }
    const int width = g.all.width(), height = g.all.height();
    const std::size_t count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (g.stay) {
        for (int y = 0; y < height; ++y) { // a made-up picture: nothing of the user's screen is shown in a look
            for (int x = 0; x < width; ++x) {
                const bool line = x % 40 == 0 || y % 40 == 0;
                g.bright_bits[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] =
                    line ? 0x00D0D8E8U : (static_cast<std::uint32_t>(60 + x * 120 / width) << 16) | (static_cast<std::uint32_t>(90 + y * 90 / height) << 8) | 170U;
            }
        }
    } else {
        const wil::unique_hdc_window screen = wil::GetDC(nullptr);
        if (!screen || BitBlt(g.bright_dc.get(), 0, 0, width, height, screen.get(), g.all.left, g.all.top, SRCCOPY | CAPTUREBLT) == 0) {
            return false;
        }
        GdiFlush();
    }
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t pixel = g.bright_bits[i] | 0xFF000000U; // opaque: some programs read the fourth byte of a pasted picture
        g.bright_bits[i] = pixel;
        g.dim_bits[i] = ((pixel >> 1) & 0x007F7F7FU) | 0xFF000000U;
    }
    return true;
}

/// The chosen part as a clipboard picture: a header, then the rows from the bottom.
[[nodiscard]] bool to_clipboard(sn::Box box) {
    const std::size_t width = static_cast<std::size_t>(box.width()), height = static_cast<std::size_t>(box.height());
    const std::size_t bytes = sizeof(BITMAPINFOHEADER) + width * height * 4;
    wil::unique_hglobal memory(GlobalAlloc(GMEM_MOVEABLE, bytes));
    if (!memory) {
        return false;
    }
    {
        const wil::unique_hglobal_locked lock(memory.get());
        auto* out = static_cast<std::uint8_t*>(lock.get());
        if (out == nullptr) {
            return false;
        }
        BITMAPINFOHEADER header{};
        header.biSize = sizeof(header);
        header.biWidth = box.width();
        header.biHeight = box.height();
        header.biPlanes = 1;
        header.biBitCount = 32;
        header.biCompression = BI_RGB;
        std::memcpy(out, &header, sizeof(header));
        out += sizeof(header);
        const std::size_t stride = static_cast<std::size_t>(g.all.width());
        for (std::size_t row = 0; row < height; ++row) {
            const std::size_t y = static_cast<std::size_t>(box.bottom) - 1 - row;
            std::memcpy(out + row * width * 4, g.bright_bits + y * stride + static_cast<std::size_t>(box.left), width * 4);
        }
    }
    if (!OpenClipboard(g.main)) {
        return false;
    }
    const auto close = wil::scope_exit([] { CloseClipboard(); });
    EmptyClipboard();
    if (SetClipboardData(CF_DIB, memory.get()) == nullptr) {
        return false;
    }
    memory.release(); // the clipboard's from here
    return true;
}

/// The chosen part as a PNG file.
[[nodiscard]] HRESULT to_file(sn::Box box, const std::filesystem::path& file) {
    const UINT width = static_cast<UINT>(box.width()), height = static_cast<UINT>(box.height());
    const UINT stride = (width * 3 + 3) & ~3U;
    std::vector<std::uint8_t> rows(static_cast<std::size_t>(stride) * height); // without the fourth byte: a screen has no see-through parts
    const std::size_t picture_stride = static_cast<std::size_t>(g.all.width());
    for (UINT y = 0; y < height; ++y) {
        const std::uint32_t* in = g.bright_bits + (static_cast<std::size_t>(box.top) + y) * picture_stride + static_cast<std::size_t>(box.left);
        std::uint8_t* out = rows.data() + static_cast<std::size_t>(y) * stride;
        for (UINT x = 0; x < width; ++x) {
            out[x * 3] = static_cast<std::uint8_t>(in[x]);
            out[x * 3 + 1] = static_cast<std::uint8_t>(in[x] >> 8);
            out[x * 3 + 2] = static_cast<std::uint8_t>(in[x] >> 16);
        }
    }
    wil::com_ptr_nothrow<IWICImagingFactory> factory;
    RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    wil::com_ptr_nothrow<IWICStream> stream;
    RETURN_IF_FAILED(factory->CreateStream(&stream));
    RETURN_IF_FAILED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE));
    wil::com_ptr_nothrow<IWICBitmapEncoder> encoder;
    RETURN_IF_FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
    RETURN_IF_FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
    wil::com_ptr_nothrow<IWICBitmapFrameEncode> frame;
    RETURN_IF_FAILED(encoder->CreateNewFrame(&frame, nullptr));
    RETURN_IF_FAILED(frame->Initialize(nullptr));
    RETURN_IF_FAILED(frame->SetSize(width, height));
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    RETURN_IF_FAILED(frame->SetPixelFormat(&format));
    if (format != GUID_WICPixelFormat24bppBGR) {
        return E_FAIL; // it would read our rows as something else
    }
    RETURN_IF_FAILED(frame->WritePixels(height, stride, static_cast<UINT>(rows.size()), rows.data()));
    RETURN_IF_FAILED(frame->Commit());
    RETURN_IF_FAILED(encoder->Commit());
    return S_OK;
}

/// Pictures\Screenshots, made when it is not there; empty when Windows names no such folder.
[[nodiscard]] std::filesystem::path screenshots_folder() {
    std::filesystem::path folder;
    wil::unique_cotaskmem_string known;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Screenshots, KF_FLAG_CREATE, nullptr, &known))) {
        folder = known.get();
    } else if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, KF_FLAG_CREATE, nullptr, &known))) {
        folder = std::filesystem::path(known.get()) / L"Screenshots";
    } else {
        return {};
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    return folder;
}

/// A name for now that no file has yet.
[[nodiscard]] std::filesystem::path new_file(const std::filesystem::path& folder) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const sn::Moment when{now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond};
    for (unsigned again = 0;; ++again) {
        std::filesystem::path file = folder / sn::file_name(t(Text::snip_title), when, again);
        std::error_code ec;
        if (again >= 1000 || !std::filesystem::exists(file, ec)) {
            return file;
        }
    }
}

/// Our notification card for the new file, when that program is installed beside this one.
void tell(const std::filesystem::path& file) {
    wchar_t self[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, self, MAX_PATH) == 0) {
        return;
    }
    const std::filesystem::path here = std::filesystem::path(self).parent_path();
    std::error_code ec;
    std::filesystem::path notify = here.parent_path() / L"notify" / L"wincpp-notify.exe";
    if (!std::filesystem::exists(notify, ec)) {
        notify = here / L"wincpp-notify.exe"; // as the build lays them out
        if (!std::filesystem::exists(notify, ec)) {
            return;
        }
    }
    const std::wstring arguments = L"\"" + std::wstring(t(Text::snip_title)) + L"\" \"" + file.filename().wstring() + L"\" --open \"" + file.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", notify.c_str(), arguments.c_str(), nullptr, SW_SHOWNORMAL);
}

/// The picture is chosen: out with it, and the program is done.
void finish(sn::Box box) {
    if (g.stay || !sn::worth_taking(box, 1)) {
        DestroyWindow(g.main);
        return;
    }
    ShowWindow(g.main, SW_HIDE);
    const bool named = !g.to.empty();
    if (!named) {
        (void)to_clipboard(box); // a clipboard another program holds does not stop the file
    }
    const std::filesystem::path folder = named ? std::filesystem::path() : screenshots_folder();
    if (named || !folder.empty()) {
        const std::filesystem::path file = named ? g.to : new_file(folder);
        if (FAILED(to_file(box, file))) {
            info(nullptr, tf<Text::snip_failed>(file.wstring()));
        } else if (!named) {
            tell(file);
        }
    }
    DestroyWindow(g.main);
}

// ---- the window ----

[[nodiscard]] SIZE label_size(const std::wstring& text) {
    SIZE size{};
    const auto font = wil::SelectObject(g.measure.get(), g.font.get());
    GetTextExtentPoint32W(g.measure.get(), text.c_str(), static_cast<int>(text.size()), &size);
    return {size.cx + px(16), size.cy + px(8)};
}
[[nodiscard]] sn::Box label_box(sn::Box chosen) {
    const SIZE size = label_size(sn::size_text(chosen));
    const sn::Point at = sn::label_spot(chosen, screen_of(chosen), size.cx, size.cy, px(6));
    return {at.x, at.y, at.x + size.cx, at.y + size.cy};
}
/// All that is drawn for a selection: the picture, its frame and the label.
[[nodiscard]] sn::Box drawn_for(sn::Box chosen) {
    if (chosen.width() <= 0 || chosen.height() <= 0) {
        return {};
    }
    const int edge = px(2);
    return sn::around({chosen.left - edge, chosen.top - edge, chosen.right + edge, chosen.bottom + edge}, label_box(chosen));
}

void choose(sn::Box chosen) {
    const sn::Box changed = sn::around(drawn_for(g.chosen), drawn_for(chosen));
    g.chosen = chosen;
    const RECT r = rect_of(changed);
    InvalidateRect(g.main, &r, FALSE);
}

void draw(HDC dc, const RECT& part) {
    const Palette& p = palette();
    BitBlt(dc, part.left, part.top, part.right - part.left, part.bottom - part.top, g.dim_dc.get(), part.left, part.top, SRCCOPY);
    const auto font = wil::SelectObject(dc, g.font.get());
    SetBkMode(dc, TRANSPARENT);
    if (g.chosen.width() > 0 && g.chosen.height() > 0) {
        const RECT chosen = rect_of(g.chosen);
        RECT bright{};
        if (IntersectRect(&bright, &chosen, &part) != 0) {
            BitBlt(dc, bright.left, bright.top, bright.right - bright.left, bright.bottom - bright.top, g.bright_dc.get(), bright.left, bright.top, SRCCOPY);
        }
        const wil::unique_hbrush accent(CreateSolidBrush(p.accent));
        RECT frame = chosen;
        for (int i = 0; i < px(2); ++i) {
            InflateRect(&frame, 1, 1);
            FrameRect(dc, &frame, accent.get());
        }
        const sn::Box at = label_box(g.chosen);
        round_rect(dc, rect_of(at), px(8), p.bg, p.line);
        label(dc, sn::size_text(g.chosen), rect_of(at), p.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (!g.dragging) {
        const std::wstring text(t(Text::snip_hint));
        const SIZE size = label_size(text);
        const int left = g.hint.left + (g.hint.width() - size.cx - px(16)) / 2, top = g.hint.top + px(48);
        const RECT card{left, top, left + size.cx + px(16), top + size.cy + px(12)};
        round_rect(dc, card, px(12), p.bg, p.line);
        label(dc, text, card, p.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

/// Only the part that changed is drawn, through a picture of its own: nothing flickers while the pointer moves.
void paint(HWND h) {
    PAINTSTRUCT ps{};
    const HDC dc = BeginPaint(h, &ps);
    const RECT part = ps.rcPaint;
    const int width = part.right - part.left, height = part.bottom - part.top;
    if (dc != nullptr && width > 0 && height > 0) {
        const wil::unique_hdc memory(CreateCompatibleDC(dc));
        const wil::unique_hbitmap bitmap(CreateCompatibleBitmap(dc, width, height));
        if (memory && bitmap) {
            const auto selected = wil::SelectObject(memory.get(), bitmap.get());
            POINT old{};
            SetViewportOrgEx(memory.get(), -part.left, -part.top, &old);
            draw(memory.get(), part);
            SetViewportOrgEx(memory.get(), old.x, old.y, nullptr);
            BitBlt(dc, part.left, part.top, width, height, memory.get(), 0, 0, SRCCOPY);
        } else {
            draw(dc, part);
        }
    }
    EndPaint(h, &ps);
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT:
        paint(h);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDOWN:
        if (!g.stay) {
            SetCapture(h);
            g.dragging = true;
            g.from = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            g.chosen = {};
            InvalidateRect(h, nullptr, FALSE); // the hint goes
        }
        return 0;
    case WM_MOUSEMOVE:
        if (g.dragging) {
            choose(sn::box_of(g.from, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, whole()));
        }
        return 0;
    case WM_LBUTTONUP:
        if (g.dragging) {
            g.dragging = false;
            ReleaseCapture();
            if (sn::worth_taking(g.chosen, px(4))) {
                finish(g.chosen);
            } else { // a click: nothing chosen yet
                g.chosen = {};
                InvalidateRect(h, nullptr, FALSE);
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (g.dragging) {
            g.dragging = false;
            g.chosen = {};
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_RBUTTONUP:
        if (!g.stay) {
            DestroyWindow(h);
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            DestroyWindow(h);
        } else if (wp == VK_RETURN && !g.dragging) {
            finish(pointer_screen());
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) {
            g.was_active = true;
        } else if (g.was_active && !g.stay && IsWindowVisible(h) != 0) {
            DestroyWindow(h); // another window came up: the frozen picture must not stay over it
        }
        return 0;
    case WM_MOUSEACTIVATE:
        if (g.stay) {
            return MA_NOACTIVATE;
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    apply_configured_language();
    bool full = false, bad = false;
    {
        int count = 0;
        const wil::unique_hlocal_ptr<PWSTR[]> argv(CommandLineToArgvW(GetCommandLineW(), &count));
        for (int i = 1; argv && i < count; ++i) {
            const std::wstring_view word = argv[i];
            if (word == L"--full") {
                full = true;
            } else if (word == L"--stay") {
                g.stay = true;
            } else if (word == L"--to" && i + 1 < count) {
                g.to = argv[++i];
            } else {
                bad = true;
            }
        }
    }
    if (bad || (g.stay && (full || !g.to.empty()))) {
        info(nullptr, t(Text::snip_usage));
        return 2;
    }
    if (FindWindowW(kClass, nullptr) != nullptr) {
        return 0; // one at a time
    }
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED);
    if (g.stay) {
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        g.all = {work.right - px(660), work.bottom - px(420), work.right - px(20), work.bottom - px(20)};
    } else {
        const int left = GetSystemMetrics(SM_XVIRTUALSCREEN), top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        g.all = {left, top, left + GetSystemMetrics(SM_CXVIRTUALSCREEN), top + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    }
    if (g.all.width() <= 0 || g.all.height() <= 0 || !take_screens()) {
        return 1;
    }
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    wc.hIcon = app_icon();
    wc.lpszClassName = kClass;
    if (RegisterClassW(&wc) == 0) {
        return 1;
    }
    g.main = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | (g.stay ? WS_EX_NOACTIVATE : 0), kClass, std::wstring(t(Text::snip_title)).c_str(), WS_POPUP, g.all.left, g.all.top,
        g.all.width(), g.all.height(), nullptr, nullptr, instance, nullptr);
    if (g.main == nullptr) {
        return 1;
    }
    g.font = make_font(font_face(current_style()), 10, FW_SEMIBOLD);
    g.measure.reset(CreateCompatibleDC(nullptr));
    g.hint = pointer_screen();
    if (full) {
        finish(pointer_screen());
    } else if (g.stay) {
        g.chosen = {g.all.width() / 5, g.all.height() / 5, g.all.width() * 3 / 4, g.all.height() * 2 / 3};
        ShowWindow(g.main, SW_SHOWNOACTIVATE);
    } else {
        ShowWindow(g.main, SW_SHOW);
        SetForegroundWindow(g.main);
        SetFocus(g.main);
    }
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
