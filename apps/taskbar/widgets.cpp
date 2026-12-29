#include "widgets.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include <wil/resource.h>

#include <wincpp/processes.h>

#include "extcore.h"

namespace wincpp::taskbar::widgets {

namespace {

constexpr DWORD kAgain = 60; // seconds until a program that should have stayed is started again

struct Running {
    std::string id, commit;
    std::filesystem::path folder;
    ext::Widget widget;
    wil::unique_event stop;
    wil::unique_handle job; // everything the program starts, ended together
    std::mutex lock;
    std::wstring text;      // under `lock`
    std::thread thread;

    ~Running() {
        stop.SetEvent();
        TerminateJobObject(job.get(), 1); // the pipe breaks, and the thread sees it
        if (thread.joinable()) {
            thread.join();
        }
    }
};

HWND g_bar = nullptr;
UINT g_message = 0;
std::vector<std::unique_ptr<Running>> g_running;
std::vector<Shown> g_shown;
std::vector<std::size_t> g_places; // of g_shown in g_running

void say(Running& one, std::wstring text) {
    {
        const std::lock_guard guard(one.lock);
        if (one.text == text) {
            return;
        }
        one.text = std::move(text);
    }
    PostMessageW(g_bar, g_message, 0, 0);
}

/// Starts the program and shows its lines until it ends.
void run_once(Running& one) {
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), nullptr, TRUE};
    wil::unique_handle read, write;
    if (!CreatePipe(&read, &write, &inherit, 0) || !SetHandleInformation(read.get(), HANDLE_FLAG_INHERIT, 0)) {
        return;
    }
    const wil::unique_hfile nothing(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));
    // only these two are handed on: several widgets start at once, and one holding another's pipe would keep it open
    HANDLE handles[] = {write.get(), nothing.get()};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<std::byte> buffer(size);
    const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if (size == 0 || !nothing || !InitializeProcThreadAttributeList(list, 1, 0, &size)) {
        return;
    }
    const auto free_list = wil::scope_exit([list] { DeleteProcThreadAttributeList(list); });
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr)) {
        return;
    }
    STARTUPINFOEXW start = {};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = nothing.get();
    start.StartupInfo.hStdOutput = write.get();
    start.StartupInfo.hStdError = nothing.get();
    start.lpAttributeList = list;
    std::wstring command = ext::command_line(one.folder, one.widget.run);
    wil::unique_process_information process;
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, one.folder.c_str(), &start.StartupInfo, &process)) {
        return;
    }
    if (!AssignProcessToJobObject(one.job.get(), process.hProcess)) { // never one that would outlive the bar
        TerminateProcess(process.hProcess, 1);
        return;
    }
    write.reset(); // ours; the pipe ends when the program closes its own
    ResumeThread(process.hThread);
    std::string line;
    char piece[512];
    DWORD got = 0;
    while (!one.stop.is_signaled() && ReadFile(read.get(), piece, sizeof(piece), &got, nullptr) && got != 0) {
        std::optional<std::string> last; // of several lines at once only the newest counts
        for (const char c : std::string_view(piece, got)) {
            if (c == '\n') {
                last = std::exchange(line, {});
            } else if (line.size() < 512) {
                line += c;
            }
        }
        if (last) {
            say(one, ext::widget_line(*last));
            (void)one.stop.wait(250); // one that writes without a pause waits for us, not the bar for it
        }
    }
    if (!line.empty() && !one.stop.is_signaled()) {
        say(one, ext::widget_line(line)); // a last line without an end
    }
    // it may have closed its output and stayed: what is to run again must have ended first
    const HANDLE either[] = {one.stop.get(), process.hProcess};
    WaitForMultipleObjects(2, either, FALSE, INFINITE);
}

void work(Running& one) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    do {
        run_once(one);
        if (one.widget.every == 0 && !one.stop.is_signaled()) {
            say(one, {}); // it is not there any more: neither is what it said
        }
    } while (!one.stop.wait((one.widget.every != 0 ? one.widget.every : kAgain) * 1000));
}

std::unique_ptr<Running> started(const ext::Installed& from, const ext::Widget& widget) {
    auto one = std::make_unique<Running>();
    one->id = from.extension.id;
    one->commit = from.commit;
    one->folder = from.folder;
    one->widget = widget;
    one->job.reset(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!one->job || !SetInformationJobObject(one->job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)) || !one->stop.try_create(wil::EventOptions::ManualReset, nullptr)) {
        return nullptr;
    }
    one->thread = std::thread([running = one.get()] { work(*running); });
    return one;
}

} // namespace

void load(HWND bar, UINT message) {
    g_bar = bar;
    g_message = message;
    std::vector<std::unique_ptr<Running>> now;
    for (const ext::Installed& from : ext::in_use()) {
        for (const ext::Widget& widget : from.extension.widgets) {
            const auto same = std::ranges::find_if(g_running, [&](const auto& one) { return one != nullptr && one->id == from.extension.id && one->commit == from.commit && one->widget == widget; });
            now.push_back(same != g_running.end() ? std::move(*same) : started(from, widget));
        }
    }
    std::erase(now, nullptr);
    g_running = std::move(now); // the ones left out end here
    PostMessageW(g_bar, g_message, 0, 0);
}

bool take() {
    std::vector<Shown> now;
    std::vector<std::size_t> places;
    for (std::size_t i = 0; i < g_running.size() && now.size() < 8; ++i) {
        const std::lock_guard guard(g_running[i]->lock);
        if (!g_running[i]->text.empty()) {
            now.push_back({g_running[i]->text, g_running[i]->widget.name});
            places.push_back(i);
        }
    }
    const bool changed = !std::ranges::equal(now, g_shown, [](const Shown& a, const Shown& b) { return a.text == b.text && a.name == b.name; });
    g_shown = std::move(now);
    g_places = std::move(places);
    return changed;
}

const std::vector<Shown>& shown() {
    return g_shown;
}

void click(std::size_t at) {
    if (at < g_places.size()) {
        const Running& one = *g_running[g_places[at]];
        if (one.widget.click) {
            (void)run_as_desktop_user(ext::command_line(one.folder, *one.widget.click), one.folder, false);
        }
    }
}

void end() {
    g_running.clear();
    g_shown.clear();
    g_places.clear();
}

} // namespace wincpp::taskbar::widgets
