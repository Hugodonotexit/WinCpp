#include "inputs.h"

#include <array>

#include <imm.h>
#include <msctf.h>
#include <shlwapi.h>

#include <wil/com.h>
#include <wil/resource.h>

namespace wincpp::taskbar::inputs {

namespace {

constexpr UINT kAnswerMs = 50;
constexpr WPARAM kGetMode = 0x0001, kSetMode = 0x0002, kGetOpen = 0x0005, kSetOpen = 0x0006; // IMC_* of WM_IME_CONTROL

std::wstring locale_text(LANGID language, LCTYPE what) {
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {}, text[128] = {};
    if (LCIDToLocaleName(MAKELCID(language, SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0) == 0 || GetLocaleInfoEx(name, what, text, 128) == 0) {
        return {};
    }
    return text;
}

/// The window inside `top` that takes the typing, or `top`.
HWND focus_of(HWND top) {
    GUITHREADINFO info = {sizeof(info)};
    return GetGUIThreadInfo(GetWindowThreadProcessId(top, nullptr), &info) && info.hwndFocus != nullptr ? info.hwndFocus : top;
}

/// The window through which an input method of another program is asked and told.
HWND method_window(HWND top) {
    return top != nullptr ? ImmGetDefaultIMEWnd(focus_of(top)) : nullptr;
}

bool ask(HWND window, WPARAM what, LPARAM with, DWORD_PTR& answer) {
    return window != nullptr && SendMessageTimeoutW(window, WM_IME_CONTROL, what, with, SMTO_ABORTIFHUNG | SMTO_BLOCK, kAnswerMs, &answer) != 0;
}

bool writes_a_script(LANGID language) noexcept {
    const WORD primary = PRIMARYLANGID(language);
    return primary == LANG_CHINESE || primary == LANG_JAPANESE || primary == LANG_KOREAN;
}

/// The name of a keyboard layout as Windows' settings show it ("US", "German"); empty when the registry has none.
std::wstring layout_name(HKL layout) {
    constexpr wchar_t kLayouts[] = L"SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts";
    const WORD device = HIWORD(reinterpret_cast<ULONG_PTR>(layout));
    wchar_t id[16] = {};
    if ((device & 0xF000) == 0xF000) { // a layout that is not its language's first: found by its number
        wil::unique_hkey all;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kLayouts, 0, KEY_READ, &all) != ERROR_SUCCESS) {
            return {};
        }
        for (DWORD i = 0;; ++i) {
            wchar_t key[16] = {}, number[16] = {};
            DWORD length = 16, size = sizeof(number);
            if (RegEnumKeyExW(all.get(), i, key, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
                return {};
            }
            if (RegGetValueW(all.get(), key, L"Layout Id", RRF_RT_REG_SZ, nullptr, number, &size) == ERROR_SUCCESS && std::wcstoul(number, nullptr, 16) == (device & 0x0FFFu)) {
                wcscpy_s(id, key);
                break;
            }
        }
    } else {
        swprintf_s(id, L"%08X", static_cast<unsigned>(device != 0 ? device : LOWORD(reinterpret_cast<ULONG_PTR>(layout))));
    }
    const std::wstring key = std::wstring(kLayouts) + L'\\' + id;
    wchar_t text[256] = {}, shown[256] = {};
    DWORD size = sizeof(text);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Display Name", RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS &&
        SUCCEEDED(SHLoadIndirectString(text, shown, 256, nullptr)) && shown[0] != 0) {
        return shown;
    }
    size = sizeof(text);
    return RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Text", RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS ? std::wstring(text) : std::wstring();
}

std::wstring named(LANGID language, const std::wstring& what) {
    const std::wstring of = locale_text(language, LOCALE_SLOCALIZEDDISPLAYNAME);
    return of.empty() ? what : what.empty() ? of : of + L" - " + what;
}

/// What GetKeyboardLayoutList knows: for a Windows whose text services do not answer.
std::vector<Method> plain_list() {
    std::vector<Method> out;
    std::array<HKL, 64> layouts = {};
    const int count = GetKeyboardLayoutList(static_cast<int>(layouts.size()), layouts.data());
    for (int i = 0; i < count; ++i) {
        const LANGID language = LOWORD(reinterpret_cast<ULONG_PTR>(layouts[static_cast<std::size_t>(i)]));
        out.push_back({named(language, layout_name(layouts[static_cast<std::size_t>(i)])), language, layouts[static_cast<std::size_t>(i)], {}, {}, false});
    }
    return out;
}

/// A layout of the user's that types `language`, for telling a window to change to it.
HKL layout_of(LANGID language) {
    std::array<HKL, 64> layouts = {};
    const int count = GetKeyboardLayoutList(static_cast<int>(layouts.size()), layouts.data());
    for (int i = 0; i < count; ++i) {
        if (LOWORD(reinterpret_cast<ULONG_PTR>(layouts[static_cast<std::size_t>(i)])) == language) {
            return layouts[static_cast<std::size_t>(i)];
        }
    }
    return nullptr;
}

/// Nothing where the text services were not there to ask (no COM on this thread, a Windows without them).
wil::com_ptr_nothrow<ITfInputProcessorProfileMgr> manager_of(const wil::com_ptr_nothrow<ITfInputProcessorProfiles>& profiles) {
    wil::com_ptr_nothrow<ITfInputProcessorProfileMgr> out;
    if (profiles) {
        (void)profiles->QueryInterface(IID_PPV_ARGS(&out));
    }
    return out;
}

} // namespace

