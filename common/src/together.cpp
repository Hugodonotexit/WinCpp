#include <wincpp/together.h>

#include <deque>
#include <filesystem>
#include <string>

#include <wil/resource.h>

#include <wincpp/files.h>

namespace wincpp::together {

namespace {

struct Waiting {
    Start start;
    std::wstring arguments;
    bool own;
};
struct Frame {
    bool looped = false; // it reached its message loop
    bool left = false;   // its window went away before that
};
struct State {
    HINSTANCE instance = nullptr;
    std::deque<Waiting> waiting;
    std::vector<Frame> frames; // the starts that have not returned, the newest last
    int live = 0;              // programs that are started and have not left
    bool pumped = false;       // the one loop runs or has run
    int own_code = 0, loop_code = 0;
    wil::unique_mutex_nothrow starting; // held from the first start to the loop: two exes do not both make a program's window
};
State g;

void let_others_start() {
    if (g.starting) {
        ReleaseMutex(g.starting.get());
        g.starting.reset();
    }
}

/// Starts what waits, one inside the other: each start comes back only when the loop has ended, or early when
/// its program has nothing to wait for (a copy runs already).
void start_waiting() {
    while (!g.waiting.empty() && !g.pumped) {
        const Waiting next = std::move(g.waiting.front());
        g.waiting.pop_front();
        g.frames.emplace_back();
        ++g.live;
        const int code = next.start(g.instance, next.arguments.c_str());
        const Frame frame = g.frames.back();
        g.frames.pop_back();
        if (!frame.looped && !frame.left) {
            --g.live; // it came back without ever waiting
        }
        if (next.own) {
            g.own_code = code;
        }
    }
}

std::wstring_view trimmed(std::wstring_view text) {
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t')) {
        text.remove_suffix(1);
    }
    return text;
}

bool start_quietly(const std::filesystem::path& exe) {
    std::wstring line = L"\"" + exe.native() + L"\" " + std::wstring(kQuiet);
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information made;
    return CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &made) != FALSE;
}

} // namespace

Plan plan(std::size_t own, std::span<const bool> installed) {
    Plan out;
    for (std::size_t i = 0; i < own && i < installed.size(); ++i) {
        if (installed[i]) {
            out.hand_to = i;
            return out;
        }
    }
    for (std::size_t i = installed.size(); i > own + 1; --i) {
        if (installed[i - 1]) {
            out.run.push_back(i - 1);
        }
    }
    out.run.push_back(own);
    return out;
}

int main(HINSTANCE instance, const wchar_t* arguments, std::span<const Start> starts, std::size_t own) {
    const std::wstring_view rest = trimmed(arguments != nullptr ? arguments : L"");
    Plan todo;
    todo.run.push_back(own);
    const bool quiet = rest == kQuiet;
    if (rest.empty() || quiet) {
        // installed: <root>\<component>\<exe>. In a build folder nothing is found, and the program runs alone
        const std::filesystem::path root = exe_path().parent_path().parent_path();
        std::array<bool, kPrograms.size()> installed{};
        std::error_code ec;
        for (std::size_t i = 0; i < kPrograms.size(); ++i) {
            installed[i] = i != own && std::filesystem::is_regular_file(root / kPrograms[i].component / kPrograms[i].exe, ec);
        }
        todo = plan(own, installed);
        if (todo.hand_to && start_quietly(root / kPrograms[*todo.hand_to].component / kPrograms[*todo.hand_to].exe)) {
            return 0;
        }
        if (todo.hand_to) {
            todo = plan(own, std::array<bool, kPrograms.size()>{}); // it did not start: alone, then
        }
        g.starting.reset(CreateMutexW(nullptr, FALSE, L"Local\\WinCppTogether"));
        if (g.starting && WaitForSingleObject(g.starting.get(), 15'000) == WAIT_TIMEOUT) {
            g.starting.reset(); // somebody holds it for a message box: each start still looks for its own window
        }
        if (quiet && FindWindowW(kPrograms[own].window, nullptr) != nullptr) {
            let_others_start();
            return 0; // it waits already
        }
    }
    return run(instance, quiet ? L"" : arguments, starts, own, todo);
}

int run(HINSTANCE instance, const wchar_t* arguments, std::span<const Start> starts, std::size_t own, const Plan& todo) {
    g.instance = instance;
    g.waiting.clear();
    g.frames.clear();
    g.live = g.own_code = g.loop_code = 0;
    g.pumped = false;
    for (const std::size_t i : todo.run) {
        if (i < starts.size() && starts[i] != nullptr) {
            g.waiting.push_back({starts[i], i == own ? std::wstring(arguments != nullptr ? arguments : L"") : std::wstring(), i == own});
        }
    }
    start_waiting();
    let_others_start();
    return g.own_code;
}

int loop() {
    if (!g.frames.empty()) {
        g.frames.back().looped = true;
    }
    start_waiting();
    if (!g.pumped) {
        g.pumped = true;
        let_others_start();
        MSG m{};
        if (g.live > 0) {
            while (GetMessageW(&m, nullptr, 0, 0) > 0) { // leave() posts the end once nobody is left
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
        }
        g.loop_code = m.message == WM_QUIT ? static_cast<int>(m.wParam) : 0;
    }
    return g.loop_code;
}

void leave() {
    --g.live;
    if (!g.frames.empty() && !g.frames.back().looped) {
        g.frames.back().left = true; // during its own start: only that program's window can have gone
    }
    if (g.pumped && g.live <= 0) {
        PostQuitMessage(0);
    }
}

} // namespace wincpp::together
