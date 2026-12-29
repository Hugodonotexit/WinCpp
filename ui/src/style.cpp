#include <wincpp/ui/style.h>

#include <wincpp/ui/look.h>

#include <charconv>
#include <cmath>
#include <format>

#include <windows.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/utf16.h>

namespace wincpp::ui {

namespace {

constexpr Style kAll[] = {Style::normal, Style::terminal, Style::dock, Style::tiling, Style::road, Style::ruby,
                          Style::win98, Style::win7, Style::win11_light, Style::win11_dark, Style::oxid};
constexpr std::string_view kNames[] = {"normal", "terminal", "dock", "tiling", "road", "ruby", "win98", "win7", "win11-light", "win11-dark", "oxid"};

/// In the order of kAll. Neutral, low-contrast surfaces and one restrained accent.
constexpr Palette kPalettes[] = {
    // normal: graphite with blue
    {rgb(22, 22, 24), rgb(46, 46, 50), rgb(36, 36, 40), rgb(44, 44, 49), rgb(10, 132, 255), rgb(245, 245, 247), rgb(142, 142, 147)},
    // terminal: green on black
    {rgb(8, 11, 9), rgb(30, 48, 35), rgb(16, 28, 20), rgb(22, 38, 27), rgb(74, 222, 128), rgb(204, 232, 212), rgb(98, 132, 108)},
    // dock: midnight ink with indigo
    {rgb(17, 18, 25), rgb(40, 42, 56), rgb(29, 31, 42), rgb(37, 40, 54), rgb(124, 134, 255), rgb(240, 241, 246), rgb(138, 142, 160)},
    // tiling: dark with amber
    {rgb(16, 17, 20), rgb(38, 40, 46), rgb(27, 29, 34), rgb(35, 37, 43), rgb(245, 182, 82), rgb(224, 226, 231), rgb(120, 125, 138)},
    // road: warm ivory with gold
    {rgb(247, 245, 240), rgb(226, 220, 207), rgb(238, 233, 222), rgb(232, 225, 210), rgb(176, 134, 52), rgb(28, 26, 22), rgb(124, 117, 104)},
    // ruby: deep garnet, a bright ruby accent
    {rgb(26, 7, 13), rgb(72, 22, 36), rgb(46, 13, 24), rgb(60, 17, 31), rgb(232, 52, 84), rgb(252, 238, 241), rgb(178, 126, 139)},
    // win98: button-face grey, navy
    {rgb(192, 192, 192), rgb(128, 128, 128), rgb(212, 208, 200), rgb(160, 160, 160), rgb(0, 0, 128), rgb(0, 0, 0), rgb(64, 64, 64)},
    // win7: glass blue
    {rgb(31, 58, 96), rgb(72, 108, 154), rgb(58, 92, 138), rgb(74, 112, 160), rgb(120, 190, 255), rgb(255, 255, 255), rgb(176, 198, 226)},
    // win11 light: the window, the edge of a card, a card, a card under the pointer
    {rgb(243, 243, 243), rgb(229, 229, 229), rgb(251, 251, 251), rgb(246, 246, 246), rgb(0, 95, 184), rgb(27, 27, 27), rgb(96, 96, 96)},
    // win11 dark
    {rgb(32, 32, 32), rgb(29, 29, 29), rgb(43, 43, 43), rgb(50, 50, 50), rgb(96, 205, 255), rgb(255, 255, 255), rgb(200, 200, 200)},
    // oxid: dark graphite, blue
    {rgb(30, 30, 32), rgb(62, 62, 66), rgb(50, 50, 54), rgb(64, 64, 68), rgb(10, 132, 255), rgb(242, 242, 247), rgb(152, 152, 158)},
};
static_assert(std::size(kNames) == std::size(kAll) && std::size(kPalettes) == std::size(kAll));

Style g_style = Style::normal;
Palette g_palette = kPalettes[0]; // of g_style, with the accent of Windows where the style follows it
bool g_read = false;
ULONGLONG g_read_at = 0;

bool windows_light() {
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size)
            == ERROR_SUCCESS
        && value != 0;
}

Palette palette_now(Style style, const std::optional<Palette>& other) {
    if (other) {
        return *other;
    }
    Palette out = palette_of(style);
    if (is_fluent(style)) {
        std::uint8_t tones[32] = {};
        DWORD size = sizeof(tones);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentPalette", RRF_RT_REG_BINARY, nullptr, tones, &size)
            == ERROR_SUCCESS) {
            out.accent = accent_from(std::span<const std::uint8_t>(tones, size), is_light(style)).value_or(out.accent);
        }
    }
    return out;
}