Now now() {
    Now out;
    const HWND front = GetForegroundWindow();
    DWORD process = 0;
    const DWORD thread = front != nullptr ? GetWindowThreadProcessId(front, &process) : 0;
    if (thread == 0 || process == GetCurrentProcessId()) {
        return out;
    }
    out.target = front;
    out.layout = GetKeyboardLayout(thread);
    const LANGID language = LOWORD(reinterpret_cast<ULONG_PTR>(out.layout));
    out.language = locale_text(language, LOCALE_SISO639LANGNAME2);
    out.country = locale_text(language, LOCALE_SISO3166CTRYNAME);
    out.name = locale_text(language, LOCALE_SLOCALIZEDDISPLAYNAME);
    if (writes_a_script(language)) {
        const HWND method = method_window(front);
        DWORD_PTR open = 0, mode = 0;
        out.native = ask(method, kGetOpen, 0, open) && open != 0 && ask(method, kGetMode, 0, mode) && (mode & IME_CMODE_NATIVE) != 0;
    }
    return out;
}

std::vector<Method> list(const Now& at) {
    std::vector<Method> out;
    const LANGID typed = LOWORD(reinterpret_cast<ULONG_PTR>(at.layout));
    const auto profiles = wil::CoCreateInstanceNoThrow<ITfInputProcessorProfiles>(CLSID_TF_InputProcessorProfiles);
    const auto manager = manager_of(profiles);
    wil::com_ptr_nothrow<IEnumTfInputProcessorProfiles> all;
    if (manager && SUCCEEDED(manager->EnumProfiles(0, &all))) {
        TF_INPUTPROCESSORPROFILE one = {};
        ULONG got = 0;
        while (out.size() < 64 && all->Next(1, &one, &got) == S_OK && got == 1) {
            if (!IsEqualGUID(one.catid, GUID_TFCAT_TIP_KEYBOARD) || (one.dwFlags & TF_IPP_FLAG_ENABLED) == 0) {
                continue;
            }
            Method method;
            method.language = one.langid;
            if (one.dwProfileType == TF_PROFILETYPE_KEYBOARDLAYOUT) {
                method.layout = one.hkl;
                method.name = named(one.langid, layout_name(one.hkl));
            } else {
                method.service = one.clsid;
                method.profile = one.guidProfile;
                wil::unique_bstr description;
                const bool told = SUCCEEDED(profiles->GetLanguageProfileDescription(one.clsid, one.langid, one.guidProfile, &description)) && description;
                method.name = named(one.langid, told ? std::wstring(description.get()) : std::wstring());
            }
            out.push_back(std::move(method));
        }
    }
    if (out.empty()) {
        out = plain_list();
    }
    // the one in use: the layout itself, or where an input method types, the first of its language
    for (Method& method : out) {
        if (method.layout != nullptr && method.layout == at.layout) {
            method.current = true;
            return out;
        }
    }
    for (Method& method : out) {
        if (method.language == typed) {
            method.current = true;
            break;
        }
    }
    return out;
}

void use(const Method& method, HWND target) {
    if (const HKL layout = method.layout != nullptr ? method.layout : layout_of(method.language); layout != nullptr && target != nullptr) {
        PostMessageW(target, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(layout));
    }
    const auto profiles = wil::CoCreateInstanceNoThrow<ITfInputProcessorProfiles>(CLSID_TF_InputProcessorProfiles);
    if (const auto manager = manager_of(profiles)) {
        const bool layout = method.layout != nullptr;
        (void)manager->ActivateProfile(layout ? TF_PROFILETYPE_KEYBOARDLAYOUT : TF_PROFILETYPE_INPUTPROCESSOR, method.language, method.service, method.profile, method.layout,
            TF_IPPMF_FORSESSION | TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE);
    }
}

void set_native(HWND target, bool native) {
    const HWND method = method_window(target);
    DWORD_PTR mode = 0, done = 0;
    if (!ask(method, kGetMode, 0, mode)) {
        return;
    }
    if (native) {
        ask(method, kSetOpen, TRUE, done);
    }
    ask(method, kSetMode, static_cast<LPARAM>(native ? mode | IME_CMODE_NATIVE : mode & ~static_cast<DWORD_PTR>(IME_CMODE_NATIVE)), done);
}

} // namespace wincpp::taskbar::inputs
