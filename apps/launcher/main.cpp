// wincpp-launcher                 waits in the background; Alt+Space shows the search card
// wincpp-launcher --stay [text]   shows the card at once, with `text` typed, and keeps it open: no hotkey is taken
// The card: type to find Start Menu programs, a calculated value, and files by name from the index servers
// (wincpp-search --serve). Enter opens, Ctrl+Enter shows the file in its folder, Esc hides.
// shortcut: no history, no right-click menu, no Run mode and no mods yet (WinRust's rs-launcher has them).
#include "launcherapp.h"

#include <algorithm>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/content.h>
#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/together.h>
#include <wincpp/index.h>
#include <wincpp/pipe.h>
#include <wincpp/registry.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/style.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

#include "docfilter.h"
#include "infiles.h"
#include "launchcore.h"
#include "modhost.h"
#include "runcore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace la = wincpp::launcher;

namespace {

constexpr wchar_t kClass[] = L"WinCppLauncher";
constexpr UINT kResults = WM_APP + 1; // from the worker: wParam is the question's number
constexpr UINT kShow = WM_APP + 2;    // from a second start
constexpr UINT kShowRun = WM_APP + 3; // from a second start with --run
constexpr UINT kModsChanged = WM_APP + 4;
constexpr int kModHotkeyBase = 100; // the mods' shortcuts count up from here
constexpr UINT_PTR kTypingTimer = 1;
constexpr int kHotkey = 1;
constexpr UINT kEditId = 100;

struct Found {
    std::vector<la::Item> items;
    std::vector<HICON> icons; // one per item; null for a row without one
    std::size_t total = 0;    // files the servers know of
    bool served = false;      // an index server answered
    bool in_files = false;    // a "text:" search: total is the files that hold the phrase, read the files opened
    std::size_t read = 0, known = 0;
    bool run = false;         // Run mode: the rows are lines to run
    std::vector<bool> remembered;                   // one per item: it comes from a history, and can be taken out of it
    std::vector<std::optional<la::modhost::Hit>> mod; // one per item: the mod row behind it
};

struct State {
    HWND main = nullptr, edit = nullptr;
    bool stay = false;
    wil::unique_hfont input_font;
    wil::unique_hbrush edit_back;
    Found shown;
    std::size_t selected = 0;
    std::optional<std::size_t> hover;
    unsigned asked = 0; // the number of the newest question

    std::mutex lock; // what follows is shared with the worker
    std::condition_variable_any wake;
    std::optional<std::pair<unsigned, std::wstring>> question;
    std::optional<std::pair<unsigned, Found>> answer;
    std::vector<std::wstring> opened, ran; // the two histories, newest first
    bool keep_opened = true, keep_ran = true; // false: the file on disk is of another version and is left alone
    std::jthread worker;
    bool menu_open = false;
    std::size_t mod_keys = 0; // how many shortcuts of mods are registered
};
State g;

void free_icons(Found& found) {
    for (const HICON icon : found.icons) {
        if (icon != nullptr) {
            DestroyIcon(icon);
        }
    }
    found.icons.clear();
}

// ---- the worker: everything that waits for a disk or a pipe ----

std::vector<la::Program> start_menu_programs() {
    std::vector<std::wstring> paths;
    // the first of a name wins it: WinCpp's own programs (before Windows' "Task Manager" and "Settings"), then the
    // user's, then everybody's
    for (const auto& [id, under] : {std::pair<KNOWNFOLDERID, const wchar_t*>{FOLDERID_CommonPrograms, L"WinCpp"}, {FOLDERID_Programs, L""}, {FOLDERID_CommonPrograms, L""}}) {
        wil::unique_cotaskmem_string known;
        if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &known))) {
            continue;
        }
        const std::filesystem::path folder = std::filesystem::path(known.get()) / under;
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec)) {
                paths.push_back(it->path().native());
            }
        }
    }
    return la::programs_from(paths);
}

void add_icons(Found& out) {
    for (const la::Item& item : out.items) {
        SHFILEINFOW info = {};
        const bool has = (item.kind == la::Kind::program || item.kind == la::Kind::file) && SHGetFileInfoW(item.target.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON) != 0;
        out.icons.push_back(has ? info.hIcon : nullptr);
    }
}

/// "text:phrase": the files are read here, as the user; a newer question or the end of the program stops the reading.
Found find_text(const content::Query& query, const std::stop_token& stop) {
    Found out;
    out.in_files = true;
    const auto found = search::find_in_files(query, [&stop] {
        if (stop.stop_requested()) {
            return false;
        }
        const std::lock_guard guard(g.lock);
        return !g.question.has_value();
    });
    if (!found || !found.value()) {
        return out; // no server for that drive, or it refused: the foot line says so
    }
    out.served = true;
    out.total = found.value()->paths.size();
    out.read = found.value()->read;
    out.known = found.value()->known;
    std::vector<std::wstring> files = found.value()->paths;
    if (files.size() > la::kMaxRows) {
        files.resize(la::kMaxRows);
    }
    out.items = la::merge(std::nullopt, std::vector<la::Program>{}, files);
    add_icons(out);
    return out;
}