bool font_installed(const wchar_t* face) {
    LOGFONTW wanted = {};
    wanted.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(wanted.lfFaceName, face, _TRUNCATE);
    bool found = false;
    const HDC screen = GetDC(nullptr);
    EnumFontFamiliesExW(screen, &wanted, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM data) -> int {
        *reinterpret_cast<bool*>(data) = true;
        return 0;
    }, reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, screen);
    return found;
}

std::optional<Palette> g_other; // the colours an extension gives the style

Style read_style() {
    g_other.reset();
    wchar_t forced[32] = {};
    // WINCPP_STYLE overrides the file for this process only: to look at a style without switching every window
    const DWORD n = GetEnvironmentVariableW(L"WINCPP_STYLE", forced, static_cast<DWORD>(std::size(forced)));
    if (n > 0 && n < std::size(forced)) {
        return parse_style(to_utf8(forced));
    }
    const auto config = load_config(config_path());
    const auto named = config ? config.value().get("look", "style") : std::nullopt;
    if (config) {
        g_other = parse_palette(config.value().get("look", "palette").value_or(""));
    }
    return named && !named->empty() ? parse_style(*named) : default_style(windows_light());
}

} // namespace

std::span<const Style> all_styles() noexcept {
    return kAll;
}

std::string_view style_name(Style style) noexcept {
    return kNames[static_cast<std::size_t>(style) % std::size(kNames)];
}

Style parse_style(std::string_view name) noexcept {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!name.empty() && blank(name.front())) {
        name.remove_prefix(1);
    }
    while (!name.empty() && blank(name.back())) {
        name.remove_suffix(1);
    }
    for (std::size_t i = 0; i < std::size(kNames); ++i) {
        if (name.size() != kNames[i].size()) {
            continue;
        }
        bool same = true;
        for (std::size_t c = 0; c < name.size() && same; ++c) {
            const char lower = name[c] >= 'A' && name[c] <= 'Z' ? static_cast<char>(name[c] - 'A' + 'a') : name[c];
            same = lower == kNames[i][c];
        }
        if (same) {
            return kAll[i];
        }
    }
    return Style::normal;
}

bool is_square(Style style) noexcept {
    return style == Style::terminal || style == Style::win98;
}

bool is_light(Style style) noexcept {
    return style == Style::road || style == Style::win98 || style == Style::win11_light;
}

bool is_fluent(Style style) noexcept {
    return style == Style::win11_light || style == Style::win11_dark;
}

int control_radius(Style style) noexcept {
    return is_square(style) ? 0 : is_fluent(style) ? 4 : 12;
}

int card_radius(Style style) noexcept {
    return is_square(style) ? 0 : is_fluent(style) ? 6 : 8;
}

Style default_style(bool light) noexcept {
    return light ? Style::win11_light : Style::win11_dark;
}

std::optional<Colour> accent_from(std::span<const std::uint8_t> tones, bool light) noexcept {
    if (tones.size() < 32) {
        return std::nullopt;
    }
    const std::size_t at = (light ? 4u : 1u) * 4u; // "dark 1" on light windows, "light 2" on dark ones
    return rgb(tones[at], tones[at + 1], tones[at + 2]);
}

std::wstring_view font_face(Style style) noexcept {
    switch (style) {
    case Style::terminal: return L"Consolas";
    case Style::win98: return L"Tahoma";
    case Style::win11_light:
    case Style::win11_dark: {
        static const bool variable = font_installed(L"Segoe UI Variable Text"); // Windows 11's own; older ones have Segoe UI
        return variable ? L"Segoe UI Variable Text" : L"Segoe UI";
    }
    default: return L"Segoe UI";
    }
}

