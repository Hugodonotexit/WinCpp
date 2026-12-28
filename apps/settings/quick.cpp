#include "quick.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include <windows.h>

#include <powrprof.h>
#include <wil/resource.h>

#include <wincpp/ui/ui.h>

#include "settweaks.h"
#include "sysinfo.h"

namespace wincpp::settings {

namespace {

/// What `change` makes of the value there is.
template <class T, class F> auto mapped(const std::optional<T>& value, F change) {
    return value ? std::optional(change(*value)) : std::nullopt;
}

enum class Shape { toggle, choice, level };
using Get = std::optional<int> (*)();
using Set = unsigned long (*)(int);

/// One setting. With `key` it is a registry value under HKCU: `on` and `off` are the numbers of a switch, or the
/// texts when `words` is set; a missing value counts as `fallback`. Without it `get` and `set` do the work, and a
/// `get` that gives nothing means that this PC has no such setting.
struct Quick {
    Page page;
    Text group, label;
    wchar_t picture = 0;
    Shape shape = Shape::toggle;
    Get get = nullptr;
    Set set = nullptr;
    const wchar_t *key = nullptr, *name = nullptr;
    int on = 1, off = 0, fallback = 0;
    std::span<const Option> options{};
    int low = 0, high = 1; // of a level
    std::optional<Text> hint{};
};

unsigned long outcome(BOOL done) {
    return done ? ERROR_SUCCESS : GetLastError();
}

// ---- SystemParametersInfo ----

/// The switches from SPI number 0x1000 on take the new value in the pointer; the older ones take it in the number, and some of
/// them are documented the other way round, so those get both.
template <UINT Read> std::optional<int> spi_get() {
    BOOL on = FALSE;
    return SystemParametersInfoW(Read, 0, &on, 0) ? std::optional<int>(on != FALSE ? 1 : 0) : std::nullopt;
}
template <UINT Read> std::optional<int> spi_number() {
    DWORD number = 0;
    return SystemParametersInfoW(Read, 0, &number, 0) ? std::optional<int>(static_cast<int>(number)) : std::nullopt;
}
template <UINT Write> unsigned long spi_set(int value) {
    // NOLINTNEXTLINE(performance-no-int-to-ptr): that is how the call takes it
    return outcome(SystemParametersInfoW(Write, Write < 0x1000 ? static_cast<UINT>(value) : 0, reinterpret_cast<void*>(static_cast<INT_PTR>(value)), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE));
}

/// The keyboard helps for people: a structure whose flags have an "on" bit.
template <class T, UINT Read, UINT Write, DWORD On> struct Help {
    static std::optional<int> get() {
        T now = {sizeof(T)};
        return SystemParametersInfoW(Read, sizeof(T), &now, 0) ? std::optional<int>((now.dwFlags & On) != 0 ? 1 : 0) : std::nullopt;
    }
    static unsigned long set(int on) {
        T now = {sizeof(T)};
        if (!SystemParametersInfoW(Read, sizeof(T), &now, 0)) {
            return GetLastError();
        }
        now.dwFlags = on != 0 ? now.dwFlags | On : now.dwFlags & ~On;
        return outcome(SystemParametersInfoW(Write, sizeof(T), &now, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE));
    }
};
using Sticky = Help<STICKYKEYS, SPI_GETSTICKYKEYS, SPI_SETSTICKYKEYS, SKF_STICKYKEYSON>;
using Filter = Help<FILTERKEYS, SPI_GETFILTERKEYS, SPI_SETFILTERKEYS, FKF_FILTERKEYSON>;
using Toggle = Help<TOGGLEKEYS, SPI_GETTOGGLEKEYS, SPI_SETTOGGLEKEYS, TKF_TOGGLEKEYSON>;
using MouseByKeys = Help<MOUSEKEYS, SPI_GETMOUSEKEYS, SPI_SETMOUSEKEYS, MKF_MOUSEKEYSON>;
using Contrast = Help<HIGHCONTRASTW, SPI_GETHIGHCONTRAST, SPI_SETHIGHCONTRAST, HCF_HIGHCONTRASTON>;

unsigned long set_flash(int on) {
    SOUNDSENTRYW now = {sizeof(now)};
    if (!SystemParametersInfoW(SPI_GETSOUNDSENTRY, sizeof(now), &now, 0)) {
        return GetLastError();
    }
    now.dwFlags = on != 0 ? now.dwFlags | SSF_SOUNDSENTRYON : now.dwFlags & ~static_cast<DWORD>(SSF_SOUNDSENTRYON);
    now.iWindowsEffect = on != 0 ? SSWF_DISPLAY : SSWF_NONE;
    return outcome(SystemParametersInfoW(SPI_SETSOUNDSENTRY, sizeof(now), &now, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE));
}
std::optional<int> get_flash() {
    SOUNDSENTRYW now = {sizeof(now)};
    return SystemParametersInfoW(SPI_GETSOUNDSENTRY, sizeof(now), &now, 0) ? std::optional<int>((now.dwFlags & SSF_SOUNDSENTRYON) != 0 ? 1 : 0) : std::nullopt;
}

// ---- mouse ----

std::optional<int> get_precision() {
    int speed[3] = {};
    return SystemParametersInfoW(SPI_GETMOUSE, 0, speed, 0) ? std::optional<int>(speed[2] != 0 ? 1 : 0) : std::nullopt;
}
unsigned long set_precision(int on) {
    int speed[3] = {on != 0 ? 6 : 0, on != 0 ? 10 : 0, on}; // the thresholds Windows' own switch writes
    return outcome(SystemParametersInfoW(SPI_SETMOUSE, 0, speed, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE));
}
constexpr int kSlowest = 900, kQuickest = 200; // ms between the two clicks
std::optional<int> get_double_click() {
    return std::clamp(kSlowest - static_cast<int>(GetDoubleClickTime()), 0, kSlowest - kQuickest); // further right is quicker
}
unsigned long set_double_click(int quick) {
    return outcome(SystemParametersInfoW(SPI_SETDOUBLECLICKTIME, static_cast<UINT>(kSlowest - quick), nullptr, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE));
}
std::optional<int> get_routing() {
    return mapped(spi_number<SPI_GETMOUSEWHEELROUTING>(), [](int how) { return how == MOUSEWHEEL_ROUTING_FOCUS ? 0 : 1; });
}
unsigned long set_routing(int on) {
    return spi_set<SPI_SETMOUSEWHEELROUTING>(on != 0 ? static_cast<int>(MOUSEWHEEL_ROUTING_MOUSE_POS) : static_cast<int>(MOUSEWHEEL_ROUTING_FOCUS));
}

// ---- touchpad: only on a PC that has one, and on a Windows that knows the call (11, 24H2) ----

std::optional<TOUCHPAD_PARAMETERS_V1> touchpad() {
    TOUCHPAD_PARAMETERS_V1 pad = {};
    pad.versionNumber = TOUCHPAD_PARAMETERS_VERSION_1;
    return SystemParametersInfoW(SPI_GETTOUCHPADPARAMETERS, sizeof(pad), &pad, 0) && pad.touchpadPresent ? std::optional(pad) : std::nullopt;
}
unsigned long set_touchpad(TOUCHPAD_PARAMETERS_V1 pad) {
    return outcome(SystemParametersInfoW(SPI_SETTOUCHPADPARAMETERS, sizeof(pad), &pad, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE));
}
#define WINCPP_PAD(field)                                                                                                                                                                    \
    [] { return mapped(touchpad(), [](const TOUCHPAD_PARAMETERS_V1& pad) { return pad.field ? 1 : 0; }); }, [](int on) -> unsigned long {                                                    \
        auto pad = touchpad();                                                                                                                                                               \
        if (!pad) {                                                                                                                                                                          \
            return ERROR_NOT_SUPPORTED;                                                                                                                                                      \
        }                                                                                                                                                                                    \
        pad->field = on != 0;                                                                                                                                                                \
        return set_touchpad(*pad);                                                                                                                                                           \
    }
std::optional<int> get_sensitivity() {
    return mapped(touchpad(), [](const TOUCHPAD_PARAMETERS_V1& pad) { return static_cast<int>(pad.sensitivityLevel); });
}
unsigned long set_sensitivity(int level) {
    auto pad = touchpad();
    if (!pad) {
        return ERROR_NOT_SUPPORTED;
    }
    pad->sensitivityLevel = static_cast<TOUCHPAD_SENSITIVITY_LEVEL>(level);
    return set_touchpad(*pad);
}

// ---- keyboard ----

constexpr wchar_t kKeyboardKey[] = L"Control Panel\\Keyboard";
std::optional<int> get_num_lock() {
    const auto stored = user_text(kKeyboardKey, L"InitialKeyboardIndicators");
    return stored ? static_cast<int>(std::wcstoul(stored->c_str(), nullptr, 10) >> 1 & 1U) : 0; // bit 1; the upper bits are Windows' own
}
unsigned long set_num_lock(int on) {
    return set_user_text(kKeyboardKey, L"InitialKeyboardIndicators", on != 0 ? L"2" : L"0");
}
constexpr int kNoBlink = 0;
std::optional<int> get_blink() {
    const UINT ms = GetCaretBlinkTime();
    return ms == INFINITE ? kNoBlink : static_cast<int>(ms);
}
unsigned long set_blink(int ms) {
    if (!SetCaretBlinkTime(ms == kNoBlink ? INFINITE : static_cast<UINT>(ms))) {
        return GetLastError();
    }
    return set_user_text(L"Control Panel\\Desktop", L"CursorBlinkRate", std::to_wstring(ms == kNoBlink ? -1 : ms)); // for the next sign-in
}

// ---- power: values of the plan in use, for mains and battery alike ----

struct PowerValue {
    GUID group, setting;
};
constexpr GUID kButtons = {0x4f971e89, 0xeebd, 0x4455, {0xa8, 0xde, 0x9e, 0x59, 0x04, 0x0e, 0x73, 0x47}}, kSleeping = {0x238c9fa8, 0x0aad, 0x41ed, {0x83, 0xf4, 0x97, 0xbe, 0x24, 0x2c, 0x8f, 0x20}};
constexpr PowerValue kPowerButton = {kButtons, {0x7648efa3, 0xdd9c, 0x4e3e, {0xb5, 0x66, 0x50, 0xf9, 0x29, 0x38, 0x62, 0x80}}}, kSleepButton = {kButtons, {0x96996bc0, 0xad50, 0x47ec, {0x92, 0x3b, 0x6f, 0x41, 0x87, 0x4d, 0xd9, 0xeb}}},
    kLid = {kButtons, {0x5ca83367, 0x6e45, 0x459f, {0xa2, 0x7b, 0x47, 0x6b, 0x1d, 0x01, 0xc9, 0x36}}}, kHibernate = {kSleeping, {0x9d7815a6, 0x7ee4, 0x497e, {0x88, 0x88, 0x51, 0x5a, 0x05, 0xf0, 0x23, 0x64}}},
    kWakeTimers = {kSleeping, {0xbd3b718a, 0x0680, 0x4d9d, {0x8a, 0xb2, 0xe1, 0xd2, 0xb4, 0xac, 0x80, 0x6d}}};

template <class Do> unsigned long with_scheme(const Do& work) {
    GUID* active = nullptr;
    if (const DWORD code = PowerGetActiveScheme(nullptr, &active); code != ERROR_SUCCESS || active == nullptr) {
        return code != ERROR_SUCCESS ? code : ERROR_NOT_FOUND;
    }
    const wil::unique_hlocal_ptr<GUID> scheme(active);
    return work(scheme.get());
}
template <const PowerValue& Value> std::optional<int> power_get() {
    DWORD now = 0;
    return with_scheme([&now](const GUID* scheme) { return PowerReadACValueIndex(nullptr, scheme, &Value.group, &Value.setting, &now); }) == ERROR_SUCCESS ? std::optional<int>(static_cast<int>(now)) : std::nullopt;
}
template <const PowerValue& Value> unsigned long power_set(int value) {
    return with_scheme([value](const GUID* scheme) -> unsigned long {
        for (const auto write : {&PowerWriteACValueIndex, &PowerWriteDCValueIndex}) {
            if (const DWORD code = write(nullptr, scheme, &Value.group, &Value.setting, static_cast<DWORD>(value)); code != ERROR_SUCCESS) {
                return code;
            }
        }
        return PowerSetActiveScheme(nullptr, scheme); // takes the new values into use
    });
}
const SYSTEM_POWER_CAPABILITIES& power_can() {
    static const SYSTEM_POWER_CAPABILITIES can = [] {
        SYSTEM_POWER_CAPABILITIES read = {};
        (void)GetPwrCapabilities(&read);
        return read;
    }();
    return can;
}

/// The slider of the battery's flyout in Windows 10, "Power mode" in 11. powrprof.dll has the calls, no header does.
constexpr GUID kModes[] = {{0x961cc777, 0x2547, 0x4f9d, {0x81, 0x74, 0x7d, 0x86, 0x18, 0x1b, 0x8a, 0x7a}}, {}, {0xded574b5, 0x45a0, 0x4f42, {0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38}}};
template <class F> F power_call(const char* name) {
    const HMODULE dll = GetModuleHandleW(L"powrprof.dll"); // the power rows link to it
    return dll != nullptr ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(dll, name))) : nullptr;
}
std::optional<int> get_mode() {
    const auto read = power_call<DWORD(WINAPI*)(GUID*)>("PowerGetActualOverlayScheme");
    GUID now = {};
    if (read == nullptr || read(&now) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    for (int i = 0; i < static_cast<int>(std::size(kModes)); ++i) {
        if (IsEqualGUID(kModes[i], now)) {
            return i;
        }
    }
    return -1;
}
unsigned long set_mode(int mode) {
    const auto write = power_call<DWORD(WINAPI*)(GUID)>("PowerSetActiveOverlayScheme");
    return write != nullptr && mode >= 0 && mode < static_cast<int>(std::size(kModes)) ? write(kModes[mode]) : ERROR_NOT_SUPPORTED;
}

// ---- values that are more than one number ----

constexpr wchar_t kStorage[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\StorageSense\\Parameters\\StoragePolicy";
/// An age in days with a switch of its own beside it; 0 is never.
template <const wchar_t* Switch, const wchar_t* Days> struct Age {
    static std::optional<int> get() {
        return user_number(kStorage, Switch).value_or(0) == 0 ? 0 : static_cast<int>(user_number(kStorage, Days).value_or(0));
    }
    static unsigned long set(int days) {
        if (const unsigned long code = set_user_number(kStorage, Switch, days != 0 ? 1 : 0); code != ERROR_SUCCESS || days == 0) {
            return code;
        }
        return set_user_number(kStorage, Days, static_cast<std::uint32_t>(days));
    }
};
constexpr wchar_t kBinOn[] = L"08", kBinDays[] = L"256", kDownOn[] = L"32", kDownDays[] = L"512";
using BinAge = Age<kBinOn, kBinDays>;
using DownloadsAge = Age<kDownOn, kDownDays>;

constexpr wchar_t kGameStore[] = L"System\\GameConfigStore", kGameCapture[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR";
std::optional<int> get_recording() {
    return user_number(kGameStore, L"GameDVR_Enabled").value_or(1) != 0 && user_number(kGameCapture, L"AppCaptureEnabled").value_or(1) != 0 ? 1 : 0;
}
unsigned long set_recording(int on) {
    const unsigned long code = set_user_number(kGameStore, L"GameDVR_Enabled", static_cast<std::uint32_t>(on));
    return code != ERROR_SUCCESS ? code : set_user_number(kGameCapture, L"AppCaptureEnabled", static_cast<std::uint32_t>(on));
}

constexpr wchar_t kDirectX[] = L"Software\\Microsoft\\DirectX\\UserGpuPreferences", kAllGames[] = L"DirectXUserGlobalSettings";
template <const wchar_t* Part, int Fallback> std::optional<int> directx_get() {
    const auto part = part_of(user_text(kDirectX, kAllGames).value_or(L""), Part);
    return part ? (*part == L"1" ? 1 : 0) : Fallback;
}
template <const wchar_t* Part> unsigned long directx_set(int on) {
    return set_user_text(kDirectX, kAllGames, with_part(user_text(kDirectX, kAllGames).value_or(L""), Part, on != 0 ? L"1" : L"0"));
}
constexpr wchar_t kWindowed[] = L"SwapEffectUpgradeEnable", kVariable[] = L"VRROptimizeEnable", kAutoHdr[] = L"AutoHDREnable";

constexpr wchar_t kInk[] = L"Software\\Microsoft\\InputPersonalization";
std::optional<int> get_learning() {
    return user_number(kInk, L"RestrictImplicitTextCollection").value_or(0) == 0 && user_number(kInk, L"RestrictImplicitInkCollection").value_or(0) == 0 ? 1 : 0;
}
unsigned long set_learning(int on) {
    for (const wchar_t* name : {L"RestrictImplicitTextCollection", L"RestrictImplicitInkCollection"}) {
        if (const unsigned long code = set_user_number(kInk, name, on != 0 ? 0 : 1); code != ERROR_SUCCESS) {
            return code;
        }
    }
    return ERROR_SUCCESS;
}

constexpr wchar_t kFeedback[] = L"Software\\Microsoft\\Siuf\\Rules", kFeedbackCount[] = L"NumberOfSIUFInPeriod";
std::optional<int> get_feedback() {
    return user_number(kFeedback, kFeedbackCount).value_or(1) != 0 ? 1 : 0;
}
unsigned long set_feedback(int on) {
    if (on == 0) {
        return set_user_number(kFeedback, kFeedbackCount, 0);
    }
    const LSTATUS code = RegDeleteKeyValueW(HKEY_CURRENT_USER, kFeedback, kFeedbackCount); // "automatically"
    return code == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : static_cast<unsigned long>(code);
}

constexpr wchar_t kContent[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\ContentDeliveryManager";
constexpr const wchar_t* kSuggested[] = {L"SubscribedContent-338393Enabled", L"SubscribedContent-353694Enabled", L"SubscribedContent-353696Enabled"};
std::optional<int> get_suggested() {
    return std::any_of(std::begin(kSuggested), std::end(kSuggested), [](const wchar_t* name) { return user_number(kContent, name).value_or(1) != 0; }) ? 1 : 0;
}
unsigned long set_suggested(int on) {
    for (const wchar_t* name : kSuggested) {
        if (const unsigned long code = set_user_number(kContent, name, static_cast<std::uint32_t>(on)); code != ERROR_SUCCESS) {
            return code;
        }
    }
    return ERROR_SUCCESS;
}

// ---- the lists ----

// ---- mouse pointer: its size as Windows' own page counts it (1 to 15), and the three sets of pictures Windows ships ----

constexpr wchar_t kCursors[] = L"Control Panel\\Cursors", kReach[] = L"Software\\Microsoft\\Accessibility";
constexpr UINT kSetPointerSize = 0x2029; // what Windows' own page calls; it has no name in the SDK
constexpr int kPointerBase = 32, kPointerStep = 16, kPointerSizes = 15;

std::optional<int> get_pointer_size() {
    const int pixels = static_cast<int>(user_number(kCursors, L"CursorBaseSize").value_or(kPointerBase));
    return std::clamp((pixels - kPointerBase) / kPointerStep + 1, 1, kPointerSizes);
}
unsigned long set_pointer_size(int size) {
    const int pixels = kPointerBase + (size - 1) * kPointerStep;
    if (const unsigned long code = set_user_number(kReach, L"CursorSize", static_cast<std::uint32_t>(size)); code != ERROR_SUCCESS) {
        return code;
    }
    // NOLINTNEXTLINE(performance-no-int-to-ptr): that is how the call takes it
    const bool shown = SystemParametersInfoW(kSetPointerSize, 0, reinterpret_cast<void*>(static_cast<INT_PTR>(pixels)), SPIF_UPDATEINIFILE) != FALSE;
    const unsigned long code = shown ? ERROR_SUCCESS : GetLastError();
    return shown ? set_user_number(kCursors, L"CursorBaseSize", static_cast<std::uint32_t>(pixels)) : code;
}

struct PointerSet {
    const wchar_t *scheme, *arrow; // its name under HKLM, and how the file of its arrow starts
};
constexpr PointerSet kPointerSets[] = {{L"Windows Aero", L"aero_arrow"}, {L"Windows Black", L"arrow_r"}, {L"Windows Inverted", L"arrow_i"}};
constexpr const wchar_t* kPointerNames[] = {L"Arrow", L"Help", L"AppStarting", L"Wait", L"Crosshair", L"IBeam", L"NWPen", L"No", L"SizeNS",
                                            L"SizeWE", L"SizeNWSE", L"SizeNESW", L"SizeAll", L"UpArrow", L"Hand", L"Pin", L"Person"}; // in the order of a scheme

std::optional<int> get_pointer_colour() {
    const std::wstring path = user_text(kCursors, L"Arrow").value_or(L"");
    const std::wstring file = path.substr(path.find_last_of(L'\\') + 1);
    for (int i = 0; i < static_cast<int>(std::size(kPointerSets)); ++i) {
        if (_wcsnicmp(file.c_str(), kPointerSets[i].arrow, wcslen(kPointerSets[i].arrow)) == 0) {
            return i;
        }
    }
    return -1; // a set from somewhere else, or none at all
}
unsigned long set_pointer_colour(int which) {
    constexpr const wchar_t* kSchemes = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Control Panel\\Cursors\\Schemes";
    const wchar_t* name = kPointerSets[which].scheme;
    wchar_t files[4096] = {};
    DWORD bytes = sizeof(files);
    if (const LSTATUS code = RegGetValueW(HKEY_LOCAL_MACHINE, kSchemes, name, RRF_RT_REG_SZ, nullptr, files, &bytes); code != ERROR_SUCCESS) {
        return static_cast<unsigned long>(code);
    }
    std::wstring_view rest = files;
    for (const wchar_t* part : kPointerNames) {
        const std::size_t end = std::min(rest.find(L','), rest.size());
        if (const unsigned long code = set_user_text(kCursors, part, std::wstring(rest.substr(0, end))); code != ERROR_SUCCESS) {
            return code;
        }
        rest.remove_prefix(std::min(end + 1, rest.size()));
    }
    if (const unsigned long code = set_user_text(kCursors, nullptr, name); code != ERROR_SUCCESS) {
        return code;
    }
    set_user_number(kCursors, L"Scheme Source", 2); // 2: one of Windows' own
    return outcome(SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, SPIF_SENDCHANGE));
}

// ---- screen saver ----

constexpr wchar_t kDesktop[] = L"Control Panel\\Desktop", kSaver[] = L"SCRNSAVE.EXE";
constexpr const wchar_t* kSavers[] = {L"", L"scrnsave.scr", L"Bubbles.scr", L"Mystify.scr", L"Ribbons.scr", L"ssText3d.scr", L"PhotoScreensaver.scr"};

std::optional<int> get_saver() {
    const std::wstring path = user_text(kDesktop, kSaver).value_or(L"");
    const std::wstring file = path.substr(path.find_last_of(L'\\') + 1);
    const auto* const found = std::find_if(std::begin(kSavers), std::end(kSavers), [&file](const wchar_t* saver) { return _wcsicmp(saver, file.c_str()) == 0; });
    return found != std::end(kSavers) ? static_cast<int>(found - std::begin(kSavers)) : -1;
}
unsigned long set_saver(int which) {
    if (which == 0) {
        const LSTATUS code = RegDeleteKeyValueW(HKEY_CURRENT_USER, kDesktop, kSaver);
        return code == ERROR_SUCCESS || code == ERROR_FILE_NOT_FOUND ? outcome(SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, FALSE, nullptr, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE))
                                                                     : static_cast<unsigned long>(code);
    }
    wchar_t folder[MAX_PATH] = {};
    if (GetSystemDirectoryW(folder, MAX_PATH) == 0) {
        return GetLastError();
    }
    const std::wstring path = std::wstring(folder) + L"\\" + kSavers[which];
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return GetLastError();
    }
    const unsigned long code = set_user_text(kDesktop, kSaver, path);
    return code != ERROR_SUCCESS ? code : outcome(SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, TRUE, nullptr, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE));
}
/// The two rows about a screen saver are there only while there is one.
template <Get Read> std::optional<int> with_saver() {
    return get_saver() != 0 ? Read() : std::nullopt;
}

