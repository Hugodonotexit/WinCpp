#include "modhost.h"

#include "modreview.h"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <thread>

#include <shellapi.h>
#include <shlobj.h>

#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

namespace wincpp::launcher::modhost {

namespace {

using Clock = std::chrono::steady_clock;

struct Loaded {
    std::string name; // the file's, without ".lua"
    std::unique_ptr<mods::Mod> mod;
    std::vector<Clock::time_point> due; // one per timer
};

struct State {
    HWND main = nullptr;
    UINT changed = 0;
    std::jthread thread;
    std::mutex lock; // guards jobs and keys
    std::condition_variable_any wake;
    std::deque<std::function<void()>> jobs;
    std::vector<mods::Hotkey> keys;                         // of all mods, flat
    std::vector<std::pair<std::size_t, std::size_t>> key_of; // mod and its shortcut, for each of keys
    // the rest belongs to the thread
    std::promise<void> ended;
    std::vector<Loaded> mods;
    std::string listing; // names, sizes and times of the folder's files as last loaded
};
State g;

void post(std::function<void()> job) {
    {
        const std::lock_guard guard(g.lock);
        g.jobs.push_back(std::move(job));
    }
    g.wake.notify_one();
}

void log_line(const std::string& mod, const std::string& line) {
    const std::filesystem::path file = mods_folder() / to_wide(mod + ".log");
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    const wil::unique_hfile out(CreateFileW(file.c_str(), ec || size < (256U << 10) ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ, nullptr,
        ec || size < (256U << 10) ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)); // a full log starts over
    if (!out) {
        return;
    }
    const std::time_t now = std::time(nullptr);
    std::tm local = {};
    char stamp[32] = {};
    if (localtime_s(&local, &now) == 0) {
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S  ", &local);
    }
    const std::string text = stamp + line.substr(0, 4000) + "\r\n";
    DWORD wrote = 0;
    WriteFile(out.get(), text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr);
}

std::optional<std::string> read_clipboard() {
    if (!OpenClipboard(nullptr)) {
        return std::nullopt;
    }
    const auto close = wil::scope_exit([] { CloseClipboard(); });
    const HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (data == nullptr) {
        return std::nullopt;
    }
    const auto* text = static_cast<const wchar_t*>(GlobalLock(data));
    if (text == nullptr) {
        return std::nullopt;
    }
    const std::size_t units = std::min<std::size_t>(GlobalSize(data) / sizeof(wchar_t), 1U << 19);
    std::wstring copy(text, wcsnlen(text, units));
    GlobalUnlock(data);
    return to_utf8(copy);
}

mods::Host host_of(const std::string& name) {
    mods::Host host;
    host.say = [](const std::string& title, const std::string& text) {
        MessageBoxW(nullptr, to_wide(text).c_str(), to_wide(title).c_str(), MB_OK | MB_SETFOREGROUND | MB_TOPMOST);
    };
    host.open = open_target;
    host.clipboard = read_clipboard;
    host.copy = [](const std::string& text) { copy_text(to_wide(text)); };
    host.log = [name](const std::string& line) { log_line(name, line); };
    host.save_store = [name](const std::string& bytes) { (void)write_file_atomic(mods_folder() / to_wide(name + ".data"), bytes); };
    return host;
}

/// The mod files of the folder with what tells a changed one from an unchanged one.
std::string list_folder(std::vector<std::pair<std::string, std::filesystem::path>>& files) {
    std::string listing;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(mods_folder(), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) {
            continue;
        }
        const std::string file = to_utf8(it->path().filename().native());
        const auto name = mods::mod_name(file);
        if (!name && !file.ends_with(".settings")) {
            continue;
        }
        const auto size = it->file_size(ec);
        const auto time = it->last_write_time(ec).time_since_epoch().count();
        listing += file + '|' + std::to_string(size) + '|' + std::to_string(time) + '\n';
        if (name && files.size() < 64) {
            files.emplace_back(*name, it->path());
        }
    }
    return listing;
}

void publish_keys() {
    {
        const std::lock_guard guard(g.lock);
        g.keys.clear();
        g.key_of.clear();
        for (std::size_t m = 0; m < g.mods.size(); ++m) {
            const std::vector<mods::Hotkey>& keys = g.mods[m].mod->hotkeys();
            for (std::size_t k = 0; k < keys.size(); ++k) {
                g.keys.push_back(keys[k]);
                g.key_of.emplace_back(m, k);
            }
        }
    }
    PostMessageW(g.main, g.changed, 0, 0);
}

void load_all() {
    std::vector<std::pair<std::string, std::filesystem::path>> files;
    const modreview::State review = modreview::load(mods_folder());
    const std::string listing = list_folder(files) + review.stamp;
    if (listing == g.listing && !files.empty()) {
        return;
    }
    g.listing = listing;
    g.mods.clear();
    std::sort(files.begin(), files.end());
    for (const auto& [name, path] : files) {
        const auto source = read_file(path);
        if (!source || !source.value()) {
            continue;
        }
        const std::string file = name + ".lua", sha = modreview::sha_of(*source.value());
        if (!mods::may_run(mods::parse_head(*source.value()), mods::review_of(review.reviewed, file, sha), modreview::is_allowed(review, file, sha))) {
            log_line(name, "not loaded: it asks for a permission and is neither reviewed nor allowed by you (see the mods window)");
            continue;
        }
        const auto read_side = [&path = path](const wchar_t* extension) {
            std::filesystem::path side = path;
            side.replace_extension(extension);
            const auto bytes = read_file(side);
            return bytes && bytes.value() ? *bytes.value() : std::string();
        };
        const std::string stored = read_side(L".data");
        auto store = stored.empty() ? std::optional<mods::Store>(mods::Store{}) : mods::parse_store(stored);
        if (!store) {
            log_line(name, "not loaded: its saved memory (" + name + ".data) is damaged or from another version");
            continue; // loading it would write over that file at the first save()
        }
        std::string error;
        auto mod = mods::Mod::load(*source.value(), host_of(name), std::move(*store), mods::parse_settings(read_side(L".settings")), error);
        if (!mod) {
            log_line(name, "not loaded: " + error);
            continue;
        }
        Loaded loaded{name, std::move(mod), {}};
        for (const double seconds : loaded.mod->timers()) {
            loaded.due.push_back(Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds)));
        }
        g.mods.push_back(std::move(loaded));
    }
    publish_keys();
}