const Palette& palette_of(Style style) noexcept {
    return kPalettes[static_cast<std::size_t>(style) % std::size(kPalettes)];
}

Colour mix(Colour a, Colour b, float t) noexcept {
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    Colour out = 0;
    for (int i = 0; i < 3; ++i) {
        const float x = static_cast<float>((a >> (8 * i)) & 255u), y = static_cast<float>((b >> (8 * i)) & 255u);
        out |= static_cast<Colour>(std::lround(x + (y - x) * t)) << (8 * i);
    }
    return out;
}

Colour ink_on(Colour c) noexcept {
    const unsigned r = c & 255u, g = (c >> 8) & 255u, b = (c >> 16) & 255u;
    return r * 299 + g * 587 + b * 114 > 150'000 ? 0u : 0xFF'FFFFu;
}

Style current_style() {
    const ULONGLONG now = GetTickCount64();
    if (!g_read || now - g_read_at > 1000) {
        g_style = read_style();
        g_palette = palette_now(g_style, g_other);
        g_read = true;
        g_read_at = now;
    }
    return g_style;
}

const Palette& palette() {
    (void)current_style();
    return g_palette;
}

void reload_settings() {
    apply_configured_language(); // the same broadcast announces a language switch
    g_read = false;
    (void)current_style();
    reload_look();
}

namespace {

void write_look(Style style, std::string_view palette, std::string_view from) {
    auto config = load_config(config_path());
    if (config) {
        config.value().set("look", "style", style_name(style));
        if (!palette.empty() || config.value().get("look", "palette")) {
            config.value().set("look", "palette", palette);
            config.value().set("look", "palette-from", from);
        }
        (void)save_config(config_path(), config.value());
    }
    g_style = style;
    g_other = parse_palette(palette);
    g_palette = palette_now(style, g_other);
    g_read = true;
    g_read_at = GetTickCount64();
    announce_settings();
}

} // namespace

void set_style(Style style) {
    write_look(style, "", "");
}

void announce_settings() {
    PostMessageW(HWND_BROADCAST, settings_message(), 0, 0);
}

std::optional<Palette> parse_palette(std::string_view text) noexcept {
    Colour colours[7] = {};
    for (std::size_t i = 0; i < std::size(colours); ++i) {
        if (i != 0) {
            if (text.empty() || text.front() != ' ') {
                return std::nullopt;
            }
            text.remove_prefix(1);
        }
        unsigned value = 0;
        if (text.size() < 7 || text.front() != '#') {
            return std::nullopt;
        }
        if (const auto [end, ec] = std::from_chars(text.data() + 1, text.data() + 7, value, 16); ec != std::errc() || end != text.data() + 7) {
            return std::nullopt;
        }
        colours[i] = rgb(value >> 16, value >> 8, value);
        text.remove_prefix(7);
    }
    if (!text.empty()) {
        return std::nullopt;
    }
    return Palette{colours[0], colours[1], colours[2], colours[3], colours[4], colours[5], colours[6]};
}

std::string palette_text(const Palette& p) {
    std::string out;
    for (const Colour c : {p.bg, p.line, p.hover, p.active, p.accent, p.text, p.dim}) {
        out += std::format("{}#{:02x}{:02x}{:02x}", out.empty() ? "" : " ", c & 255u, (c >> 8) & 255u, (c >> 16) & 255u);
    }
    return out;
}

void set_palette(Style base, const Palette& palette, std::string_view from) {
    write_look(base, palette_text(palette), from);
}

bool other_colours() noexcept {
    return g_other.has_value();
}

std::string palette_from() {
    const auto config = load_config(config_path());
    return config && parse_palette(config.value().get("look", "palette").value_or("")) ? config.value().get("look", "palette-from").value_or("") : std::string();
}

unsigned settings_message() noexcept {
    static const UINT message = RegisterWindowMessageW(L"WinCppSettingsChanged");
    return message;
}

} // namespace wincpp::ui
