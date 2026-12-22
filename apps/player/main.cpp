// wincpp-player: audio and video through Media Foundation (MFPlay), so whatever codecs Windows has. The playlist
// is the file's folder, or what was dropped or loaded from .m3u. Subtitles come from .srt files and show in a strip
// under the picture.
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include <mfplay.h>
#include <shellapi.h>
#include <wil/com.h>

#include "doc.h"
#include "media.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace pl = wincpp::player;
namespace fs = std::filesystem;

namespace {

constexpr UINT kVideoId = 1, kSeekId = 2, kOpen = 3, kPrevious = 4, kPlay = 5, kNext = 6, kVolumeId = 7, kTimeId = 8, kPlaylistId = 9, kSubtitleId = 10;
enum Command : UINT { kSaveList = 20, kFullScreen, kTogglePlaylist, kLoadSubtitles, kNoSubtitles, kLeaveFullScreen, kRateFirst = 30 };
constexpr std::wstring_view kFilter = L"Media|*.mp3;*.wav;*.wma;*.m4a;*.aac;*.flac;*.ogg;*.opus;*.mp4;*.m4v;*.mkv;*.avi;*.wmv;*.mov;*.webm;*.3gp;*.m3u;*.m3u8|*.*|*.*|";
constexpr std::uintmax_t kTextLimit = 4U << 20; // a subtitle or playlist file larger than this is not one

struct Full {
    RECT window{};
    HMENU menu = nullptr;
};

struct State {
    HWND main = nullptr, video = nullptr, seek = nullptr, open = nullptr, previous = nullptr, play = nullptr, next = nullptr, volume = nullptr, time = nullptr,
         playlist = nullptr, subtitle = nullptr;
    wil::com_ptr<IMFPMediaPlayer> player;
    std::optional<fs::path> file;
    std::vector<fs::path> list;
    std::vector<pl::Cue> cues;
    wil::unique_hfont subtitle_font;
    float rate = 1.0F;
    bool dragging = false;     // the seek bar is held
    bool list_shown = false;
    unsigned waiting = 0;      // timer ticks since a file was opened with nothing loaded yet
    std::optional<Full> full;  // what to come back to from full screen
};
State g;

float volume() {
    return static_cast<float>(SendMessageW(g.volume, TBM_GETPOS, 0, 0)) / 100.0F;
}

MFP_MEDIAPLAYER_STATE state() {
    MFP_MEDIAPLAYER_STATE s = MFP_MEDIAPLAYER_STATE_EMPTY;
    if (g.player) {
        (void)g.player->GetState(&s);
    }
    return s;
}

/// A position or duration of the player, 0 when it has none.
std::int64_t ticks(bool duration) {
    PROPVARIANT value;
    PropVariantInit(&value);
    const HRESULT hr = duration ? g.player->GetDuration(GUID_NULL, &value) : g.player->GetPosition(GUID_NULL, &value);
    // the position comes signed, the duration unsigned
    const std::int64_t out = FAILED(hr) ? 0 : value.vt == VT_I8 ? value.hVal.QuadPart : value.vt == VT_UI8 ? static_cast<std::int64_t>(value.uhVal.QuadPart) : 0;
    PropVariantClear(&value);
    return out;
}

void layout() {
    const SIZE c = client(g.main);
    const int width = static_cast<int>(c.cx), height = static_cast<int>(c.cy);
    const bool full = g.full.has_value();
    const int bar = full ? height : height - px(36) - px(28);
    const int side = g.list_shown && !full ? px(240) : 0;
    const int subs = g.cues.empty() ? 0 : px(full ? 110 : 56);
    place(g.video, 0, 0, width - side, bar - subs);
    place(g.subtitle, 0, bar - subs, width - side, subs);
    place(g.playlist, width - side, 0, side, bar);
    ShowWindow(g.playlist, side > 0 ? SW_SHOW : SW_HIDE);
    InvalidateRect(g.subtitle, nullptr, TRUE); // a static control keeps its old picture when only its width changes
    place(g.seek, 0, bar, width, px(28));
    int x = px(4);
    const std::pair<HWND, int> row[] = {{g.open, 80}, {g.previous, 40}, {g.play, 40}, {g.next, 40}, {g.volume, 130}, {g.time, 130}};
    for (const auto& [control, wide] : row) {
        place(control, x, bar + px(32) + (control == g.time ? px(6) : control == g.volume ? px(2) : 0), px(wide), px(28));
        x += px(wide + 4);
    }
    if (g.player) {
        (void)g.player->UpdateVideo();
    }
}

void set_list(std::vector<fs::path> files) {
    SendMessageW(g.playlist, LB_RESETCONTENT, 0, 0);
    for (const fs::path& f : files) {
        SendMessageW(g.playlist, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f.filename().c_str()));
    }
    g.list = std::move(files);
}

