// wincpp-search <words> [--top N]         asks the index server of every drive and prints the best matches
// wincpp-search text:<phrase> [*.ext ...] [C:\folder]  looks inside files: the server names them, this program reads them
// wincpp-search --serve X: [--allow SID]  is the index server of one NTFS drive (serve.cpp); needs administrator rights
// wincpp-search --serve-all [--allow SID] is the server of every fixed NTFS drive; the installed SYSTEM task runs this
// shortcut: inside files nothing is remembered between searches, so every search reads the files again.
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <windows.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/index.h>
#include <wincpp/pipe.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

#include "docfilter.h"
#include "infiles.h"
#include "serve.h"

using namespace wincpp;

namespace {

/// 'C' for "C:" or "c:\"; 0 for anything else.
wchar_t drive_of(std::wstring_view text) {
    if (text.size() < 2 || text.size() > 3 || text[1] != L':' || (text.size() == 3 && text[2] != L'\\')) {
        return 0;
    }
    const wchar_t letter = static_cast<wchar_t>(text[0] & ~0x20);
    return letter >= L'A' && letter <= L'Z' ? letter : wchar_t{0};
}

int ask_in_files(const content::Query& query) {
    const auto found = search::find_in_files(query, [] { return true; });
    if (!found) {
        write_err(found.error().message + L"\n");
        return 1;
    }
    if (!found.value()) {
        write_err(std::wstring(t(Text::search_no_server)) + L"\n");
        return 1;
    }
    std::wstring out;
    for (const std::wstring& path : found.value()->paths) {
        out += path + L"\n";
    }
    write_out(out);
    write_err(tf<Text::search_in_files_total>(found.value()->paths.size(), found.value()->read, found.value()->known) + L"\n");
    if (found.value()->cut) {
        write_err(std::wstring(t(Text::search_in_files_cut)) + L"\n");
    }
    return found.value()->paths.empty() ? 1 : 0;
}

int ask_all(const std::wstring& typed, std::size_t top) {
    const std::string question = to_utf8(typed);
    if (const auto query = content::parse(question)) {
        return ask_in_files(*query);
    }
    const std::vector<std::string> words = index::split_words(question);
    if (words.empty()) {
        write_err(std::wstring(t(Text::search_no_words)) + L"\n");
        return 2;
    }
    std::vector<std::string> paths;
    std::size_t total = 0, answered = 0;
    bool failed = false;
    const DWORD drives = GetLogicalDrives();
    // every drive is asked at the same time: each has a server of its own, and the answer takes as long as the
    // slowest of them, not as all of them together
    std::vector<wchar_t> letters;
    for (wchar_t drive = L'A'; drive <= L'Z'; ++drive) {
        if ((drives & (1U << (drive - L'A'))) != 0) {
            letters.push_back(drive);
        }
    }
    std::vector<Result<std::optional<pipe::Frame>>> replies(letters.size(), std::optional<pipe::Frame>());
    {
        std::vector<std::jthread> asking;
        for (std::size_t i = 1; i < letters.size(); ++i) {
            // only a pipe of the system or an administrator: any user can make a pipe of this name while no server runs
            asking.emplace_back([&, i] { replies[i] = pipe::ask(pipe::search_pipe(letters[i]), pipe::Frame{pipe::Kind::search, question}, true); });
        }
        if (!letters.empty()) {
            replies[0] = pipe::ask(pipe::search_pipe(letters[0]), pipe::Frame{pipe::Kind::search, question}, true);
        }
    } // joined here
    for (std::size_t i = 0; i < letters.size(); ++i) {
        const wchar_t drive = letters[i];
        const auto& reply = replies[i];
        if (!reply) {
            write_err(tf<Text::search_drive_failed>(drive, reply.error().message) + L"\n");
            failed = true;
            continue;
        }
        if (!reply.value()) {
            continue; // no server for this drive
        }
        const pipe::Frame& frame = *reply.value();
        if (frame.kind != pipe::Kind::reply) {
            write_err(tf<Text::search_drive_failed>(drive, frame.kind == pipe::Kind::error ? to_wide(frame.payload) : std::wstring(t(Text::idx_bad_reply))) + L"\n");
            failed = true;
            continue;
        }
        const auto hits = index::from_reply(frame.payload);
        if (!hits) {
            write_err(tf<Text::search_drive_failed>(drive, hits.error().message) + L"\n");
            failed = true;
            continue;
        }
        ++answered;
        total += hits.value().total;
        paths.insert(paths.end(), hits.value().paths.begin(), hits.value().paths.end());
    }
    if (answered == 0) {
        if (!failed) {
            write_err(std::wstring(t(Text::search_no_server)) + L"\n");
        }
        return 1;
    }
    index::sort_ranked(paths, words);
    if (paths.size() > top) {
        paths.resize(top);
    }
    std::wstring out;
    for (const std::string& path : paths) {
        out += to_wide(path) + L"\n";
    }
    write_out(out);
    write_err(tf<Text::search_total>(paths.size(), total) + L"\n");
    return total == 0 ? 1 : 0;
}

} // namespace

/// A task of Windows starts its program below the usual priority, for the processor and for memory: right for
/// work nobody waits for, wrong for a server whose answer somebody is waiting for. Measured as installed: answers
/// took 3 to 17 ms by turns, and now and then 200 ms, while the question itself needs 3 ms.
static void serve_at_usual_priority() {
    SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
    MEMORY_PRIORITY_INFORMATION memory = {MEMORY_PRIORITY_NORMAL};
    SetProcessInformation(GetCurrentProcess(), ProcessMemoryPriority, &memory, sizeof(memory));
}

int wmain(int argc, wchar_t** argv) {
    if (const auto done = search::serve_filter()) {
        return *done; // this process only reads one document for another
    }
    apply_configured_language();
    const std::vector<std::wstring_view> args(argv + (argc > 0 ? 1 : 0), argv + argc);
    if (args.empty() || args[0] == L"--help" || args[0] == L"-h" || args[0] == L"/?") {
        write_out(std::wstring(t(Text::search_usage)) + L"\n");
        return args.empty() ? 2 : 0;
    }
    if (args[0] == L"--serve-all") {
        const bool allow = args.size() == 3 && args[1] == L"--allow";
        if (args.size() != 1 && !allow) {
            write_err(std::wstring(t(Text::search_usage)) + L"\n");
            return 2;
        }
        serve_at_usual_priority();
        return search::serve_all(allow ? args[2] : std::wstring_view());
    }
    if (args[0] == L"--serve") {
        const wchar_t drive = args.size() >= 2 ? drive_of(args[1]) : wchar_t{0};
        const bool allow = args.size() == 4 && args[2] == L"--allow";
        if (drive == 0 || (args.size() != 2 && !allow)) {
            write_err(std::wstring(t(Text::search_bad_drive)) + L"\n");
            return 2;
        }
        serve_at_usual_priority();
        return search::serve(drive, allow ? args[3] : std::wstring_view());
    }
    std::wstring typed;
    std::size_t top = 20;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == L"--top" && i + 1 < args.size()) {
            std::size_t value = 0;
            for (const wchar_t c : args[++i]) {
                value = c >= L'0' && c <= L'9' && value < 100'000 ? value * 10 + static_cast<std::size_t>(c - L'0') : 100'000;
            }
            top = std::clamp<std::size_t>(value, 1, 1000);
        } else {
            typed += (typed.empty() ? L"" : L" ") + std::wstring(args[i]);
        }
    }
    return ask_all(typed, top);
}