/// ">line": what the Run box would offer.
/// The names by which a program can be started from Run: the exes on PATH and the App Paths entries. Read once, on
/// the search thread, the first time Run mode is used.
const std::vector<std::wstring>& run_programs() {
    static const std::vector<std::wstring> all = [] {
        std::vector<std::wstring> out;
        std::wstring path(32767, L'\0');
        path.resize(GetEnvironmentVariableW(L"PATH", path.data(), static_cast<DWORD>(path.size())));
        for (std::size_t at = 0; at < path.size();) {
            const std::size_t end = std::min(path.find(L';', at), path.size());
            std::wstring folder = path.substr(at, end - at);
            at = end + 1;
            if (folder.size() < 3 || folder.find(L'"') != std::wstring::npos) {
                continue;
            }
            WIN32_FIND_DATAW data = {};
            const wil::unique_hfind find(FindFirstFileExW((folder + L"\\*.exe").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH));
            for (bool more = find.is_valid(); more && out.size() < 5000; more = FindNextFileW(find.get(), &data) != FALSE) {
                if (std::wstring name = la::run::program_name(data.cFileName); !name.empty()) {
                    out.push_back(std::move(name));
                }
            }
        }
        for (const wchar_t* root : {L"HKLM", L"HKCU"}) {
            if (const auto keys = reg_subkeys(std::wstring(root) + L"\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths")) {
                for (const std::wstring& key : keys.value()) {
                    if (std::wstring name = la::run::program_name(key); !name.empty()) {
                        out.push_back(std::move(name));
                    }
                }
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }();
    return all;
}

/// What lies in the folder of a path being typed, folders first and with a backslash at the end.
std::vector<std::wstring> run_entries(std::wstring_view line) {
    std::vector<std::wstring> folders, files;
    const auto parts = la::run::path_parts(line);
    if (!parts) {
        return folders;
    }
    WIN32_FIND_DATAW data = {};
    const wil::unique_hfind find(FindFirstFileExW((parts->folder + parts->start + L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0));
    for (bool more = find.is_valid(); more && folders.size() + files.size() < 200; more = FindNextFileW(find.get(), &data) != FALSE) {
        const std::wstring_view name = data.cFileName;
        if (name == L"." || name == L".." || (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0) {
            continue;
        }
        const bool folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        (folder ? folders : files).push_back(parts->folder + std::wstring(name) + (folder ? L"\\" : L""));
    }
    std::sort(folders.begin(), folders.end());
    std::sort(files.begin(), files.end());
    folders.insert(folders.end(), files.begin(), files.end());
    return folders;
}

Found find_run(const std::wstring& typed) {
    Found out;
    out.run = out.served = true;
    std::vector<std::wstring> history;
    {
        const std::lock_guard guard(g.lock);
        history = g.ran;
    }
    const std::wstring_view line = la::run::line_of(typed);
    const std::vector<std::wstring> entries = run_entries(line);
    for (const la::run::Suggestion& one : la::run::suggest(line, history, la::kMaxRows, {run_programs(), entries})) {
        using la::run::Source;
        const std::wstring_view detail = one.source == Source::known ? t(la::run::known()[one.known].description)
            : one.source == Source::history ? t(Text::run_d_recent)
            : one.source == Source::program ? t(Text::run_d_program)
            : one.source == Source::entry ? t(one.line.ends_with(L'\\') ? Text::run_d_folder : Text::run_d_file)
            : t(Text::run_d_run);
        out.items.push_back({la::Kind::run, one.line, std::wstring(detail), one.line});
        out.remembered.push_back(one.source == la::run::Source::history);
    }
    out.mod.resize(out.items.size());
    out.icons.resize(out.items.size(), nullptr);
    return out;
}

/// The empty box: what was opened from here lately, without what is gone since.
Found find_recent() {
    Found out;
    out.served = true;
    std::vector<std::wstring> history;
    {
        const std::lock_guard guard(g.lock);
        history = g.opened;
    }
    std::erase_if(history, [](const std::wstring& path) { return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES; });
    out.items = la::merge(std::nullopt, std::vector<la::Program>{}, history);
    out.remembered.assign(out.items.size(), true);
    out.mod.resize(out.items.size());
    add_icons(out);
    return out;
}

Found find(const std::wstring& typed, const std::vector<la::Program>& programs, const std::stop_token& stop) {
    if (la::run::is_run(typed)) {
        return find_run(typed);
    }
    Found out;
    const std::string question = to_utf8(typed);
    if (const auto query = content::parse(question)) {
        out = find_text(*query, stop);
        out.remembered.resize(out.items.size());
        out.mod.resize(out.items.size());
        return out;
    }
    const std::vector<std::string> words = index::split_words(question);
    if (words.empty()) {
        return find_recent();
    }
    std::vector<std::wstring> files;
    std::vector<std::string> paths;
    const DWORD drives = GetLogicalDrives();
    for (wchar_t drive = L'A'; drive <= L'Z'; ++drive) {
        if ((drives & (1U << (drive - L'A'))) == 0) {
            continue;
        }
        // only a server of the system or an administrator is believed, as in wincpp-search
        const auto reply = pipe::ask(pipe::search_pipe(drive), pipe::Frame{pipe::Kind::search, question}, true);
        if (!reply || !reply.value() || reply.value()->kind != pipe::Kind::reply) {
            continue;
        }
        if (const auto hits = index::from_reply(reply.value()->payload)) {
            out.served = true;
            out.total += hits.value().total;
            paths.insert(paths.end(), hits.value().paths.begin(), hits.value().paths.end());
        }
    }
    index::sort_ranked(paths, words);
    for (std::size_t i = 0; i < paths.size() && i < la::kMaxRows; ++i) {
        files.push_back(to_wide(paths[i]));
    }
    out.items = la::merge(la::calc_item(typed), la::match_programs(programs, words, 4), files);
    out.mod.resize(out.items.size());
    // what the mods offer goes under the sum and the programs, above the files
    std::size_t at = 0;
    while (at < out.items.size() && out.items[at].kind != la::Kind::file) {
        ++at;
    }
    for (la::modhost::Hit& hit : la::modhost::rows(question, std::chrono::milliseconds(300))) {
        out.items.insert(out.items.begin() + static_cast<std::ptrdiff_t>(at), la::Item{la::Kind::mod, to_wide(hit.row.title), to_wide(hit.row.subtitle), {}});
        out.mod.insert(out.mod.begin() + static_cast<std::ptrdiff_t>(at), std::move(hit));
        ++at;
    }
    if (out.items.size() > la::kMaxRows) {
        out.items.resize(la::kMaxRows);
        out.mod.resize(la::kMaxRows);
    }
    out.remembered.resize(out.items.size());
    add_icons(out);
    return out;
}

void work(std::stop_token stop) {
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED); // icons of shortcuts come through the shell
    const std::vector<la::Program> programs = start_menu_programs();
    for (;;) {
        std::pair<unsigned, std::wstring> job;
        {
            std::unique_lock guard(g.lock);
            if (!g.wake.wait(guard, stop, [] { return g.question.has_value(); })) {
                return;
            }
            job = std::move(*g.question);
            g.question.reset();
        }
        Found found = find(job.second, programs, stop);
        {
            const std::lock_guard guard(g.lock);
            if (g.answer) {
                free_icons(g.answer->second); // an answer nobody fetched
            }
            g.answer.emplace(job.first, std::move(found));
        }
        PostMessageW(g.main, kResults, job.first, 0);
    }
}

// ---- the card ----

void fit(bool place_on_screen) {
    const int height = px(la::card_height(g.shown.items.size()));
    if (!place_on_screen) {
        SetWindowPos(g.main, nullptr, 0, 0, px(la::kWidth), height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    POINT at{};
    GetCursorPos(&at);
    MONITORINFO monitor = {sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &monitor); // the screen the pointer is on
    const RECT& area = monitor.rcWork;
    SetWindowPos(g.main, HWND_TOPMOST, area.left + (area.right - area.left - px(la::kWidth)) / 2, area.top + (area.bottom - area.top) / 5, px(la::kWidth), height, SWP_NOACTIVATE);
}

void ask_now() {
    const std::wstring typed = text(g.edit);
    {
        const std::lock_guard guard(g.lock);
        g.question.emplace(++g.asked, typed);
    }
    g.wake.notify_one();
}

void take_answer(unsigned number) {
    std::optional<Found> found;
    {
        const std::lock_guard guard(g.lock);
        if (g.answer && g.answer->first == number && number == g.asked) {
            found = std::move(g.answer->second);
            g.answer.reset();
        }
    }
    if (!found) {
        return; // the user typed on: a newer answer is on its way
    }
    free_icons(g.shown);
    g.shown = std::move(*found);
    g.selected = 0;
    g.hover.reset();
    fit(false);
    InvalidateRect(g.main, nullptr, FALSE);
}

void hide() {
    if (g.stay) {
        return;
    }
    ShowWindow(g.main, SW_HIDE);
}

void show_card(bool run_mode = false) {
    la::modhost::refresh(); // mod files changed since the last time are loaded again
    SetWindowTextW(g.edit, run_mode ? L"> " : L"");
    SendMessageW(g.edit, EM_SETSEL, 2, 2);
    free_icons(g.shown);
    g.shown = {};
    fit(true);
    ShowWindow(g.main, SW_SHOW);
    SetForegroundWindow(g.main);
    SetFocus(g.edit);
    KillTimer(g.main, kTypingTimer);
    ask_now(); // the empty box shows what was opened lately
}

std::filesystem::path history_file(bool ran) {
    wil::unique_cotaskmem_string local;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        return {};
    }
    return std::filesystem::path(local.get()) / L"WinCpp" / (ran ? L"run-history.txt" : L"search-history.txt");
}

void load_histories() {
    for (const bool ran : {false, true}) {
        const auto bytes = read_file(history_file(ran));
        if (!bytes || !bytes.value()) {
            continue; // none yet
        }
        auto list = la::recent::parse(*bytes.value());
        (ran ? g.keep_ran : g.keep_opened) = list.has_value();
        if (list) {
            (ran ? g.ran : g.opened) = std::move(*list);
        }
    }
}

/// Changes one of the histories and writes it. `line` goes to the top, or out with `forget`.
void note(bool ran, const std::wstring& line, bool forget) {
    if (g.stay || !(ran ? g.keep_ran : g.keep_opened)) {
        return; // a look from a test leaves no trace, and a newer version's file is not written over
    }
    std::vector<std::wstring> list;
    {
        const std::lock_guard guard(g.lock);
        std::vector<std::wstring>& mine = ran ? g.ran : g.opened;
        if (forget) {
            la::recent::forget(mine, line);
        } else {
            la::recent::remember(mine, line, ran ? la::recent::kMaxRuns : la::recent::kMaxFiles);
        }
        list = mine;
    }
    const std::filesystem::path file = history_file(ran);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    (void)write_file_atomic(file, la::recent::format(list));
}

la::run::Command command_of(const std::wstring& line) {
    std::wstring expanded(4096, L'\0'); // %VARIABLES%; unknown ones stay as typed
    const DWORD n = ExpandEnvironmentStringsW(line.c_str(), expanded.data(), static_cast<DWORD>(expanded.size()));
    expanded = n != 0 && n <= expanded.size() ? std::wstring(expanded.c_str()) : line;
    return la::run::split(expanded, [](const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; });
}

bool started(HINSTANCE result) {
    return reinterpret_cast<INT_PTR>(result) > 32;
}

/// Enter on a row. `as_admin` asks Windows to start it elevated: Windows shows its own question for that.
void open_selected(bool in_folder, bool as_admin = false) {
    if (g.selected >= g.shown.items.size()) {
        return;
    }
    const la::Item item = g.shown.items[g.selected];
    const wchar_t* verb = as_admin ? L"runas" : nullptr;
    if (item.kind == la::Kind::calc) {
        la::modhost::copy_text(item.target); // Enter on a sum copies its value
    } else if (item.kind == la::Kind::mod) {
        if (const auto& hit = g.shown.mod[g.selected]) {
            if (hit->row.action == la::mods::Row::Action::command) {
                la::modhost::run(*hit);
            } else if (hit->row.action == la::mods::Row::Action::copy) {
                la::modhost::copy_text(to_wide(hit->row.value));
            } else if (hit->row.action == la::mods::Row::Action::open) {
                la::modhost::open_target(hit->row.value);
            }
        }
    } else if (item.kind == la::Kind::run) {
        const la::run::Command command = command_of(item.target);
        if (!command.file.empty() && started(ShellExecuteW(g.main, verb, command.file.c_str(), command.arguments.empty() ? nullptr : command.arguments.c_str(), nullptr, SW_SHOWNORMAL))) {
            note(true, item.target, false);
        }
    } else if (in_folder) {
        if (PIDLIST_ABSOLUTE file = ILCreateFromPath(item.target.c_str())) {
            SHOpenFolderAndSelectItems(file, 0, nullptr, 0);
            ILFree(file);
        }
    } else {
        const auto [name, folder] = la::labels(item.target);
        if (started(ShellExecuteW(g.main, verb, item.target.c_str(), nullptr, folder.empty() ? nullptr : folder.c_str(), SW_SHOWNORMAL))) {
            note(false, item.target, false);
        }
    }
    hide();
}

/// The right-click menu of a row, at a screen position.
void row_menu(std::size_t row, POINT at) {
    if (row >= g.shown.items.size()) {
        return;
    }
    enum class Do { open, folder, admin, copy_path, forget };
    const la::Item item = g.shown.items[row];
    const bool remembered = row < g.shown.remembered.size() && g.shown.remembered[row];
    std::vector<std::wstring> labels;
    std::vector<Do> actions;
    const auto offer = [&](Text label, Do action) {
        labels.emplace_back(t(label));
        actions.push_back(action);
    };
    if (item.kind == la::Kind::run) {
        offer(Text::la_m_run, Do::open);
        if (la::run::can_admin(command_of(item.target).file)) {
            offer(Text::la_m_admin, Do::admin);
        }
    } else if (item.kind == la::Kind::file || item.kind == la::Kind::program) {
        offer(Text::la_m_open, Do::open);
        offer(Text::la_m_folder, Do::folder);
        if (la::run::can_admin(item.target) && item.target.find(L'.', item.target.find_last_of(L'\\') + 1) != std::wstring::npos) {
            offer(Text::la_m_admin, Do::admin);
        }
        offer(Text::la_m_copy_path, Do::copy_path);
    } else {
        return; // a sum and a mod's row have nothing more to offer than Enter
    }
    if (remembered) {
        offer(Text::la_m_forget, Do::forget);
    }
    g.selected = row;
    InvalidateRect(g.main, nullptr, FALSE);
    g.menu_open = true; // the card stays while its menu is up
    const auto picked = pick(g.main, labels, std::nullopt, at.x, at.y);
    g.menu_open = false;
    if (!picked || *picked >= actions.size()) {
        SetFocus(g.edit);
        return;
    }
    switch (actions[*picked]) {
    case Do::open:
        open_selected(false);
        break;
    case Do::folder:
        open_selected(true);
        break;
    case Do::admin:
        open_selected(false, true);
        break;
    case Do::copy_path:
        la::modhost::copy_text(item.target);
        hide();
        break;
    case Do::forget:
        note(item.kind == la::Kind::run, item.target, true);
        ask_now();
        break;
    }
}

/// The same menu from the keyboard, under the picked row.
void row_menu_at_selected() {
    POINT at{px(la::kPad + 54), px(la::kInputHeight) + static_cast<int>(g.selected + 1) * px(la::kRowHeight)};
    ClientToScreen(g.main, &at);
    row_menu(g.selected, at);
}

// ---- abbreviations ----
// The keyboard is watched only while a mod has an abbreviation, and only to see whether the last characters typed
// end in one. They are kept in memory for that, a few dozen at most, and never stored, shown or handed to a mod.

la::mods::Typed g_typed;
std::vector<std::wstring> g_abbreviations;
wil::unique_hhook g_typing, g_clicks; // both only while a mod has an abbreviation

void note_key(const KBDLLHOOKSTRUCT& key) {
    const DWORD vk = key.vkCode;
    if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_CAPITAL || vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_MENU || vk == VK_LMENU ||
        vk == VK_RMENU) {
        return; // part of typing a character, not one itself
    }
    if (vk == VK_BACK) {
        g_typed.erase();
        return;
    }
    const bool control = GetAsyncKeyState(VK_CONTROL) < 0, alt = GetAsyncKeyState(VK_MENU) < 0;
    if (control != alt || GetAsyncKeyState(VK_LWIN) < 0 || GetAsyncKeyState(VK_RWIN) < 0) {
        g_typed.clear(); // a shortcut. Both together are AltGr, which types characters
        return;
    }
    BYTE state[256] = {};
    state[VK_SHIFT] = GetAsyncKeyState(VK_SHIFT) < 0 ? 0x80 : 0;
    state[VK_CAPITAL] = (GetKeyState(VK_CAPITAL) & 1) != 0 ? 1 : 0;
    state[VK_CONTROL] = control ? 0x80 : 0;
    state[VK_MENU] = alt ? 0x80 : 0;
    wchar_t typed[8] = {};
    const HKL layout = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
    // flag 4: the keyboard's own state stays as it is, or accents typed with a dead key would break for the user
    const int count = ToUnicodeEx(vk, key.scanCode, state, typed, 8, 4, layout);
    if (count <= 0) {
        g_typed.clear(); // an arrow, Enter, a function key, a dead key: the caret moved or nothing was typed
        return;
    }
    for (int i = 0; i < count; ++i) {
        if (typed[i] < 0x20) {
            g_typed.clear();
            return;
        }
        g_typed.type(typed[i]);
    }
    if (const auto match = g_typed.match(g_abbreviations)) {
        g_typed.clear();
        la::modhost::expand(*match);
    }
}

LRESULT CALLBACK typing_hook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN)) {
        const auto& key = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        if ((key.flags & LLKHF_INJECTED) == 0) { // not what we type ourselves
            note_key(key);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

/// A click may have put the caret elsewhere: what was typed is no longer what stands before it.
LRESULT CALLBACK click_hook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && (wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN || wp == WM_MBUTTONDOWN || wp == WM_XBUTTONDOWN)) {
        g_typed.clear();
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void watch_typing() {
    g_typed.clear();
    g_abbreviations = g.stay ? std::vector<std::wstring>() : la::modhost::abbreviations(); // a look from a test watches nothing
    if (g_abbreviations.empty()) {
        g_typing.reset();
        g_clicks.reset();
    } else if (!g_typing) {
        g_typing.reset(SetWindowsHookExW(WH_KEYBOARD_LL, typing_hook, GetModuleHandleW(nullptr), 0));
        g_clicks.reset(SetWindowsHookExW(WH_MOUSE_LL, click_hook, GetModuleHandleW(nullptr), 0));
    }
}

void register_mod_keys() {
    for (std::size_t i = 0; i < g.mod_keys; ++i) {
        UnregisterHotKey(g.main, kModHotkeyBase + static_cast<int>(i));
    }
    g.mod_keys = 0;
    if (g.stay) {
        return; // a look from a test takes no keys
    }
    for (const la::mods::Hotkey& key : la::modhost::hotkeys()) {
        // one that another program holds stays unregistered: its number is still counted, so the others keep theirs
        RegisterHotKey(g.main, kModHotkeyBase + static_cast<int>(g.mod_keys), key.modifiers | MOD_NOREPEAT, key.key);
        ++g.mod_keys;
    }
}

std::wstring foot_text() {
    if (g.shown.run) {
        return std::wstring(t(Text::la_run_hint));
    }
    if (text(g.edit).empty()) {
        return std::wstring(t(Text::la_hint));
    }
    if (g.shown.in_files) {
        return g.shown.served ? tf<Text::search_in_files_total>(g.shown.total, g.shown.read, g.shown.known) : std::wstring(t(Text::la_text_no_server));
    }
    if (!g.shown.served) {
        return std::wstring(t(Text::la_no_server));
    }
    return tf<Text::la_found>(g.shown.total);
}

void paint(HDC dc, const RECT& r) {
    const Palette& p = palette();
    const std::wstring face(font_face(current_style()));
    fill(dc, r, p.bg);
    SetBkMode(dc, TRANSPARENT);
    glyph(dc, L"\xE721", RECT{px(16), px(16), px(48), px(48)}, p.dim, 15); // the magnifier
    const auto name_font = make_font(face, 11, FW_SEMIBOLD), small_font = make_font(face, 9);
    const HGDIOBJ before = SelectObject(dc, name_font.get());
    const int radius = is_square(current_style()) ? 0 : px(8);
    for (std::size_t i = 0; i < g.shown.items.size(); ++i) {
        const la::Item& item = g.shown.items[i];
        const int top = px(la::kInputHeight) + static_cast<int>(i) * px(la::kRowHeight);
        const RECT row{px(la::kPad), top, r.right - px(la::kPad), top + px(la::kRowHeight) - px(2)};
        if (i == g.selected || g.hover == i) {
            round_rect(dc, row, radius, i == g.selected ? p.active : p.hover);
        }
        if (i < g.shown.icons.size() && g.shown.icons[i] != nullptr) {
            DrawIconEx(dc, row.left + px(10), top + px(9), g.shown.icons[i], px(32), px(32), 0, nullptr, DI_NORMAL);
        } else if (item.kind == la::Kind::calc || item.kind == la::Kind::run || item.kind == la::Kind::mod) {
            // a calculator, a command prompt, a puzzle piece
            glyph(dc, item.kind == la::Kind::calc ? L"\xE8EF" : item.kind == la::Kind::run ? L"\xE756" : L"\xEA86", RECT{row.left + px(10), top + px(9), row.left + px(42), top + px(41)},
                p.accent, 16);
        }
        SelectObject(dc, name_font.get());
        label(dc, item.title, RECT{row.left + px(54), top + px(6), row.right - px(12), top + px(28)}, p.text, DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, small_font.get());
        label(dc, item.kind == la::Kind::calc ? std::wstring(t(Text::la_copy)) : item.detail, RECT{row.left + px(54), top + px(27), row.right - px(12), top + px(46)}, p.dim,
            DT_LEFT | DT_PATH_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(dc, small_font.get());
    const RECT foot{px(18), r.bottom - px(la::kFootHeight), r.right - px(18), r.bottom};
    fill(dc, RECT{0, foot.top, r.right, foot.top + 1}, p.line);
    label(dc, foot_text(), foot, p.dim, DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, before);
}

/// The keys the input box hands to the card.
LRESULT CALLBACK edit_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN) {
        if (wp == VK_DOWN || wp == VK_UP) {
            g.selected = la::move_selection(g.selected, wp == VK_DOWN ? 1 : -1, g.shown.items.size());
            InvalidateRect(g.main, nullptr, FALSE);
            return 0;
        }
        if (wp == VK_TAB) {
            // Run mode: the chosen row goes into the box, so a path is walked folder by folder
            if (g.selected < g.shown.items.size() && g.shown.items[g.selected].kind == la::Kind::run) {
                const std::wstring line = L"> " + g.shown.items[g.selected].target;
                SetWindowTextW(h, line.c_str()); // EN_CHANGE searches again
                SendMessageW(h, EM_SETSEL, line.size(), line.size());
            }
            return 0;
        }
        if (wp == VK_RETURN) {
            const bool control = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
            open_selected(control && !shift, control && shift); // Ctrl: in its folder; Ctrl+Shift: as administrator
            return 0;
        }
        if (wp == VK_APPS || (wp == VK_F10 && GetKeyState(VK_SHIFT) < 0)) {
            row_menu_at_selected();
            return 0;
        }
        if (wp == VK_ESCAPE) {
            if (g.stay) {
                DestroyWindow(g.main);
            } else {
                hide();
            }
            return 0;
        }
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == L'\n')) {
        return 0; // no beep for the keys handled above
    }
    return DefSubclassProc(h, msg, wp, lp);
}

/// Another window came to the front: told to the mods that listen. Without one, nothing is read.
void CALLBACK on_front(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD) {
    g_typed.clear(); // what was typed into the window before is not before the caret of this one
    if (object != OBJID_WINDOW || window == nullptr || !la::modhost::listens(la::mods::Event::window)) {
        return;
    }
    wchar_t title[512] = {};
    GetWindowTextW(window, title, 512);
    std::wstring program;
    DWORD process_id = 0;
    GetWindowThreadProcessId(window, &process_id);
    if (const wil::unique_process_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id)); process) {
        wchar_t path[MAX_PATH] = {};
        DWORD size = MAX_PATH;
        if (QueryFullProcessImageNameW(process.get(), 0, path, &size)) {
            program = std::filesystem::path(path).filename().native();
        }
    }
    la::modhost::window_changed(title, program);
}