/// The media files of the file's folder, sorted by name.
std::vector<fs::path> folder_of(const fs::path& file) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (fs::directory_iterator it(file.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        if (pl::is_media(it->path())) {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b) { return lstrcmpiW(a.c_str(), b.c_str()) < 0; });
    return files;
}

/// A small text file in whatever encoding it has; nothing when it is missing, too large or not text.
std::optional<std::wstring> read_text(const fs::path& file) {
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(file, ec);
    if (ec || size >= kTextLimit) {
        return std::nullopt;
    }
    const auto bytes = read_file(file);
    if (!bytes || !bytes.value()) {
        return std::nullopt;
    }
    auto decoded = notepad::decode(*bytes.value());
    if (!decoded) {
        return std::nullopt;
    }
    return std::move(decoded->text);
}

void load_subtitles(const fs::path& file) {
    const auto text = read_text(file);
    g.cues = text ? pl::srt(*text) : std::vector<pl::Cue>();
    set_text(g.subtitle, L"");
    layout();
}

void set_rate(float rate) {
    g.rate = rate;
    if (g.player) {
        (void)g.player->SetRate(rate);
    }
}

void open(fs::path file) {
    std::error_code ec;
    file = fs::absolute(file, ec);
    if (ec) {
        return;
    }
    if (g.player) {
        (void)g.player->Shutdown();
        g.player.reset();
    }
    const HRESULT hr = MFPCreateMediaPlayer(file.c_str(), TRUE, MFP_OPTION_NONE, nullptr, g.video, &g.player);
    if (FAILED(hr)) {
        os_error(g.main, file.native(), static_cast<unsigned long>(hr));
        return;
    }
    (void)g.player->SetVolume(volume());
    if (g.rate != 1.0F) {
        set_rate(g.rate);
    }
    if (std::find(g.list.begin(), g.list.end(), file) == g.list.end()) {
        set_list(folder_of(file));
    }
    const auto at = std::find(g.list.begin(), g.list.end(), file);
    SendMessageW(g.playlist, LB_SETCURSEL, at == g.list.end() ? static_cast<WPARAM>(-1) : static_cast<WPARAM>(at - g.list.begin()), 0);
    fs::path subtitles = file;
    load_subtitles(subtitles.replace_extension(L".srt"));
    set_text(g.main, file.filename().native() + L" \u2014 " + std::wstring(t(Text::pl_title)));
    g.waiting = 1;
    g.file = std::move(file);
}

void step(int by) {
    if (!g.file) {
        return;
    }
    if (auto next = pl::neighbour(g.list, *g.file, by)) {
        open(std::move(*next));
    }
}

/// Several files make a playlist of their own; one .m3u is read as a list; one file brings its folder.
void open_all(std::vector<fs::path> files) {
    if (files.size() == 1 && pl::is_playlist(files[0])) {
        const fs::path dir = files[0].parent_path();
        const auto text = read_text(files[0]);
        files = text ? pl::m3u(*text, dir) : std::vector<fs::path>();
        std::erase_if(files, [](const fs::path& f) { return !pl::is_media(f); });
        if (files.empty()) {
            info(g.main, t(Text::pl_empty_list));
            return;
        }
    } else if (files.size() < 2) {
        set_list({});
        if (!files.empty()) {
            open(std::move(files[0]));
        }
        return;
    }
    fs::path first = files[0];
    set_list(std::move(files));
    open(std::move(first));
}