// ---- lights of keyboards, mice and cases: only on a Windows that has them ----

constexpr wchar_t kLighting[] = L"Software\\Microsoft\\Lighting";
constexpr wchar_t kLightOn[] = L"AmbientLightingEnabled", kLightAccent[] = L"UseSystemAccentColor", kLightLevel[] = L"Brightness";
template <const wchar_t* Name> std::optional<int> get_light() {
    return mapped(user_number(kLighting, Name), [](std::uint32_t number) { return static_cast<int>(number); });
}
template <const wchar_t* Name> unsigned long set_light(int value) {
    return set_user_number(kLighting, Name, static_cast<std::uint32_t>(value));
}

constexpr Option kPointerColours[] = {{0, Text::sq_white}, {1, Text::sq_black}, {2, Text::sq_inverted}};
constexpr Option kSaverNames[] = {{0, Text::sq_none}, {1, Text::sq_ss_blank}, {2, Text::sq_ss_bubbles}, {3, Text::sq_ss_mystify}, {4, Text::sq_ss_ribbons}, {5, Text::sq_ss_text}, {6, Text::sq_ss_photos}};
constexpr Option kSaverTimes[] = {{60, {}, L"1 min"}, {180, {}, L"3 min"}, {300, {}, L"5 min"}, {600, {}, L"10 min"}, {900, {}, L"15 min"}, {1800, {}, L"30 min"}, {3600, {}, L"1 h"}};
constexpr Option kSafe[] = {{0, Text::set_wifi_off}, {1, Text::sq_safe_some}, {2, Text::sq_safe_strict}};
constexpr Option kNear[] = {{0, Text::set_wifi_off}, {1, Text::sq_near_mine}, {2, Text::sq_near_all}};
constexpr Option kSides[] = {{0, Text::sq_left}, {1, Text::sq_right}};
constexpr Option kLines[] = {{1, {}, L"1"}, {2, {}, L"2"}, {3, {}, L"3"}, {5, {}, L"5"}, {7, {}, L"7"}, {10, {}, L"10"}, {-1, Text::sq_w_page}};
constexpr Option kTrails[] = {{0, Text::set_wifi_off}, {2, {}, L"2"}, {4, {}, L"4"}, {7, {}, L"7"}};
constexpr Option kSensitivity[] = {{0, Text::sq_highest}, {1, Text::sq_high}, {2, Text::sq_medium}, {3, Text::sq_low}};
constexpr Option kDelays[] = {{0, {}, L"250 ms"}, {1, {}, L"500 ms"}, {2, {}, L"750 ms"}, {3, {}, L"1 s"}};
constexpr Option kWidths[] = {{1, {}, L"1"}, {2, {}, L"2"}, {3, {}, L"3"}, {5, {}, L"5"}, {8, {}, L"8"}, {12, {}, L"12"}, {20, {}, L"20"}};
constexpr Option kBlinks[] = {{kNoBlink, Text::set_wifi_off}, {1000, Text::sq_slow}, {530, Text::sq_normal}, {250, Text::sq_fast}};
constexpr Option kShown[] = {{5, {}, L"5 s"}, {7, {}, L"7 s"}, {15, {}, L"15 s"}, {30, {}, L"30 s"}, {60, {}, L"1 min"}, {300, {}, L"5 min"}};
constexpr Option kTabs[] = {{3, Text::set_wifi_off}, {2, {}, L"3"}, {1, {}, L"5"}, {0, {}, L"20"}};
constexpr Option kSizes[] = {{100, {}, L"100%"}, {110, {}, L"110%"}, {120, {}, L"120%"}, {130, {}, L"130%"}, {150, {}, L"150%"}, {175, {}, L"175%"}, {200, {}, L"200%"}, {225, {}, L"225%"}};
constexpr Option kCalls[] = {{0, Text::sq_duck_mute}, {1, {}, L"\x2212" L"80%"}, {2, {}, L"\x2212" L"50%"}, {3, Text::sq_duck_none}};
constexpr Option kPowerModes[] = {{0, Text::sq_saving}, {1, Text::sq_balanced}, {2, Text::sq_performance}};
constexpr Option kPresses[] = {{0, Text::sq_a_nothing}, {1, Text::tb_start_sleep}, {2, Text::sq_a_hibernate}, {3, Text::tb_start_shut_down}, {4, Text::sq_a_screen}};
constexpr Option kAwayTimes[] = {{1800, {}, L"30 min"}, {3600, {}, L"1 h"}, {7200, {}, L"2 h"}, {10800, {}, L"3 h"}, {21600, {}, L"6 h"}, {0, Text::set_never}};
constexpr Option kSenseTimes[] = {{0, Text::sq_when_low}, {1, Text::sq_when_day}, {7, Text::sq_when_week}, {30, Text::sq_when_month}};
constexpr Option kAges[] = {{0, Text::set_never}, {1, {}, nullptr, true}, {14, {}, nullptr, true}, {30, {}, nullptr, true}, {60, {}, nullptr, true}};

