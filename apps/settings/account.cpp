#define SECURITY_WIN32 // before windows.h: secext.h asks for it
#include "account.h"

#include <algorithm>
#include <memory>
#include <string>

#include <wincpp/ui/ui.h>

#include <objidl.h> // gdiplus.h needs it
#include <sspi.h> // these two, not security.h: this folder has one of its own
#include <secext.h>

#include <sddl.h>
#include <wil/resource.h>
#include <wil/token_helpers.h>

namespace Gdiplus { // gdiplus.h uses the min and max macros, which NOMINMAX takes away
using std::max;
using std::min;
} // namespace Gdiplus
#include <gdiplus.h>

using namespace wincpp::ui;

namespace wincpp::settings {

namespace {

struct Account {
    std::wstring name;
    std::unique_ptr<Gdiplus::Bitmap> picture; // null: none is set
};

/// The name the account shows, else the one it signs in with.
std::wstring account_name() {
    wchar_t name[256] = {};
    ULONG size = 256;
    if (GetUserNameExW(NameDisplay, name, &size) != FALSE && name[0] != L'\0') {
        return name;
    }
    DWORD length = 256;
    return GetUserNameW(name, &length) != FALSE ? name : L"";
}

/// Windows keeps the picture in a dozen sizes and writes down where, under the account's id.
std::wstring picture_file() {
    wil::unique_tokeninfo_ptr<TOKEN_USER> user;
    wil::unique_hlocal_string sid;
    if (FAILED(wil::get_token_information_nothrow(user, GetCurrentProcessToken())) || ConvertSidToStringSidW(user->User.Sid, &sid) == FALSE) {
        return {};
    }
    const std::wstring key = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\") + sid.get();
    wchar_t file[MAX_PATH] = {};
    DWORD bytes = sizeof(file);
    return RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Image192", RRF_RT_REG_SZ, nullptr, file, &bytes) == ERROR_SUCCESS ? file : L"";
}

const Account& account() {
    static const Account read = [] {
        Account a;
        a.name = account_name();
        ULONG_PTR token = 0; // GDI+ stays for the program's life, as in ui.cpp
        const Gdiplus::GdiplusStartupInput input;
        if (const std::wstring file = picture_file(); !file.empty() && Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok) {
            a.picture = std::make_unique<Gdiplus::Bitmap>(file.c_str());
            if (a.picture->GetLastStatus() != Gdiplus::Ok || a.picture->GetWidth() == 0) {
                a.picture.reset();
            }
        }
        return a;
    }();
    return read;
}

} // namespace

void draw_account(HDC dc, const RECT& box) {
    const Palette& p = palette();
    const Account& who = account();
    const int size = box.bottom - box.top;
    if (who.picture) {
        // the circle is filled with the picture: a clip region would have hard edges
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        const auto scale = static_cast<float>(size) / static_cast<float>(who.picture->GetWidth());
        Gdiplus::TextureBrush brush(who.picture.get(), Gdiplus::WrapModeClamp);
        brush.TranslateTransform(static_cast<float>(box.left), static_cast<float>(box.top));
        brush.ScaleTransform(scale, scale);
        g.FillEllipse(&brush, static_cast<float>(box.left), static_cast<float>(box.top), static_cast<float>(size) - 1.0F, static_cast<float>(size) - 1.0F);
    } else {
        round_rect(dc, {box.left, box.top, box.left + size, box.bottom}, size, p.active, p.line);
        glyph(dc, L"\xE77B", {box.left, box.top, box.left + size, box.bottom}, p.text, 16);
    }
    const wil::unique_hfont strong = make_font(font_face(current_style()), 10, FW_SEMIBOLD);
    const auto old = wil::SelectObject(dc, strong.get());
    label(dc, who.name, {box.left + size + px(12), box.top, box.right, box.bottom}, p.text, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
}

} // namespace wincpp::settings
