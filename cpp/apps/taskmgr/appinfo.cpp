#include "appinfo.h"

#include <algorithm>
#include <condition_variable>
#include <cwchar>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <wil/resource.h>

#include <shellapi.h>

#include <wincpp/ui/ui.h>

#include "system.h"

namespace wincpp::taskmgr {

namespace {

/// The FileDescription of the file's version resource, in the first language the file has.
std::wstring read_description(const std::wstring& path) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (size == 0 || size > (16U << 20)) {
        return {};
    }
    std::vector<BYTE> block(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, block.data())) {
        return {};
    }
    struct Translation {
        WORD language, codepage;
    };
    void* found = nullptr;
    UINT length = 0;
    Translation first = {0x0409, 1200}; // files without the table are nearly always US English, Unicode
    if (VerQueryValueW(block.data(), L"\\VarFileInfo\\Translation", &found, &length) && found != nullptr && length >= sizeof(Translation)) {
        first = *static_cast<const Translation*>(found);
    }
    wchar_t name[64] = {};
    swprintf_s(name, L"\\StringFileInfo\\%04x%04x\\FileDescription", first.language, first.codepage);
    if (!VerQueryValueW(block.data(), name, &found, &length) || found == nullptr || length == 0) {
        return {};
    }
    return clean_description(std::wstring_view(static_cast<const wchar_t*>(found), length));
}

struct Loaded {
    std::wstring path, description;
    wil::unique_hicon icon;
};

} // namespace

struct AppInfos::State {
    struct Known {
        std::wstring description;
        int icon = 0;
    };
    struct Running {
        std::wstring name, path, user; // the name tells a reused pid from the process that had it
    };
    HWND owner = nullptr;
    UINT message = 0;
    HIMAGELIST images = nullptr;
    std::unordered_map<std::wstring, Known> known;    // by path; the window's thread only
    std::unordered_set<std::wstring> asked;           // paths the worker has or had
    std::unordered_map<std::uint32_t, Running> paths; // by pid

    std::mutex mutex; // guards the two queues
    std::condition_variable_any wake;
    std::deque<std::wstring> todo;
    std::vector<Loaded> done;
    std::jthread worker; // last: it stops before the rest goes

    void work(const std::stop_token& stop) {
        for (;;) {
            std::wstring path;
            {
                std::unique_lock lock(mutex);
                if (!wake.wait(lock, stop, [&] { return !todo.empty(); })) {
                    return;
                }
                path = std::move(todo.front());
                todo.pop_front();
            }
            Loaded loaded;
            loaded.description = read_description(path);
            HICON small_icon = nullptr;
            if (ExtractIconExW(path.c_str(), 0, nullptr, &small_icon, 1) > 0) {
                loaded.icon.reset(small_icon);
            }
            loaded.path = std::move(path);
            bool tell = false;
            {
                const std::scoped_lock lock(mutex);
                done.push_back(std::move(loaded));
                tell = todo.empty() || done.size() % 16 == 0; // in batches: the table is rebuilt for each
            }
            if (tell) {
                PostMessageW(owner, message, 0, 0);
            }
        }
    }
};

AppInfos::AppInfos(HWND owner, UINT message) : state_(std::make_unique<State>()) {
    State& s = *state_;
    s.owner = owner;
    s.message = message;
    const int size = ui::px(16);
    s.images = ImageList_Create(size, size, ILC_COLOR32 | ILC_MASK, 64, 64);
    // the icon Windows gives a program that has none
    wchar_t shell[MAX_PATH] = {};
    HICON generic = nullptr;
    if (GetSystemDirectoryW(shell, MAX_PATH - 16) > 0 && ExtractIconExW((std::wstring(shell) + L"\\imageres.dll").c_str(), 11, nullptr, &generic, 1) > 0) {
        const wil::unique_hicon owned(generic);
        ImageList_ReplaceIcon(s.images, -1, owned.get());
    }
    if (ImageList_GetImageCount(s.images) == 0) {
        ImageList_ReplaceIcon(s.images, -1, LoadIconW(nullptr, IDI_APPLICATION)); // index 0 must exist
    }
    s.worker = std::jthread([&s](const std::stop_token& stop) { s.work(stop); });
}

AppInfos::~AppInfos() {
    state_->worker.request_stop();
    state_->worker.join();
    // the image list goes with the list view that shows it
}

void AppInfos::fill(std::span<Proc> procs) {
    State& s = *state_;
    std::unordered_set<std::uint32_t> alive;
    std::vector<std::wstring> wanted;
    for (Proc& p : procs) {
        alive.insert(p.pid);
        auto running = s.paths.find(p.pid);
        if (running == s.paths.end() || running->second.name != p.name) {
            running = s.paths.insert_or_assign(p.pid, State::Running{p.name, exe_path(p.pid).value_or(std::wstring()), process_user(p.pid).value_or(std::wstring())}).first;
        }
        p.user = running->second.user;
        p.path = running->second.path;
        if (p.path.empty()) {
            continue; // a protected process: no file to read
        }
        if (const auto known = s.known.find(p.path); known != s.known.end()) {
            p.description = known->second.description;
        } else if (s.asked.insert(p.path).second) {
            wanted.push_back(p.path);
        }
    }
    std::erase_if(s.paths, [&](const auto& entry) { return !alive.contains(entry.first); });
    if (!wanted.empty()) {
        {
            const std::scoped_lock lock(s.mutex);
            for (std::wstring& path : wanted) {
                s.todo.push_back(std::move(path));
            }
        }
        s.wake.notify_one();
    }
}

bool AppInfos::collect() {
    State& s = *state_;
    std::vector<Loaded> done;
    {
        const std::scoped_lock lock(s.mutex);
        done.swap(s.done);
    }
    for (Loaded& loaded : done) {
        State::Known known;
        known.description = std::move(loaded.description);
        if (loaded.icon) {
            const int index = ImageList_ReplaceIcon(s.images, -1, loaded.icon.get());
            known.icon = std::max(index, 0);
        }
        s.known.insert_or_assign(std::move(loaded.path), std::move(known));
    }
    return !done.empty();
}

HIMAGELIST AppInfos::icons() const noexcept {
    return state_->images;
}

int AppInfos::icon(const std::wstring& path) const {
    const auto known = state_->known.find(path);
    return known == state_->known.end() ? 0 : known->second.icon;
}

} // namespace wincpp::taskmgr
