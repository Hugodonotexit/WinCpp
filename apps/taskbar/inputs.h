// The keyboard layouts and input methods of the user, as Windows' text services know them: which one the window
// with the keyboard uses, the list, and the switch to another. The bar shows the first and offers the rest.
#pragma once
#include <string>
#include <vector>

#include <windows.h>

namespace wincpp::taskbar::inputs {

/// What the window that has the keyboard types with.
struct Now {
    HWND target = nullptr;   // the window with the keyboard; null when it is one of this program's
    HKL layout = nullptr;
    std::wstring language;   // three letters, as written ("eng")
    std::wstring country;    // two letters ("US"); empty where the language names none
    std::wstring name;       // "English (Australia)"
    bool native = false;     // an input method for Chinese, Japanese or Korean writes that script now, not Latin letters
    bool operator==(const Now&) const = default;
};
/// Asks the window, which may belong to a program that hangs: it gets a twentieth of a second to answer.
Now now();

struct Method {
    std::wstring name;     // "English (United States) - US"
    LANGID language = 0;
    HKL layout = nullptr;  // of a keyboard layout; null for an input method
    CLSID service = {};    // of an input method
    GUID profile = {};
    bool current = false;
};
/// The enabled ones, in Windows' order. `current` is set for the one `at` types with.
std::vector<Method> list(const Now& at);
/// For the whole session, as the list of Windows' own taskbar does it. `target`: the window that is told first.
void use(const Method& method, HWND target);
/// Switches an input method between its own script and Latin letters.
void set_native(HWND target, bool native);

} // namespace wincpp::taskbar::inputs
