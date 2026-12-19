#include <wincpp/ui/look.h>

#include <charconv>
#include <string>

#include <dwmapi.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/utf16.h>

namespace wincpp::ui {

namespace {

std::string_view trimmed(std::string_view text) noexcept {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && blank(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && blank(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

Look g_look;
bool g_read = false;
ULONGLONG g_read_at = 0;

std::optional<std::string> forced(const wchar_t* name) {
    wchar_t value[16] = {};
    const DWORD n = GetEnvironmentVariableW(name, value, static_cast<DWORD>(std::size(value)));
    return n > 0 && n < std::size(value) ? std::optional<std::string>(to_utf8(value)) : std::nullopt;
}

Look read_look() {
    const auto config = load_config(config_path());
    const auto value = [&](std::string_view key) { return config ? config.value().get("look", key) : std::nullopt; };
    std::optional<std::string> glass = value("glass"), dock = value("dock");
    const std::optional<std::string> tint = value("tint");
    if (auto trial = forced(L"WINCPP_GLASS")) {
        glass = std::move(trial);
    }
    if (auto trial = forced(L"WINCPP_DOCK")) {
        dock = std::move(trial);
    }
    return parse_look(glass ? std::optional<std::string_view>(*glass) : std::nullopt, dock ? std::optional<std::string_view>(*dock) : std::nullopt,
        tint ? std::optional<std::string_view>(*tint) : std::nullopt);
}

} // namespace

std::string_view choice_name(Choice choice) noexcept {
    return choice == Choice::on ? "on" : choice == Choice::off ? "off" : "auto";
}

Choice parse_choice(std::string_view name) noexcept {
    name = trimmed(name);
    return name == "on" ? Choice::on : name == "off" ? Choice::off : Choice::by_style;
}

Look parse_look(std::optional<std::string_view> glass, std::optional<std::string_view> dock, std::optional<std::string_view> tint) noexcept {
    Look look;
    look.glass = parse_choice(glass.value_or(""));
    look.dock = parse_choice(dock.value_or(""));
    if (tint) {
        const std::string_view text = trimmed(*tint);
        int value = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error == std::errc() && end == text.data() + text.size()) {
            look.tint = value < kMinTint ? kMinTint : value > kMaxTint ? kMaxTint : value;
        }
    }
    return look;
}

bool glass_on(const Look& look, Style style) noexcept {
    if (is_square(style)) {
        return false; // a terminal and Windows 98 are solid by their nature
    }
    return look.glass == Choice::on || (look.glass == Choice::by_style && style == Style::oxid);
}

bool dock_on(const Look& look, Style style) noexcept {
    return look.dock == Choice::on || (look.dock == Choice::by_style && (style == Style::dock || style == Style::oxid));
}

Look current_look() {
    const ULONGLONG now = GetTickCount64();
    if (!g_read || now - g_read_at > 1000) {
        g_look = read_look();
        g_read = true;
        g_read_at = now;
    }
    return g_look;
}

void reload_look() noexcept {
    g_read = false;
}

void set_look(const Look& look) {
    auto config = load_config(config_path());
    if (config) {
        config.value().set("look", "glass", choice_name(look.glass));
        config.value().set("look", "dock", choice_name(look.dock));
        config.value().set("look", "tint", std::to_string(look.tint));
        (void)save_config(config_path(), config.value());
    }
    g_read = false;
    PostMessageW(HWND_BROADCAST, settings_message(), 0, 0);
}

void make_glass(std::span<std::uint8_t> bgra, Colour back) noexcept {
    const auto blue = static_cast<std::uint8_t>((back >> 16) & 255u), green = static_cast<std::uint8_t>((back >> 8) & 255u), red = static_cast<std::uint8_t>(back & 255u);
    for (std::size_t i = 0; i + 3 < bgra.size(); i += 4) {
        if (bgra[i] == blue && bgra[i + 1] == green && bgra[i + 2] == red) {
            bgra[i] = bgra[i + 1] = bgra[i + 2] = bgra[i + 3] = 0; // premultiplied: see-through is all zero
        } else {
            bgra[i + 3] = 255;
        }
    }
}

std::uint32_t glass_tint(Colour back, int tint) noexcept {
    const int percent = tint < kMinTint ? kMinTint : tint > kMaxTint ? kMaxTint : tint;
    return (static_cast<std::uint32_t>(percent * 255 / 100) << 24) | (back & 0xFF'FFFFu);
}

namespace {

/// The documented way (Windows 11 22H2 and later): Windows' own acrylic as the window's backdrop. It has no tint
/// to set, so it is the second choice. False where Windows does not know the attribute.
bool system_backdrop(HWND window, bool on, Colour back) {
    constexpr DWORD kBackdropType = 38;       // DWMWA_SYSTEMBACKDROP_TYPE
    constexpr DWORD kDarkMode = 20;           // DWMWA_USE_IMMERSIVE_DARK_MODE
    // Windows picks light or dark acrylic by this; the style's background says which one its text is readable on
    const BOOL dark = ((back & 255u) * 299 + ((back >> 8) & 255u) * 587 + ((back >> 16) & 255u) * 114) / 1000 < 128;
    DwmSetWindowAttribute(window, kDarkMode, &dark, sizeof(dark));
    const int kind = on ? 3 : 1;              // DWMSBT_TRANSIENTWINDOW (acrylic), DWMSBT_NONE
    return SUCCEEDED(DwmSetWindowAttribute(window, kBackdropType, &kind, sizeof(kind)));
}

/// WINCPP_GLASS_API=documented: for trying the second way where the first one works.
bool documented_only() {
    wchar_t value[16] = {};
    const DWORD n = GetEnvironmentVariableW(L"WINCPP_GLASS_API", value, 16);
    return n > 0 && n < 16 && std::wstring_view(value) == L"documented";
}

} // namespace

bool blur_behind(HWND window, bool on, Colour back, int tint) {
    // The accent policy is how Windows' own taskbar and Start menu get their blur, with a tint of our choosing. It
    // is not in the SDK headers, so the shapes are spelled out here. Where the function is missing or refuses, the
    // documented backdrop is asked for; where that is unknown too, the caller paints solid.
    struct Accent {
        int state;
        int flags;
        std::uint32_t colour;
        int animation;
    };
    struct Attribute {
        int which;
        void* data;
        std::size_t size;
    };
    using Set = BOOL(WINAPI*)(HWND, Attribute*);
    static const auto set = documented_only() ? nullptr : reinterpret_cast<Set>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute")));
    constexpr int kAccentPolicy = 19, kOff = 0, kAcrylic = 4;
    Accent accent{on ? kAcrylic : kOff, 0, on ? glass_tint(back, tint) : 0, 0};
    Attribute attribute{kAccentPolicy, &accent, sizeof(accent)};
    bool ok = set != nullptr && set(window, &attribute) != FALSE;
    if (!on) {
        system_backdrop(window, false, back); // whichever way gave the glass
    } else if (!ok) {
        ok = system_backdrop(window, true, back);
    }
    // the whole window is glass: where the painted picture is see-through, the blur shows
    const MARGINS all = on && ok ? MARGINS{-1, -1, -1, -1} : MARGINS{0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(window, &all);
    return ok;
}

void paint_glass(HWND window, Colour back, const std::function<void(HDC, const RECT&)>& draw) {
    PAINTSTRUCT ps = {};
    const HDC dc = BeginPaint(window, &ps);
    RECT r = {};
    GetClientRect(window, &r);
    if (dc != nullptr && r.right > 0 && r.bottom > 0) {
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = r.right;
        info.bmiHeader.biHeight = -r.bottom; // top-down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        const wil::unique_hdc memory(CreateCompatibleDC(dc));
        const wil::unique_hbitmap bitmap(CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
        if (memory && bitmap && bits != nullptr) {
            const auto old = wil::SelectObject(memory.get(), bitmap.get());
            draw(memory.get(), r);
            GdiFlush(); // the pixels are read next: everything GDI still holds back must be in them
            make_glass(std::span<std::uint8_t>(static_cast<std::uint8_t*>(bits), static_cast<std::size_t>(r.right) * static_cast<std::size_t>(r.bottom) * 4), back);
            BitBlt(dc, 0, 0, r.right, r.bottom, memory.get(), 0, 0, SRCCOPY);
        }
    }
    EndPaint(window, &ps);
}

void see_through(HWND child, bool on, int tint) {
    if (!on) {
        SetWindowLongPtrW(child, GWL_EXSTYLE, GetWindowLongPtrW(child, GWL_EXSTYLE) & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
        return;
    }
    // a control paints with GDI, which knows nothing of see-through: as a layered window it is laid over the glass
    // as a whole, a little of the glass showing through all of it
    const int percent = tint < kMinTint ? kMinTint : tint > kMaxTint ? kMaxTint : tint;
    SetWindowLongPtrW(child, GWL_EXSTYLE, GetWindowLongPtrW(child, GWL_EXSTYLE) | WS_EX_LAYERED);
    SetLayeredWindowAttributes(child, 0, static_cast<BYTE>(255 * (50 + percent / 2) / 100), LWA_ALPHA);
}

void pill_window(HWND window, bool pill) {
    RECT r = {};
    GetWindowRect(window, &r);
    const int width = r.right - r.left, height = r.bottom - r.top;
    if (!pill || width <= height || height <= 0) {
        SetWindowRgn(window, nullptr, TRUE);
        return;
    }
    // the ends are half circles: the corner's ellipse is as high as the window. Windows owns the region from here on
    SetWindowRgn(window, CreateRoundRectRgn(0, 0, width + 1, height + 1, height, height), TRUE);
}

void round_window(HWND window, bool round) {
    constexpr DWORD kCornerPreference = 33; // DWMWA_WINDOW_CORNER_PREFERENCE; Windows 10 does not know it and says so
    const int corners = round ? 2 : 1;      // DWMWCP_ROUND, DWMWCP_DONOTROUND
    DwmSetWindowAttribute(window, kCornerPreference, &corners, sizeof(corners));
}

} // namespace wincpp::ui