/// Glass as the taskbar has it, by the same setting: the screen behind the card shows through, blurred.
bool g_glass = false;
void apply_glass() {
    const Look look = current_look();
    const bool wanted = glass_on(look, current_style());
    g_glass = wanted && blur_behind(g.main, true, palette().bg, look.tint);
    if (!g_glass) {
        blur_behind(g.main, false, palette().bg, look.tint);
    }
    see_through(g.edit, g_glass, look.tint);
}

LRESULT CALLBACK card_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == settings_message()) {
        g.edit_back.reset();
        apply_glass();
        InvalidateRect(h, nullptr, TRUE);
        return 0;
    }
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (g_glass) {
            paint_glass(h, palette().bg, [](HDC dc, const RECT& r) { paint(dc, r); });
        } else {
            paint_buffered(h, [](HDC dc, const RECT& r) { paint(dc, r); });
        }
        return 0;
    case WM_PRINTCLIENT: {
        RECT r{};
        GetClientRect(h, &r);
        paint(reinterpret_cast<HDC>(wp), r);
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        const Palette& p = palette();
        if (!g.edit_back) {
            g.edit_back.reset(CreateSolidBrush(p.bg));
        }
        SetTextColor(reinterpret_cast<HDC>(wp), p.text);
        SetBkColor(reinterpret_cast<HDC>(wp), p.bg);
        return reinterpret_cast<LRESULT>(g.edit_back.get());
    }
    case WM_COMMAND:
        if (LOWORD(wp) == kEditId && HIWORD(wp) == EN_CHANGE) {
            SetTimer(h, kTypingTimer, 90, nullptr); // one question per pause in the typing
        }
        return 0;
    case WM_TIMER:
        if (wp == kTypingTimer) {
            KillTimer(h, kTypingTimer);
            ask_now();
        }
        return 0;
    case kResults:
        take_answer(static_cast<unsigned>(wp));
        return 0;
    case kShow:
        show_card();
        return 0;
    case kShowRun:
        show_card(true);
        return 0;
    case kModsChanged:
        register_mod_keys();
        watch_typing();
        return 0;
    case WM_RBUTTONUP:
        if (const auto row = la::row_at(MulDiv(GET_Y_LPARAM(lp), 1000, std::max(px(1000), 1)), g.shown.items.size())) {
            POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(h, &at);
            row_menu(*row, at);
        }
        return 0;
    case WM_HOTKEY:
        if (wp == kHotkey) {
            if (IsWindowVisible(h)) {
                hide();
            } else {
                show_card();
            }
        } else if (wp >= static_cast<WPARAM>(kModHotkeyBase)) {
            la::modhost::hotkey(wp - static_cast<WPARAM>(kModHotkeyBase));
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            if (!g.menu_open) {
                hide(); // a click anywhere else puts the card away
            }
        } else {
            SetFocus(g.edit);
        }
        return 0;
    case WM_MOUSEMOVE: {
        const auto now = la::row_at(MulDiv(GET_Y_LPARAM(lp), 1000, std::max(px(1000), 1)), g.shown.items.size());
        if (now != g.hover) {
            g.hover = now;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (const auto row = la::row_at(MulDiv(GET_Y_LPARAM(lp), 1000, std::max(px(1000), 1)), g.shown.items.size())) {
            g.selected = *row;
            open_selected(GetKeyState(VK_CONTROL) < 0);
        }
        return 0;
    case WM_CLIPBOARDUPDATE:
        la::modhost::clipboard_changed();
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMPOWERSTATUSCHANGE) {
            SYSTEM_POWER_STATUS power = {};
            if (GetSystemPowerStatus(&power) && power.BatteryLifePercent <= 100) { // 255: no battery, nothing to tell
                la::modhost::battery_changed(power.BatteryLifePercent, power.ACLineStatus == 1);
            }
        }
        return TRUE;
    case WM_DESTROY:
        RemoveClipboardFormatListener(h);
        UnregisterHotKey(h, kHotkey);
        for (std::size_t i = 0; i < g.mod_keys; ++i) {
            UnregisterHotKey(h, kModHotkeyBase + static_cast<int>(i));
        }
        together::leave(); // the loop is shared with the other programs that wait in the background
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int wincpp::launcher::start(HINSTANCE instance, const wchar_t* arguments) {
    if (const auto done = search::serve_filter()) {
        return *done; // this process only reads one document for another
    }
    if (const auto code = start_from_task(arguments != nullptr ? arguments : L"", together::kQuiet)) {
        return *code; // the sign-in task: the card starts beside it
    }
    apply_configured_language();
    std::wstring_view rest = arguments != nullptr ? arguments : L"";
    while (!rest.empty() && (rest.front() == L' ' || rest.front() == L'\t')) {
        rest.remove_prefix(1); // how a start passes the line differs: Start-Process leaves a space in front
    }
    while (!rest.empty() && (rest.back() == L' ' || rest.back() == L'\t')) {
        rest.remove_suffix(1);
    }
    constexpr std::wstring_view kCheck = L"--check ", kRun = L"--run";
    if (rest.starts_with(kCheck)) {
        std::wstring_view file = rest.substr(kCheck.size());
        while (!file.empty() && (file.front() == L' ' || file.front() == L'"')) {
            file.remove_prefix(1);
        }
        while (!file.empty() && (file.back() == L' ' || file.back() == L'"')) {
            file.remove_suffix(1);
        }
        return la::modhost::check(std::wstring(file));
    }
    if (rest == L"--mods") {
        return la::modhost::show_mods_window();
    }
    const bool run_mode = rest == kRun;
    constexpr std::wstring_view kStay = L"--stay";
    g.stay = rest.starts_with(kStay);
    if (g.stay) {
        rest.remove_prefix(kStay.size());
        while (!rest.empty() && rest.front() == L' ') {
            rest.remove_prefix(1);
        }
    } else if (const HWND other = FindWindowW(kClass, nullptr)) {
        PostMessageW(other, run_mode ? kShowRun : kShow, 0, 0); // one launcher per session: a second start shows the first one's card
        return 0;
    }
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = card_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    g.main = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClass, t(Text::la_title).data(), WS_POPUP | WS_CLIPCHILDREN, 0, 0, px(la::kWidth), px(la::card_height(0)), nullptr, nullptr, instance, nullptr);
    if (g.main == nullptr) {
        return 1;
    }
    const COLORREF border = palette().line;
    const DWORD round = DWMWCP_ROUND;
    DwmSetWindowAttribute(g.main, DWMWA_BORDER_COLOR, &border, sizeof(border));
    DwmSetWindowAttribute(g.main, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof(round));

    g.edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, px(56), px(16), px(la::kWidth - 76), px(34), g.main, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditId)), instance, nullptr);
    g.input_font = make_font(font_face(current_style()), 16);
    SendMessageW(g.edit, WM_SETFONT, reinterpret_cast<WPARAM>(g.input_font.get()), TRUE);
    SendMessageW(g.edit, EM_SETLIMITTEXT, 512, 0);
    SendMessageW(g.edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(t(Text::la_placeholder).data()));
    SetWindowSubclass(g.edit, edit_proc, 1, 0);
    apply_glass();

    load_histories();
    la::modhost::start(g.main, kModsChanged);
    // what the mods' on() blocks hear of; each costs nothing while no mod listens
    AddClipboardFormatListener(g.main);
    const wil::unique_hwineventhook front(SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, on_front, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
    g.worker = std::jthread(work);
    if (run_mode) {
        PostMessageW(g.main, kShowRun, 0, 0);
    }
    if (g.stay) {
        show_card();
        SetWindowTextW(g.edit, std::wstring(rest).c_str()); // EN_CHANGE starts the search
        SendMessageW(g.edit, EM_SETSEL, static_cast<WPARAM>(rest.size()), static_cast<LPARAM>(rest.size()));
    } else if (!RegisterHotKey(g.main, kHotkey, MOD_ALT | MOD_NOREPEAT, VK_SPACE)) {
        info(nullptr, t(Text::la_hotkey_taken));
        DestroyWindow(g.main);
    }
    const int code = together::loop();
    g.worker.request_stop();
    g.wake.notify_all();
    g_typing.reset();
    g_clicks.reset();
    if (!la::modhost::stop()) {
        g.worker.join();
        ExitProcess(static_cast<UINT>(code)); // a mod is still busy: end without waiting for it
    }
    return code;
}