void save_list() {
    auto to = save_file(g.main, {}, L"*.m3u8|*.m3u8|");
    if (!to) {
        return;
    }
    if (!to->has_extension()) {
        to->replace_extension(L".m3u8");
    }
    std::string body;
    for (const fs::path& f : g.list) {
        body += to_utf8(f.native()) + "\r\n";
    }
    if (const auto written = write_file_atomic(*to, body); !written) {
        info(g.main, written.error().message);
    }
}

void full_screen(bool on) {
    if (on == g.full.has_value()) {
        return;
    }
    const LONG_PTR style = GetWindowLongPtrW(g.main, GWL_STYLE);
    if (on) {
        Full back;
        GetWindowRect(g.main, &back.window);
        back.menu = GetMenu(g.main);
        MONITORINFO monitor = {sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(g.main, MONITOR_DEFAULTTONEAREST), &monitor);
        g.full = back;
        SetMenu(g.main, nullptr);
        SetWindowLongPtrW(g.main, GWL_STYLE, style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW));
        const RECT s = monitor.rcMonitor;
        SetWindowPos(g.main, HWND_TOP, s.left, s.top, s.right - s.left, s.bottom - s.top, SWP_FRAMECHANGED);
    } else {
        const Full back = *g.full;
        g.full.reset();
        SetWindowLongPtrW(g.main, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetMenu(g.main, back.menu);
        SetWindowPos(g.main, nullptr, back.window.left, back.window.top, back.window.right - back.window.left, back.window.bottom - back.window.top,
                     SWP_FRAMECHANGED | SWP_NOZORDER);
    }
    for (const HWND control : {g.seek, g.open, g.previous, g.play, g.next, g.volume, g.time}) {
        ShowWindow(control, on ? SW_HIDE : SW_SHOW);
    }
    layout();
}

void toggle() {
    if (g.player) {
        (void)(state() == MFP_MEDIAPLAYER_STATE_PLAYING ? g.player->Pause() : g.player->Play());
    }
}

void tick() {
    if (!g.player) {
        return;
    }
    const std::int64_t position = ticks(false), length = ticks(true);
    const std::wstring shown = pl::clock(position) + L" / " + pl::clock(length);
    if (text(g.time) != shown) {
        set_text(g.time, shown);
    }
    if (length > 0 && !g.dragging) {
        SendMessageW(g.seek, TBM_SETPOS, TRUE, static_cast<LPARAM>(position * 1000 / length));
    }
    const std::wstring_view line = pl::cue_at(g.cues, position);
    if (text(g.subtitle) != line) {
        set_text(g.subtitle, line);
    }
    const wchar_t* face = state() == MFP_MEDIAPLAYER_STATE_PLAYING ? L"\u23F8" : L"\u25B6";
    if (text(g.play) != face) {
        set_glyph(g.play, face[0] == L'\u23F8' ? L'\xE769' : L'\xE768');
        set_text(g.play, face);
    }
    // MFPlay reports a bad file only through a callback; nothing loaded after 5 s means the same
    if (g.waiting > 0) {
        if (state() != MFP_MEDIAPLAYER_STATE_EMPTY || length > 0) {
            g.waiting = 0;
        } else if (++g.waiting > 20) {
            g.waiting = 0;
            info(g.main, t(Text::pl_cannot_play));
        }
    } else if (length > 0 && position >= length - pl::kTicks / 4 && state() == MFP_MEDIAPLAYER_STATE_STOPPED) {
        step(1);
    }
}

void seek() {
    if (!g.player) {
        return;
    }
    const std::int64_t length = ticks(true);
    if (length <= 0) {
        return;
    }
    PROPVARIANT to;
    PropVariantInit(&to);
    to.vt = VT_I8;
    to.hVal.QuadPart = length * SendMessageW(g.seek, TBM_GETPOS, 0, 0) / 1000;
    (void)g.player->SetPosition(GUID_NULL, &to);
}

