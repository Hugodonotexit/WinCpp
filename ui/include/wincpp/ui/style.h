// The look every WinCpp window shares: the style named in the settings file ([look] style) and its colours.
// The settings program writes the file and broadcasts settings_message(); windows repaint on it.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace wincpp::ui {

enum class Style {
    normal,
    terminal, // monospace, green on black, square corners
    dock,
    tiling,
    road, // light ivory
    ruby,
    win98, // classic grey, square corners, Tahoma
    win7,
    win11_light,
    win11_dark,
    oxid,
};

std::span<const Style> all_styles() noexcept;
/// The name in the settings file: "normal", "win11-dark", ...
std::string_view style_name(Style style) noexcept;
/// Unknown or empty text (no file yet, a hand edit) is the normal style.
Style parse_style(std::string_view name) noexcept;
/// Square corners everywhere.
bool is_square(Style style) noexcept;
/// The look of Windows 11: flat surfaces, small corners, a mark of the accent colour on what is chosen.
bool is_fluent(Style style) noexcept;
/// How round buttons and cards are, in logical pixels.
int control_radius(Style style) noexcept;
int card_radius(Style style) noexcept;
/// The style of a PC whose settings file names none: Windows 11's, light or dark as Windows' apps are.
Style default_style(bool windows_light) noexcept;
/// Dark text on a light background.
bool is_light(Style style) noexcept;
std::wstring_view font_face(Style style) noexcept;

/// A colour as GDI takes it (COLORREF, 0x00BBGGRR).
using Colour = std::uint32_t;
constexpr Colour rgb(unsigned r, unsigned g, unsigned b) noexcept {
    return (r & 255u) | (g & 255u) << 8 | (b & 255u) << 16;
}

struct Palette {
    Colour bg, line, hover, active, accent, text, dim;
};
const Palette& palette_of(Style style) noexcept;
/// The accent of Windows from its "AccentPalette" value (eight colours of four bytes, lightest first): a light
/// tone for dark windows and a dark one for light windows, as Windows 11 picks them. Nothing for other data.
std::optional<Colour> accent_from(std::span<const std::uint8_t> accent_palette, bool light) noexcept;

/// Status colours shared by every style.
inline constexpr Colour kGood = rgb(48, 209, 88), kWarn = rgb(255, 214, 10), kBad = rgb(255, 69, 58);

/// The colour `t` of the way from `a` to `b` (0..1).
Colour mix(Colour a, Colour b, float t) noexcept;
/// Black or white, whichever reads on `c`.
Colour ink_on(Colour c) noexcept;

// ---- the running program's style ----

/// The style in use. The file is read again at most once a second, so a program that missed the broadcast still follows.
Style current_style();
const Palette& palette();
/// Reads the settings file again now: the style and the language.
void reload_settings();
/// Writes the style to the settings file and tells every WinCpp window to repaint. Colours of an extension end with it.
void set_style(Style style);
/// Tells every WinCpp window to read the settings file again; writes nothing.
void announce_settings();

// An extension's look is a style with other colours: "palette" and "palette-from" beside "style" in [look]. The colours
// themselves are kept there, so that a window needs nothing of the extension.

/// Seven colours "#rrggbb", in the order of Palette. Nothing for any other text.
std::optional<Palette> parse_palette(std::string_view text) noexcept;
std::string palette_text(const Palette& palette);
/// `from`: "<extension>/<look>".
void set_palette(Style base, const Palette& palette, std::string_view from);
/// Whether the style in use has an extension's colours.
bool other_colours() noexcept;
/// Which extension's look is in use; empty for a style of our own.
std::string palette_from();
/// The registered window message "settings changed", sent to all top-level windows.
unsigned settings_message() noexcept;

} // namespace wincpp::ui