void work(std::stop_token stop) {
    const auto tell = wil::scope_exit([] { g.ended.set_value(); });
    load_all();
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock guard(g.lock);
            Clock::time_point next = Clock::now() + std::chrono::hours(1);
            for (const Loaded& loaded : g.mods) {
                for (const Clock::time_point due : loaded.due) {
                    next = std::min(next, due);
                }
            }
            g.wake.wait_until(guard, stop, next, [] { return !g.jobs.empty(); });
            if (stop.stop_requested()) {
                return;
            }
            if (!g.jobs.empty()) {
                job = std::move(g.jobs.front());
                g.jobs.pop_front();
            }
        }
        if (job) {
            job();
            continue;
        }
        const Clock::time_point now = Clock::now();
        for (Loaded& loaded : g.mods) {
            for (std::size_t i = 0; i < loaded.due.size(); ++i) {
                if (loaded.due[i] <= now) {
                    loaded.mod->run_timer(i);
                    // from the end of the run: a timer slower than its interval does not pile up
                    loaded.due[i] = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(loaded.mod->timers()[i]));
                }
            }
        }
    }
}

} // namespace

std::filesystem::path mods_folder() {
    wchar_t other[MAX_PATH] = {}; // for trying mods out of another folder
    const DWORD n = GetEnvironmentVariableW(L"WINCPP_MODS", other, MAX_PATH);
    if (n != 0 && n < MAX_PATH) {
        return other;
    }
    wil::unique_cotaskmem_string roaming;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) {
        return {};
    }
    return std::filesystem::path(roaming.get()) / L"WinCpp" / L"mods";
}

void start(HWND main, UINT changed) {
    g.main = main;
    g.changed = changed;
    g.thread = std::jthread(work);
}

bool stop() {
    if (!g.thread.joinable()) {
        return true;
    }
    g.thread.request_stop();
    g.wake.notify_all();
    if (g.ended.get_future().wait_for(std::chrono::seconds(3)) == std::future_status::ready) {
        g.thread.join();
        g.mods.clear();
        return true;
    }
    g.thread.detach();
    return false;
}