constexpr wchar_t kAdvanced[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", kToasts[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings",
                  kSearch[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\SearchSettings", kUsb[] = L"Software\\Microsoft\\Shell\\USB",
                  kInput[] = L"Software\\Microsoft\\Input\\Settings", kGameBar[] = L"Software\\Microsoft\\GameBar", kSound[] = L"Software\\Microsoft\\Multimedia\\Audio", kWinlogon[] = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon";

constexpr Quick kQuick[] = {
    {.page = Page::sound, .group = Text::sq_sound_more, .label = Text::sq_mono, .picture = L'\xE7F6', .key = kSound, .name = L"AccessibilityMonoMixState", .hint = Text::sq_mono_hint},
    {.page = Page::sound, .group = Text::sq_sound_more, .label = Text::sq_duck, .picture = L'\xE717', .shape = Shape::choice, .key = kSound, .name = L"UserDuckingPreference", .fallback = 1, .options = kCalls},

    {.page = Page::notify, .group = Text::nt_title, .label = Text::sq_toasts, .picture = L'\xEA8F', .key = L"Software\\Microsoft\\Windows\\CurrentVersion\\PushNotifications", .name = L"ToastEnabled", .fallback = 1},
    {.page = Page::notify, .group = Text::nt_title, .label = Text::sq_toast_sound, .picture = L'\xE767', .key = kToasts, .name = L"NOC_GLOBAL_SETTING_ALLOW_NOTIFICATION_SOUND", .fallback = 1},
    {.page = Page::notify, .group = Text::nt_title, .label = Text::sq_toast_lock, .picture = L'\xE72E', .key = kToasts, .name = L"NOC_GLOBAL_SETTING_ALLOW_TOASTS_ABOVE_LOCK", .fallback = 1},
    {.page = Page::notify, .group = Text::nt_title, .label = Text::sq_toast_time, .picture = L'\xE823', .shape = Shape::choice, .get = spi_number<SPI_GETMESSAGEDURATION>, .set = spi_set<SPI_SETMESSAGEDURATION>, .options = kShown},
    {.page = Page::notify, .group = Text::sq_tips_group, .label = Text::sq_tips, .picture = L'\xE82F', .key = kContent, .name = L"SubscribedContent-338389Enabled", .fallback = 1},
    {.page = Page::notify, .group = Text::sq_tips_group, .label = Text::sq_welcome, .picture = L'\xE789', .key = kContent, .name = L"SubscribedContent-310093Enabled", .fallback = 1},
    {.page = Page::notify, .group = Text::sq_tips_group, .label = Text::sq_finish, .picture = L'\xE90F', .key = L"Software\\Microsoft\\Windows\\CurrentVersion\\UserProfileEngagement", .name = L"ScoobeSystemSettingEnabled", .fallback = 1},

    {.page = Page::power, .group = Text::set_power_title, .label = Text::sq_hibernate, .picture = L'\xE823', .shape = Shape::choice, .get = [] { return power_can().HiberFilePresent ? power_get<kHibernate>() : std::nullopt; }, .set = power_set<kHibernate>, .options = kAwayTimes},
    {.page = Page::power, .group = Text::set_power_title, .label = Text::sq_mode, .picture = L'\xEC4A', .shape = Shape::choice, .get = get_mode, .set = set_mode, .options = kPowerModes, .hint = Text::sq_mode_hint},
    {.page = Page::power, .group = Text::set_power_title, .label = Text::sq_wake, .picture = L'\xE823', .get = [] { return mapped(power_get<kWakeTimers>(), [](int how) { return how != 0 ? 1 : 0; }); }, .set = power_set<kWakeTimers>, .hint = Text::sq_wake_hint},
    {.page = Page::power, .group = Text::sq_button_group, .label = Text::sq_b_power, .picture = L'\xE7E8', .shape = Shape::choice, .get = power_get<kPowerButton>, .set = power_set<kPowerButton>, .options = kPresses},
    {.page = Page::power, .group = Text::sq_button_group, .label = Text::sq_b_sleep, .picture = L'\xE708', .shape = Shape::choice, .get = power_get<kSleepButton>, .set = power_set<kSleepButton>, .options = std::span(kPresses).first(3)},
    {.page = Page::power, .group = Text::sq_button_group, .label = Text::sq_b_lid, .picture = L'\xE7F8', .shape = Shape::choice, .get = [] { return power_can().LidPresent ? power_get<kLid>() : std::nullopt; }, .set = power_set<kLid>, .options = std::span(kPresses).first(4)},

    {.page = Page::storage, .group = Text::sq_sense_group, .label = Text::sq_sense, .picture = L'\xEA99', .key = kStorage, .name = L"01", .hint = Text::sq_sense_hint},
    {.page = Page::storage, .group = Text::sq_sense_group, .label = Text::sq_sense_when, .picture = L'\xE787', .shape = Shape::choice, .key = kStorage, .name = L"2048", .options = kSenseTimes},
    {.page = Page::storage, .group = Text::sq_sense_group, .label = Text::sq_sense_temp, .picture = L'\xE7C3', .key = kStorage, .name = L"04", .fallback = 1},
    {.page = Page::storage, .group = Text::sq_sense_group, .label = Text::sq_sense_bin, .picture = L'\xE74D', .shape = Shape::choice, .get = BinAge::get, .set = BinAge::set, .options = kAges},
    {.page = Page::storage, .group = Text::sq_sense_group, .label = Text::sq_sense_down, .picture = L'\xE896', .shape = Shape::choice, .get = DownloadsAge::get, .set = DownloadsAge::set, .options = kAges},

    {.page = Page::multitask, .group = Text::sq_snap_group, .label = Text::sq_snap, .picture = L'\xE90D', .get = spi_get<SPI_GETWINARRANGING>, .set = spi_set<SPI_SETWINARRANGING>},
    {.page = Page::multitask, .group = Text::sq_snap_group, .label = Text::sq_snap_assist, .picture = L'\xE8A9', .key = kAdvanced, .name = L"SnapAssist", .fallback = 1},
    {.page = Page::multitask, .group = Text::sq_snap_group, .label = Text::sq_snap_flyout, .picture = L'\xE922', .key = kAdvanced, .name = L"EnableSnapAssistFlyout", .fallback = 1},
    {.page = Page::multitask, .group = Text::sq_snap_group, .label = Text::sq_snap_bar, .picture = L'\xE898', .key = kAdvanced, .name = L"EnableSnapBar", .fallback = 1},
    {.page = Page::multitask, .group = Text::sq_snap_group, .label = Text::sq_shake, .picture = L'\xE921', .key = kAdvanced, .name = L"DisallowShaking", .on = 0, .off = 1, .fallback = 1},
    {.page = Page::multitask, .group = Text::sq_alttab_group, .label = Text::sq_tabs, .picture = L'\xE7C4', .shape = Shape::choice, .key = kAdvanced, .name = L"MultiTaskingAltTabFilter", .fallback = 3, .options = kTabs},
    {.page = Page::multitask, .group = Text::sq_alttab_group, .label = Text::sq_vd_tab, .picture = L'\xE8A9', .key = kAdvanced, .name = L"VirtualDesktopAltTabFilter", .on = 0, .off = 1, .fallback = 1},
    {.page = Page::multitask, .group = Text::sq_alttab_group, .label = Text::sq_vd_bar, .picture = L'\xE90E', .key = kAdvanced, .name = L"VirtualDesktopTaskbarFilter", .on = 0, .off = 1, .fallback = 1},
    {.page = Page::multitask, .group = Text::sq_clip_group, .label = Text::sq_clip, .picture = L'\xE77F', .key = L"Software\\Microsoft\\Clipboard", .name = L"EnableClipboardHistory", .hint = Text::sq_clip_hint},

    {.page = Page::mouse, .group = Text::sq_mouse_group, .label = Text::sq_m_speed, .picture = L'\xE962', .shape = Shape::level, .get = spi_number<SPI_GETMOUSESPEED>, .set = [](int speed) { return outcome(SystemParametersInfoW(SPI_SETMOUSESPEED, 0, reinterpret_cast<void*>(static_cast<INT_PTR>(speed)), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE)); }, .low = 1, .high = 20},
    {.page = Page::mouse, .group = Text::sq_mouse_group, .label = Text::sq_m_accel, .picture = L'\xE8B0', .get = get_precision, .set = set_precision, .hint = Text::sq_m_accel_hint},
    {.page = Page::mouse, .group = Text::sq_mouse_group, .label = Text::sq_m_main, .picture = L'\xE962', .shape = Shape::choice, .get = []() -> std::optional<int> { return GetSystemMetrics(SM_SWAPBUTTON) != 0 ? 1 : 0; }, .set = spi_set<SPI_SETMOUSEBUTTONSWAP>, .options = kSides},
    {.page = Page::mouse, .group = Text::sq_mouse_group, .label = Text::sq_m_double, .picture = L'\xE8B0', .shape = Shape::level, .get = get_double_click, .set = set_double_click, .low = 0, .high = kSlowest - kQuickest},
    {.page = Page::mouse, .group = Text::sq_wheel_group, .label = Text::sq_w_lines, .picture = L'\xE8CB', .shape = Shape::choice, .get = spi_number<SPI_GETWHEELSCROLLLINES>, .set = [](int lines) { return outcome(SystemParametersInfoW(SPI_SETWHEELSCROLLLINES, static_cast<UINT>(lines), nullptr, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE)); }, .options = kLines},
    {.page = Page::mouse, .group = Text::sq_wheel_group, .label = Text::sq_w_inactive, .picture = L'\xE8A9', .get = get_routing, .set = set_routing},
    {.page = Page::mouse, .group = Text::sq_pointer_group, .label = Text::sq_p_trail, .picture = L'\xE8B0', .shape = Shape::choice, .get = [] { return mapped(spi_number<SPI_GETMOUSETRAILS>(), [](int trail) { return trail <= 1 ? 0 : trail; }); }, .set = [](int trail) { return outcome(SystemParametersInfoW(SPI_SETMOUSETRAILS, static_cast<UINT>(trail), nullptr, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE)); }, .options = kTrails},
    {.page = Page::mouse, .group = Text::sq_pointer_group, .label = Text::sq_p_hide, .picture = L'\xE765', .get = spi_get<SPI_GETMOUSEVANISH>, .set = spi_set<SPI_SETMOUSEVANISH>},
    {.page = Page::mouse, .group = Text::sq_pointer_group, .label = Text::sq_p_find, .picture = L'\xE81D', .get = spi_get<SPI_GETMOUSESONAR>, .set = spi_set<SPI_SETMOUSESONAR>},
    {.page = Page::mouse, .group = Text::sq_pointer_group, .label = Text::sq_p_shadow, .picture = L'\xE8B0', .get = spi_get<SPI_GETCURSORSHADOW>, .set = spi_set<SPI_SETCURSORSHADOW>},
    {.page = Page::mouse, .group = Text::sq_pointer_group, .label = Text::sq_p_jump, .picture = L'\xE8B0', .get = spi_get<SPI_GETSNAPTODEFBUTTON>, .set = spi_set<SPI_SETSNAPTODEFBUTTON>},
    {.page = Page::mouse, .group = Text::sq_pointer_group, .label = Text::sq_p_size, .picture = L'\xE8B3', .shape = Shape::level, .get = get_pointer_size, .set = set_pointer_size, .low = 1, .high = kPointerSizes},
    {.page = Page::mouse, .group = Text::sq_pointer_group, .label = Text::sq_p_colour, .picture = L'\xE790', .shape = Shape::choice, .get = get_pointer_colour, .set = set_pointer_colour, .options = kPointerColours},
    {Page::mouse, Text::sq_pad_group, Text::sq_t_tap, L'\xEFA5', Shape::toggle, WINCPP_PAD(tapEnabled)},
    {Page::mouse, Text::sq_pad_group, Text::sq_t_two, L'\xEFA5', Shape::toggle, WINCPP_PAD(twoFingerTapEnabled)},
    {Page::mouse, Text::sq_pad_group, Text::sq_t_drag, L'\xEFA5', Shape::toggle, WINCPP_PAD(tapAndDragEnabled)},
    {Page::mouse, Text::sq_pad_group, Text::sq_t_scroll, L'\xEFA5', Shape::toggle, WINCPP_PAD(panEnabled)},
    {Page::mouse, Text::sq_pad_group, Text::sq_t_down, L'\xEFA5', Shape::toggle, WINCPP_PAD(scrollDirectionReversed)},
    {Page::mouse, Text::sq_pad_group, Text::sq_t_zoom, L'\xEFA5', Shape::toggle, WINCPP_PAD(zoomEnabled)},
    {Page::mouse, Text::sq_pad_group, Text::sq_t_mouse, L'\xEFA5', Shape::toggle, WINCPP_PAD(allowActiveWhenMousePresent)},
    {.page = Page::mouse, .group = Text::sq_pad_group, .label = Text::sq_t_sense, .picture = L'\xEFA5', .shape = Shape::choice, .get = get_sensitivity, .set = set_sensitivity, .options = kSensitivity},

    {.page = Page::keyboard, .group = Text::set_keyboard, .label = Text::sq_k_delay, .picture = L'\xE765', .shape = Shape::choice, .get = spi_number<SPI_GETKEYBOARDDELAY>, .set = spi_set<SPI_SETKEYBOARDDELAY>, .options = kDelays},
    {.page = Page::keyboard, .group = Text::set_keyboard, .label = Text::sq_k_rate, .picture = L'\xE765', .shape = Shape::level, .get = spi_number<SPI_GETKEYBOARDSPEED>, .set = spi_set<SPI_SETKEYBOARDSPEED>, .low = 0, .high = 31},
    {.page = Page::keyboard, .group = Text::set_keyboard, .label = Text::sq_k_num, .picture = L'\xE765', .get = get_num_lock, .set = set_num_lock},
    {.page = Page::keyboard, .group = Text::set_keyboard, .label = Text::sq_k_cues, .picture = L'\xE8D2', .get = spi_get<SPI_GETKEYBOARDCUES>, .set = spi_set<SPI_SETKEYBOARDCUES>},
    {.page = Page::keyboard, .group = Text::set_keyboard, .label = Text::sq_k_print, .picture = L'\xE8C6', .key = kKeyboardKey, .name = L"PrintScreenKeyForSnippingEnabled", .fallback = 1},
    {.page = Page::keyboard, .group = Text::sq_typing_group, .label = Text::sq_k_predict, .picture = L'\xE8F2', .key = kInput, .name = L"EnableHwkbTextPrediction"},
    {.page = Page::keyboard, .group = Text::sq_typing_group, .label = Text::sq_k_correct, .picture = L'\xE73E', .key = kInput, .name = L"EnableHwkbAutocorrection"},
    {.page = Page::keyboard, .group = Text::sq_typing_group, .label = Text::sq_k_several, .picture = L'\xF2B7', .key = kInput, .name = L"MultilingualEnabled"},
    {.page = Page::keyboard, .group = Text::sq_caret_group, .label = Text::sq_caret_width, .picture = L'\xE8D2', .shape = Shape::choice, .get = spi_number<SPI_GETCARETWIDTH>, .set = spi_set<SPI_SETCARETWIDTH>, .options = kWidths},
    {.page = Page::keyboard, .group = Text::sq_caret_group, .label = Text::sq_caret_blink, .picture = L'\xE8D2', .shape = Shape::choice, .get = get_blink, .set = set_blink, .options = kBlinks},

    {.page = Page::printers, .group = Text::sq_auto_group, .label = Text::sq_autoplay, .picture = L'\xE88E', .key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoplayHandlers", .name = L"DisableAutoplay", .on = 0, .off = 1, .hint = Text::sq_autoplay_hint},
    {.page = Page::printers, .group = Text::sq_auto_group, .label = Text::sq_print_last, .picture = L'\xE749', .key = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Windows", .name = L"LegacyDefaultPrinterMode", .on = 0, .off = 1},

    {.page = Page::printers, .group = Text::sq_usb_group, .label = Text::sq_usb_errors, .picture = L'\xE88E', .key = kUsb, .name = L"NotifyOnUsbErrors", .fallback = 1},
    {.page = Page::printers, .group = Text::sq_usb_group, .label = Text::sq_usb_slow, .picture = L'\xE83E', .key = kUsb, .name = L"NotifyOnWeakCharger", .fallback = 1},
    {.page = Page::bluetooth, .group = Text::sq_near_group, .label = Text::sq_near, .picture = L'\xE72D', .shape = Shape::choice, .key = L"Software\\Microsoft\\Windows\\CurrentVersion\\CDP", .name = L"NearShareChannelUserAuthzPolicy", .options = kNear, .hint = Text::sq_near_hint},
    {.page = Page::display, .group = Text::sq_video_group, .label = Text::sq_video, .picture = L'\xE714', .key = L"Software\\Microsoft\\Windows\\CurrentVersion\\VideoSettings", .name = L"EnableAutoEnhanceDuringPlayback", .fallback = 1, .hint = Text::sq_video_hint},
    {.page = Page::programs, .group = Text::sq_lists_group, .label = Text::sq_endings, .picture = L'\xE8AC', .key = kAdvanced, .name = L"HideFileExt", .on = 0, .off = 1, .fallback = 1, .hint = Text::sq_lists_hint},
    {.page = Page::programs, .group = Text::sq_lists_group, .label = Text::sq_hidden, .picture = L'\xE7B3', .key = kAdvanced, .name = L"Hidden", .on = 1, .off = 2, .fallback = 2, .hint = Text::sq_lists_hint},
    {.page = Page::personalization, .group = Text::sq_colour_group, .label = Text::sq_accent_bars, .picture = L'\xE737', .key = L"Software\\Microsoft\\Windows\\DWM", .name = L"ColorPrevalence"},
    {.page = Page::personalization, .group = Text::sq_lock_group, .label = Text::sq_lock_tips, .picture = L'\xE82F', .key = kContent, .name = L"RotatingLockScreenOverlayEnabled", .fallback = 1},
    {.page = Page::personalization, .group = Text::sq_effects_group, .label = Text::sq_animations, .picture = L'\xE916', .get = spi_get<SPI_GETCLIENTAREAANIMATION>, .set = spi_set<SPI_SETCLIENTAREAANIMATION>},
    {.page = Page::personalization, .group = Text::sq_effects_group, .label = Text::sq_fx_shadow, .picture = L'\xE7FB', .get = spi_get<SPI_GETDROPSHADOW>, .set = spi_set<SPI_SETDROPSHADOW>},
    {.page = Page::personalization, .group = Text::sq_effects_group, .label = Text::sq_fx_drag, .picture = L'\xE7C2', .get = spi_get<SPI_GETDRAGFULLWINDOWS>, .set = spi_set<SPI_SETDRAGFULLWINDOWS>},
    {.page = Page::personalization, .group = Text::sq_effects_group, .label = Text::sq_fx_fonts, .picture = L'\xE8D2', .get = spi_get<SPI_GETFONTSMOOTHING>, .set = spi_set<SPI_SETFONTSMOOTHING>},
    {.page = Page::personalization, .group = Text::sq_effects_group, .label = Text::sq_fx_lists, .picture = L'\xEA37', .get = spi_get<SPI_GETLISTBOXSMOOTHSCROLLING>, .set = spi_set<SPI_SETLISTBOXSMOOTHSCROLLING>},

    {.page = Page::personalization, .group = Text::sq_saver_group, .label = Text::sq_saver, .picture = L'\xE7F4', .shape = Shape::choice, .get = get_saver, .set = set_saver, .options = kSaverNames},
    {.page = Page::personalization, .group = Text::sq_saver_group, .label = Text::sq_saver_wait, .picture = L'\xE916', .shape = Shape::choice, .get = with_saver<spi_number<SPI_GETSCREENSAVETIMEOUT>>, .set = spi_set<SPI_SETSCREENSAVETIMEOUT>, .options = kSaverTimes},
    {.page = Page::personalization, .group = Text::sq_saver_group, .label = Text::sq_saver_lock, .picture = L'\xE72E', .get = with_saver<spi_get<SPI_GETSCREENSAVESECURE>>, .set = spi_set<SPI_SETSCREENSAVESECURE>},
    {.page = Page::personalization, .group = Text::sq_light_group, .label = Text::sq_light, .picture = L'\xE781', .get = get_light<kLightOn>, .set = set_light<kLightOn>, .hint = Text::sq_light_hint},
    {.page = Page::personalization, .group = Text::sq_light_group, .label = Text::sq_light_level, .picture = L'\xE706', .shape = Shape::level, .get = get_light<kLightLevel>, .set = set_light<kLightLevel>, .high = 100},
    {.page = Page::personalization, .group = Text::sq_light_group, .label = Text::sq_light_accent, .picture = L'\xE790', .get = get_light<kLightAccent>, .set = set_light<kLightAccent>},
    {.page = Page::accounts, .group = Text::sq_signin, .label = Text::sq_dynamic, .picture = L'\xE8EA', .key = kWinlogon, .name = L"EnableGoodbye", .hint = Text::sq_dynamic_hint},
    {.page = Page::accounts, .group = Text::sq_signin, .label = Text::sq_restart_apps, .picture = L'\xE777', .key = kWinlogon, .name = L"RestartApps"},

    {.page = Page::gaming, .group = Text::set_gaming, .label = Text::sq_game_mode, .picture = L'\xE7FC', .key = kGameBar, .name = L"AutoGameModeEnabled", .fallback = 1, .hint = Text::sq_game_mode_hint},
    {.page = Page::gaming, .group = Text::set_gaming, .label = Text::sq_game_button, .picture = L'\xE7FC', .key = kGameBar, .name = L"UseNexusForGameBarEnabled", .fallback = 1},
    {.page = Page::gaming, .group = Text::set_gaming, .label = Text::sq_game_rec, .picture = L'\xE7C8', .get = get_recording, .set = set_recording, .hint = Text::sq_game_rec_hint},
    {.page = Page::gaming, .group = Text::sq_gfx_group, .label = Text::sq_windowed, .picture = L'\xE737', .get = directx_get<kWindowed, 0>, .set = directx_set<kWindowed>, .hint = Text::sq_windowed_hint},
    {.page = Page::gaming, .group = Text::sq_gfx_group, .label = Text::sq_variable, .picture = L'\xE916', .get = directx_get<kVariable, 0>, .set = directx_set<kVariable>, .hint = Text::sq_variable_hint},
    {.page = Page::gaming, .group = Text::sq_gfx_group, .label = Text::sq_auto_hdr, .picture = L'\xE706', .get = directx_get<kAutoHdr, 0>, .set = directx_set<kAutoHdr>, .hint = Text::sq_auto_hdr_hint},

    {.page = Page::access, .group = Text::sq_see_group, .label = Text::sq_text_size, .picture = L'\xE8E9', .shape = Shape::choice, .key = L"Software\\Microsoft\\Accessibility", .name = L"TextScaleFactor", .fallback = 100, .options = kSizes, .hint = Text::sq_text_size_hint},
    {.page = Page::access, .group = Text::sq_see_group, .label = Text::sq_contrast, .picture = L'\xE7A1', .get = Contrast::get, .set = Contrast::set},
    {.page = Page::access, .group = Text::sq_see_group, .label = Text::sq_animations, .picture = L'\xE916', .get = spi_get<SPI_GETCLIENTAREAANIMATION>, .set = spi_set<SPI_SETCLIENTAREAANIMATION>},
    {.page = Page::access, .group = Text::sq_see_group, .label = Text::set_transparency, .picture = L'\xE81E', .key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", .name = L"EnableTransparency", .fallback = 1},
    {.page = Page::access, .group = Text::sq_see_group, .label = Text::sq_scrollbars, .picture = L'\xE8CB', .key = L"Control Panel\\Accessibility", .name = L"DynamicScrollbars", .on = 0, .off = 1, .fallback = 1},
    {.page = Page::access, .group = Text::sq_hear_group, .label = Text::sq_mono, .picture = L'\xE7F6', .key = kSound, .name = L"AccessibilityMonoMixState", .hint = Text::sq_mono_hint},
    {.page = Page::access, .group = Text::sq_hear_group, .label = Text::sq_flash, .picture = L'\xE7F4', .get = get_flash, .set = set_flash},
    {.page = Page::access, .group = Text::sq_keys_group, .label = Text::sq_sticky, .picture = L'\xE765', .get = Sticky::get, .set = Sticky::set, .hint = Text::sq_sticky_hint},
    {.page = Page::access, .group = Text::sq_keys_group, .label = Text::sq_filter, .picture = L'\xE765', .get = Filter::get, .set = Filter::set, .hint = Text::sq_filter_hint},
    {.page = Page::access, .group = Text::sq_keys_group, .label = Text::sq_toggle, .picture = L'\xE767', .get = Toggle::get, .set = Toggle::set, .hint = Text::sq_toggle_hint},
    {.page = Page::access, .group = Text::sq_keys_group, .label = Text::sq_mousekeys, .picture = L'\xE8EF', .get = MouseByKeys::get, .set = MouseByKeys::set, .hint = Text::sq_mousekeys_hint},

    {.page = Page::privacy, .group = Text::sq_general, .label = Text::sq_ad, .picture = L'\xE8EC', .key = L"Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo", .name = L"Enabled", .fallback = 1, .hint = Text::sq_ad_hint},
    {.page = Page::privacy, .group = Text::sq_general, .label = Text::sq_tailored, .picture = L'\xE9D9', .key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Privacy", .name = L"TailoredExperiencesWithDiagnosticDataEnabled", .fallback = 1},
    {.page = Page::privacy, .group = Text::sq_general, .label = Text::sq_languages, .picture = L'\xF2B7', .key = L"Control Panel\\International\\User Profile", .name = L"HttpAcceptLanguageOptOut", .on = 0, .off = 1, .hint = Text::sq_languages_hint},
    {.page = Page::privacy, .group = Text::sq_general, .label = Text::sq_track, .picture = L'\xE81C', .key = kAdvanced, .name = L"Start_TrackProgs", .fallback = 1},
    {.page = Page::privacy, .group = Text::sq_general, .label = Text::sq_suggest, .picture = L'\xE82F', .get = get_suggested, .set = set_suggested},
    {.page = Page::privacy, .group = Text::sq_general, .label = Text::sq_silent, .picture = L'\xE896', .key = kContent, .name = L"SilentInstalledAppsEnabled", .fallback = 1},
    {.page = Page::privacy, .group = Text::sq_general, .label = Text::sq_learn, .picture = L'\xE8D3', .get = get_learning, .set = set_learning},
    {.page = Page::privacy, .group = Text::sq_general, .label = Text::sq_speech, .picture = L'\xE720', .key = L"Software\\Microsoft\\Speech_OneCore\\Settings\\OnlineSpeechPrivacy", .name = L"HasAccepted"},
    {.page = Page::privacy, .group = Text::sq_general, .label = Text::sq_feedback, .picture = L'\xE939', .get = get_feedback, .set = set_feedback},
    {.page = Page::privacy, .group = Text::sq_search_group, .label = Text::sq_safe, .picture = L'\xEA18', .shape = Shape::choice, .key = kSearch, .name = L"SafeSearchMode", .fallback = 1, .options = kSafe},
    {.page = Page::privacy, .group = Text::sq_search_group, .label = Text::sq_search_own, .picture = L'\xE77B', .key = kSearch, .name = L"IsMSACloudSearchEnabled", .fallback = 1},
    {.page = Page::privacy, .group = Text::sq_search_group, .label = Text::sq_search_work, .picture = L'\xE821', .key = kSearch, .name = L"IsAADCloudSearchEnabled", .fallback = 1},
    {.page = Page::privacy, .group = Text::sq_search_group, .label = Text::sq_search_past, .picture = L'\xE81C', .key = kSearch, .name = L"IsDeviceSearchHistoryEnabled", .fallback = 1},
};

/// A list's value, a switch as 0 or 1, a level as its number.
std::optional<int> value_of(const Quick& q) {
    if (q.key == nullptr) {
        return q.get();
    }
    const int stored = static_cast<int>(user_number(q.key, q.name).value_or(static_cast<std::uint32_t>(q.fallback)));
    return q.shape == Shape::toggle ? (stored == q.on ? 1 : 0) : stored;
}

unsigned long store(const Quick& q, int value) {
    const unsigned long code = q.key != nullptr ? set_user_number(q.key, q.name, static_cast<std::uint32_t>(q.shape != Shape::toggle ? value : value != 0 ? q.on : q.off)) : q.set(value);
    if (code == ERROR_SUCCESS && q.shape != Shape::level && value_of(q) != value) {
        return ERROR_NOT_SUPPORTED; // some of the calls say yes and do nothing: better to say so than to show a switch that springs back
    }
    return code;
}

} // namespace

std::optional<std::wstring> user_text(const std::wstring& key, const wchar_t* name) {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes > 1U << 20U) {
        return std::nullopt;
    }
    std::wstring out(bytes / sizeof(wchar_t) + 1, L'\0');
    bytes = static_cast<DWORD>(out.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_SZ, nullptr, out.data(), &bytes) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    out.resize(wcsnlen(out.c_str(), out.size()));
    return out;
}

unsigned long set_user_text(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    return static_cast<unsigned long>(RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))));
}

std::wstring option_name(const Option& option) {
    return option.days ? tf<Text::sq_days>(option.value) : option.text ? std::wstring(t(*option.text)) : std::wstring(option.plain != nullptr ? option.plain : L"");
}

std::size_t quick_count() noexcept {
    return std::size(kQuick);
}

std::wstring quick_name(std::size_t index) {
    return index < std::size(kQuick) ? std::wstring(t(kQuick[index].label)) : std::wstring();
}

std::vector<QuickPlace> quick_places() {
    std::vector<QuickPlace> out;
    for (const Quick& q : kQuick) {
        out.push_back({q.label, q.page});
    }
    return out;
}

std::vector<Row> quick_rows(Page page, unsigned first) {
    std::vector<Row> rows;
    std::optional<Text> group;
    for (std::size_t i = 0; i < std::size(kQuick); ++i) {
        const Quick& q = kQuick[i];
        if (q.page != page) {
            continue;
        }
        const auto now = value_of(q);
        if (!now) {
            continue; // not on this PC
        }
        if (group != q.group) {
            group = q.group;
            rows.push_back({RowKind::header, std::wstring(t(q.group))});
        }
        Row row;
        row.kind = q.shape == Shape::toggle ? RowKind::toggle : q.shape == Shape::choice ? RowKind::choice : RowKind::slider;
        row.label = t(q.label);
        row.on = *now != 0;
        row.id = first + static_cast<unsigned>(i);
        row.picture = q.picture;
        row.combo = q.shape == Shape::choice;
        if (q.hint) {
            row.hint = t(*q.hint);
        }
        if (q.shape == Shape::choice) {
            const auto found = std::find_if(q.options.begin(), q.options.end(), [&now](const Option& option) { return option.value == *now; });
            row.value = found != q.options.end() ? option_name(*found) : *now < 0 ? L"?" : std::to_wstring(*now); // set elsewhere to something else
        } else if (q.shape == Shape::level) {
            const auto range = static_cast<float>(q.high - q.low);
            row.level = std::clamp(static_cast<float>(*now - q.low) / range, 0.0F, 1.0F);
            row.step = std::max(1.0F / range, 0.02F);
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

unsigned long quick_clicked(std::size_t index, void* owner_window, int x, int y) {
    if (index >= std::size(kQuick)) {
        return ERROR_INVALID_PARAMETER;
    }
    const Quick& q = kQuick[index];
    const auto now = value_of(q);
    if (!now) {
        return ERROR_NOT_SUPPORTED;
    }
    if (q.shape == Shape::toggle) {
        return store(q, *now != 0 ? 0 : 1);
    }
    if (q.shape == Shape::level) {
        return ERROR_SUCCESS;
    }
    std::vector<std::wstring> names;
    std::optional<std::size_t> current;
    for (const Option& option : q.options) {
        if (option.value == *now) {
            current = names.size();
        }
        names.push_back(option_name(option));
    }
    const auto picked = ui::pick(static_cast<HWND>(owner_window), names, current, x, y);
    return picked && picked != current ? store(q, q.options[*picked].value) : ERROR_SUCCESS;
}

unsigned long quick_slid(std::size_t index, float level) {
    if (index >= std::size(kQuick) || kQuick[index].shape != Shape::level) {
        return ERROR_INVALID_PARAMETER;
    }
    const Quick& q = kQuick[index];
    const int value = q.low + static_cast<int>(std::lround(std::clamp(level, 0.0F, 1.0F) * static_cast<float>(q.high - q.low)));
    return value_of(q) == value ? ERROR_SUCCESS : store(q, value);
}

} // namespace wincpp::settings
