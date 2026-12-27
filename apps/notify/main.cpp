// wincpp-notify <title> <text…> [--open <file or link>] shows a card in the screen corner and records it;
// wincpp-notify alone opens the notification centre. "Do not disturb" there keeps the record and shows nothing.
// Windows shows the notifications of Store and newer programs itself; the centre lists them with ours. `--tray <program> <title>
// <text>` is the taskbar asking for the card of a tray icon's notification.
#include <string>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

#include "history.h"
#include "notify.h"

#include <shellapi.h>

namespace wincpp::notify {

std::optional<std::filesystem::path> history_file() {
    wchar_t local[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return std::nullopt;
    }
    return std::filesystem::path(local) / L"WinCpp" / L"notifications.tsv";
}

std::optional<std::filesystem::path> quiet_flag() {
    auto file = history_file();
    if (file) {
        file->replace_filename(L"notifications.quiet");
    }
    return file;
}

bool quiet() {
    const auto flag = quiet_flag();
    return flag && GetFileAttributesW(flag->c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring stamp(int days_back) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    if (days_back != 0) {
        FILETIME ft{};
        if (SystemTimeToFileTime(&now, &ft)) {
            ULARGE_INTEGER ticks{};
            ticks.LowPart = ft.dwLowDateTime;
            ticks.HighPart = ft.dwHighDateTime;
            ticks.QuadPart -= 864'000'000'000ULL * static_cast<unsigned>(days_back);
            ft.dwLowDateTime = ticks.LowPart;
            ft.dwHighDateTime = ticks.HighPart;
            FileTimeToSystemTime(&ft, &now);
        }
    }
    wchar_t out[32];
    swprintf_s(out, L"%04u-%02u-%02u %02u:%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute);
    return out;
}

std::wstring stamp_of(const FILETIME& at) {
    SYSTEMTIME utc{};
    SYSTEMTIME local{};
    if (!FileTimeToSystemTime(&at, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) {
        return {};
    }
    wchar_t out[32];
    swprintf_s(out, L"%04u-%02u-%02u %02u:%02u", local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute);
    return out;
}

void open_target(HWND owner, const std::wstring& target) {
    ShellExecuteW(owner, L"open", target.c_str(), nullptr, nullptr, SW_SHOW);
}

bool motion() {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return on != FALSE;
}

ui::Colour card_colour() {
    const ui::Palette& p = ui::palette();
    return ui::mix(p.bg, p.text, 0.06F);
}

bool inside(const RECT& r, POINT at) noexcept {
    return at.x >= r.left && at.x < r.right && at.y >= r.top && at.y < r.bottom;
}

void track_leave(HWND h) {
    TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
    TrackMouseEvent(&track);
}

void paragraph(HDC dc, std::wstring_view s, RECT r, ui::Colour colour) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, colour);
    DrawTextW(dc, s.data(), static_cast<int>(s.size()), &r, DT_LEFT | DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS | DT_NOPREFIX);
}

namespace {

/// Adds the line at the end of the history. Appending is one write, so two notifications at once both stay whole.
void record(const std::wstring& text) {
    const auto file = history_file();
    if (!file) {
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(file->parent_path(), ec);
    const wil::unique_hfile out(CreateFileW(file->c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!out) {
        return;
    }
    const std::string bytes = to_utf8(text);
    DWORD written = 0;
    WriteFile(out.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
}

std::vector<std::wstring> arguments() {
    std::vector<std::wstring> out;
    int count = 0;
    const wil::unique_hlocal_ptr<PWSTR[]> argv(CommandLineToArgvW(GetCommandLineW(), &count));
    for (int i = 1; argv && i < count; ++i) {
        out.emplace_back(argv[i]);
    }
    return out;
}

} // namespace

} // namespace wincpp::notify

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    using namespace wincpp;
    apply_configured_language();
    const std::vector<std::wstring> args = notify::arguments();
    if (args.empty()) {
        return notify::show_centre();
    }
    if (args[0] == L"--tray" && args.size() == 4) { // all that follows is another program's text: nothing in it is an option
        const std::wstring app = notify::program_name(args[1]);
        notify::record(notify::line(notify::stamp(), notify::headed(app, args[2]), args[3], L""));
        return notify::quiet() ? 0 : notify::show_card(args[2].empty() ? app : args[2], args[3], std::nullopt, app);
    }
    const notify::Request request = notify::split_open(std::span(args).subspan(1));
    notify::record(notify::line(notify::stamp(), args[0], request.text, request.open.value_or(L"")));
    return notify::quiet() ? 0 : notify::show_card(args[0], request.text, request.open);
}
