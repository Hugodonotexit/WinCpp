// The parts of the look beyond the style's colours: glass (the screen behind a window shows through, blurred) and
// the taskbar as a floating dock. Kept in the settings file as [look] glass, tint and dock.
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <windows.h>

#include <wincpp/ui/style.h>

namespace wincpp::ui {

/// "auto": as the style has it. Anything unknown is "auto".
enum class Choice { by_style, on, off };
std::string_view choice_name(Choice choice) noexcept;
Choice parse_choice(std::string_view name) noexcept;

struct Look {
    Choice glass = Choice::by_style;
    Choice dock = Choice::by_style;
    int tint = 60; // percent of the style's background over the blurred screen: 10 (clear) to 95 (nearly solid)
    bool operator==(const Look&) const = default;
};
inline constexpr int kMinTint = 10, kMaxTint = 95, kDefaultTint = 60;
/// From the file's values; a missing or senseless one is the default, a tint outside the range is brought into it.
Look parse_look(std::optional<std::string_view> glass, std::optional<std::string_view> dock, std::optional<std::string_view> tint) noexcept;
/// By the style, glass belongs to Oxid; square styles (Terminal, Windows 98) never have it, whatever the file says.
bool glass_on(const Look& look, Style style) noexcept;
/// By the style, the dock belongs to Floating dock and Oxid.
bool dock_on(const Look& look, Style style) noexcept;

/// The look in use, read with the style. WINCPP_GLASS and WINCPP_DOCK ("on", "off") override the file for this
/// process only, as WINCPP_STYLE does.
Look current_look();
/// Forgets what was read: the next current_look() reads the file. reload_settings() calls it.
void reload_look() noexcept;
/// Writes the look to the settings file and tells every WinCpp window.
void set_look(const Look& look);

/// A picture painted with GDI over `back` (top-down BGRA, GDI leaves the fourth byte zero) made ready for glass:
/// what is still exactly `back` becomes see-through, everything painted becomes solid.
void make_glass(std::span<std::uint8_t> bgra, Colour back) noexcept;
/// The colour Windows lays over the blurred screen: `back` at `tint` percent, as alpha, blue, green, red.
std::uint32_t glass_tint(Colour back, int tint) noexcept;

/// The screen as it is behind the window, in the rectangle `area` (screen coordinates): top row first, blue first,
/// four bytes a pixel. The window is hidden from the copy, not from the eye. Empty where Windows cannot do that
/// (before Windows 10 2004) or the rectangle is empty.
std::vector<std::uint8_t> copy_behind(HWND window, const RECT& area);

/// Asks Windows to blur what lies behind the window and lay `back` over it, or to stop. False when this Windows
/// cannot: the window then must be painted solid.
bool blur_behind(HWND window, bool on, Colour back, int tint);
/// A control (list, edit box, button) of a glass window: the glass shows through it, less than through the bare
/// window. Without this a control on glass is drawn with holes. `on` false: an ordinary control again.
void see_through(HWND child, bool on, int tint);
/// WM_PAINT of a glass window: `draw` paints as for paint_buffered, over `back`; what it leaves as background
/// shows the blurred screen.
void paint_glass(HWND window, Colour back, const std::function<void(HDC, const RECT&)>& draw);
/// Rounded corners for a floating window (Windows 11), or square ones.
void round_window(HWND window, bool round);
/// A window with half circles for ends (the floating dock), or its whole rectangle again. Call it again after the
/// window changed its size: the shape is cut for the size it has.
void pill_window(HWND window, bool pill);

} // namespace wincpp::ui