void create(HWND h) {
    g.main = h;
    g.video = ctl(h, L"STATIC", L"", SS_OWNERDRAW | SS_NOTIFY, 0, kVideoId); // black: drawn in WM_DRAWITEM
    g.seek = ctl(h, TRACKBAR_CLASSW, L"", TBS_NOTICKS, 0, kSeekId);
    SendMessageW(g.seek, TBM_SETRANGEMAX, TRUE, 1000);
    g.open = ctl(h, L"BUTTON", t(Text::pl_open), 0, 0, kOpen);
    g.previous = ctl(h, L"BUTTON", L"\u23EE", 0, 0, kPrevious);
    g.play = ctl(h, L"BUTTON", L"\u25B6", 0, 0, kPlay);
    g.next = ctl(h, L"BUTTON", L"\u23ED", 0, 0, kNext);
    // the Windows 11 look shows pictures of the icon font; the other looks show the buttons' text
    for (const auto& [button, picture] : {std::pair{g.previous, L'\xE892'}, std::pair{g.play, L'\xE768'}, std::pair{g.next, L'\xE893'}}) {
        set_kind(button, Kind::flat);
        set_glyph(button, picture);
    }
    g.volume = ctl(h, TRACKBAR_CLASSW, L"", TBS_NOTICKS, 0, kVolumeId);
    SendMessageW(g.volume, TBM_SETRANGEMAX, TRUE, 100);
    SendMessageW(g.volume, TBM_SETPOS, TRUE, 80);
    g.time = ctl(h, L"STATIC", L"0:00 / 0:00", 0, 0, kTimeId);
    g.playlist = ctl(h, L"LISTBOX", L"", WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 0, kPlaylistId);
    g.subtitle = ctl(h, L"STATIC", L"", SS_CENTER | SS_NOPREFIX, 0, kSubtitleId);
    g.subtitle_font = make_font(L"Segoe UI", 16);
    SendMessageW(g.subtitle, WM_SETFONT, reinterpret_cast<WPARAM>(g.subtitle_font.get()), TRUE);
    const auto item = [](UINT id, Text name, const wchar_t* key = L"") { return MenuItem{id, std::wstring(t(name)) + key}; };
    const Menu menus[] = {
        {std::wstring(t(Text::pl_file)), {item(kOpen, Text::pl_open, L"\tCtrl+O"), item(kSaveList, Text::pl_save_list)}},
        {std::wstring(t(Text::pl_view)), {item(kFullScreen, Text::pl_full_screen, L"\tF11"), item(kTogglePlaylist, Text::pl_playlist, L"\tL")}},
        {std::wstring(t(Text::pl_speed)), {{kRateFirst, L"0.5\u00D7"}, {kRateFirst + 1, L"0.75\u00D7"}, {kRateFirst + 2, L"1\u00D7"}, {kRateFirst + 3, L"1.25\u00D7"},
            {kRateFirst + 4, L"1.5\u00D7"}, {kRateFirst + 5, L"2\u00D7"}}},
        {std::wstring(t(Text::pl_subtitles)), {item(kLoadSubtitles, Text::pl_load_srt), item(kNoSubtitles, Text::pl_subtitles_off)}},
    };
    set_menu(h, menus);
    DragAcceptFiles(h, TRUE);
    SetTimer(h, 1, 250, nullptr);
}