void copy_text(const std::wstring& text) {
    if (!OpenClipboard(nullptr)) {
        return;
    }
    const auto close = wil::scope_exit([] { CloseClipboard(); });
    EmptyClipboard();
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    wil::unique_hglobal memory(GlobalAlloc(GMEM_MOVEABLE, bytes));
    if (!memory) {
        return;
    }
    void* to = GlobalLock(memory.get());
    if (to == nullptr) {
        return;
    }
    std::memcpy(to, text.c_str(), bytes);
    GlobalUnlock(memory.get());
    if (SetClipboardData(CF_UNICODETEXT, memory.get()) != nullptr) {
        memory.release(); // the clipboard owns it now
    }
}

void refresh() {
    post(load_all);
}

std::vector<Hit> rows(const std::string& typed, std::chrono::milliseconds wait) {
    if (!g.thread.joinable()) {
        return {};
    }
    const auto answer = std::make_shared<std::promise<std::vector<Hit>>>();
    std::future<std::vector<Hit>> ready = answer->get_future();
    post([answer, typed] {
        std::vector<Hit> out;
        for (std::size_t m = 0; m < g.mods.size() && out.size() < 4; ++m) {
            for (mods::Row& row : g.mods[m].mod->rows(typed)) {
                if (out.size() < 4) {
                    out.push_back({m, std::move(row)});
                }
            }
        }
        answer->set_value(std::move(out));
    });
    if (ready.wait_for(wait) != std::future_status::ready) {
        return {};
    }
    return ready.get();
}

void run(const Hit& hit) {
    post([hit] {
        if (hit.mod < g.mods.size()) {
            g.mods[hit.mod].mod->run_command(hit.row.command);
        }
    });
}

std::vector<mods::Hotkey> hotkeys() {
    const std::lock_guard guard(g.lock);
    return g.keys;
}

void hotkey(std::size_t number) {
    std::pair<std::size_t, std::size_t> which;
    {
        const std::lock_guard guard(g.lock);
        if (number >= g.key_of.size()) {
            return;
        }
        which = g.key_of[number];
    }
    post([which] {
        if (which.first < g.mods.size()) {
            g.mods[which.first].mod->run_hotkey(which.second);
        }
    });
}

bool open_target(const std::string& target) {
    const mods::OpenAs kind = mods::open_kind(target);
    if (kind == mods::OpenAs::refused) {
        return false;
    }
    std::wstring wide = to_wide(target);
    if (kind == mods::OpenAs::path) {
        // only what is there under exactly this name: the shell would otherwise try "name.exe" for a missing "name"
        const DWORD attributes = GetFileAttributesW(wide.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            return false;
        }
        if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (wide.back() != L'\\') {
                wide += L'\\'; // a folder, said so that nothing else can be meant
            }
        } else if (wide.find(L'.', wide.find_last_of(L'\\')) == std::wstring::npos) {
            return false; // a file without an extension: not a document
        }
    }
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

int check(const std::wstring& file) {
    // a window program has no console of its own: borrow the one it was started from
    if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_UNKNOWN && AttachConsole(ATTACH_PARENT_PROCESS)) {
        const HANDLE console = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        SetStdHandle(STD_OUTPUT_HANDLE, console);
        SetStdHandle(STD_ERROR_HANDLE, console);
    }
    const auto source = read_file(file);
    if (!source || !source.value()) {
        write_err(tf<Text::mod_check_no_file>(file) + L"\n");
        return 2;
    }
    mods::Host quiet; // nothing it calls while loading reaches the system
    quiet.open = [](const std::string&) { return false; };
    std::string error;
    const auto mod = mods::Mod::load(*source.value(), quiet, {}, {}, error);
    if (!mod) {
        write_err(tf<Text::mod_check_bad>(to_wide(error)) + L"\n");
        return 1;
    }
    write_out(tf<Text::mod_check_ok>(to_wide(mod->head().name), mod->commands().size(), mod->hotkeys().size(), mod->timers().size()) + L"\n");
    return 0;
}

} // namespace wincpp::launcher::modhost