void command(UINT id, UINT code, bool from_control) {
    switch (id) {
    case kVideoId:
        if (from_control && code == STN_DBLCLK) {
            full_screen(!g.full);
        }
        break;
    case kOpen:
        if (auto file = open_file(g.main, kFilter)) {
            std::vector<fs::path> one;
            one.push_back(std::move(*file));
            open_all(std::move(one));
        }
        break;
    case kPrevious: step(-1); break;
    case kPlay: toggle(); break;
    case kNext: step(1); break;
    case kPlaylistId:
        if (code == LBN_DBLCLK) {
            const LRESULT at = SendMessageW(g.playlist, LB_GETCURSEL, 0, 0);
            if (at >= 0 && static_cast<std::size_t>(at) < g.list.size()) {
                open(fs::path(g.list[static_cast<std::size_t>(at)])); // a copy: opening may replace the list
            }
        }
        break;
    case kSaveList: save_list(); break;
    case kFullScreen: full_screen(!g.full); break;
    case kTogglePlaylist:
        g.list_shown = !g.list_shown;
        layout();
        break;
    case kLoadSubtitles:
        if (const auto file = open_file(g.main, L"*.srt|*.srt|")) {
            load_subtitles(*file);
            if (g.cues.empty()) {
                info(g.main, t(Text::pl_no_subtitles));
            }
        }
        break;
    case kNoSubtitles:
        g.cues.clear();
        set_text(g.subtitle, L"");
        layout();
        break;
    case kLeaveFullScreen: full_screen(false); break;
    default:
        if (id >= kRateFirst && id < kRateFirst + std::size(pl::kRates)) {
            set_rate(pl::kRates[id - kRateFirst]);
        }
        break;
    }
}

std::vector<fs::path> dropped(HDROP drop) {
    std::vector<fs::path> files;
    std::wstring name(32768, L'\0');
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(drop, i, name.data(), static_cast<UINT>(name.size()));
        if (length > 0) {
            files.emplace_back(name.substr(0, length));
        }
    }
    DragFinish(drop);
    return files;
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE:
        if (g.video != nullptr) {
            layout();
        }
        return 0;
    case WM_TIMER:
        tick();
        return 0;
    case WM_DRAWITEM:
        if (const auto* d = reinterpret_cast<const DRAWITEMSTRUCT*>(lp); d != nullptr && d->CtlID == kVideoId) {
            FillRect(d->hDC, &d->rcItem, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            if (g.player) {
                (void)g.player->UpdateVideo(); // the picture of a paused film comes back over the black
            }
            return TRUE;
        }
        return DefWindowProcW(h, msg, wp, lp);
    case WM_HSCROLL:
        if (reinterpret_cast<HWND>(lp) == g.seek) {
            const bool done = LOWORD(wp) == TB_ENDTRACK;
            g.dragging = !done;
            if (done) {
                seek();
            }
        } else if (reinterpret_cast<HWND>(lp) == g.volume && g.player) {
            (void)g.player->SetVolume(volume());
        }
        return 0;
    case WM_COMMAND:
        command(LOWORD(wp), HIWORD(wp), lp != 0);
        return 0;
    case WM_DROPFILES:
        open_all(dropped(reinterpret_cast<HDROP>(wp)));
        return 0;
    case WM_DESTROY:
        if (g.player) {
            (void)g.player->Shutdown();
            g.player.reset();
        }
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

std::optional<fs::path> first_argument() {
    int count = 0;
    const wil::unique_hlocal_ptr<PWSTR[]> argv(CommandLineToArgvW(GetCommandLineW(), &count));
    if (!argv || count < 2) {
        return std::nullopt;
    }
    return fs::path(argv[1]);
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    apply_configured_language();
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED);
    const HWND main = window(L"WinCppPlayer", t(Text::pl_title), 720, 480, window_proc);
    if (main != nullptr) {
        if (auto file = first_argument()) {
            std::vector<fs::path> one;
            one.push_back(std::move(*file));
            open_all(std::move(one));
        }
    }
    const Key keys[] = {{false, VK_SPACE, kPlay}, {true, 'O', kOpen}, {false, VK_PRIOR, kPrevious}, {false, VK_NEXT, kNext}, {false, VK_F11, kFullScreen},
        {false, 'F', kFullScreen}, {false, VK_ESCAPE, kLeaveFullScreen}, {false, 'L', kTogglePlaylist}};
    const int code = run(main, keys);
    g.player.reset(); // before COM goes
    return code;
}
