#include "serve.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

#include <shlobj.h>
#include <winioctl.h>

#include <wil/resource.h>

#include <wincpp/content.h>
#include <wincpp/files.h>
#include <wincpp/index.h>
#include <wincpp/pipe.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

namespace wincpp::search {

namespace {

struct Journal {
    std::uint64_t id = 0;
    std::int64_t next = 0;
};

struct State {
    wchar_t drive = L'C';
    wil::unique_hfile volume;
    std::shared_mutex lock; // index, journal_id and usn belong together: a snapshot needs all three from one moment
    index::Index index;
    std::uint64_t journal_id = 0;
    std::int64_t usn = 0;
    std::atomic<bool> ready{false};
};

void say(const std::wstring& line) {
    write_err(line + L"\n");
}

/// The snapshot lies in the serving account's own local data folder: for SYSTEM that is a folder users cannot write
/// to, so nobody can hand the server a made-up index.
std::filesystem::path snapshot_path(wchar_t drive) {
    wil::unique_cotaskmem_string folder;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &folder))) {
        return {};
    }
    return std::filesystem::path(folder.get()) / L"WinCpp" / (std::wstring(L"search-index-") + drive + L".bin");
}

/// The drive's change journal; made when the drive has none (32 MB, as Windows itself makes it).
bool journal_of(State& state, Journal& out, DWORD& code) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        USN_JOURNAL_DATA_V0 data = {};
        DWORD got = 0;
        if (DeviceIoControl(state.volume.get(), FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &data, sizeof(data), &got, nullptr)) {
            out = {data.UsnJournalID, data.NextUsn};
            return true;
        }
        code = GetLastError();
        if (attempt != 0 || (code != ERROR_JOURNAL_NOT_ACTIVE && code != ERROR_JOURNAL_DELETE_IN_PROGRESS)) {
            return false;
        }
        CREATE_USN_JOURNAL_DATA make = {32ULL << 20, 8ULL << 20};
        if (!DeviceIoControl(state.volume.get(), FSCTL_CREATE_USN_JOURNAL, &make, sizeof(make), nullptr, 0, &got, nullptr)) {
            code = GetLastError();
            return false;
        }
    }
    return false;
}

/// Every file name of the drive, into a new index. The journal position is read before, so that following the
/// journal from there repeats whatever changed while the names were read.
bool scan(State& state, const Journal& journal, index::Index& into, DWORD& code) {
    MFT_ENUM_DATA_V0 from = {0, 0, journal.next};
    std::vector<std::uint8_t> buffer(1U << 20);
    for (;;) {
        DWORD got = 0;
        if (!DeviceIoControl(state.volume.get(), FSCTL_ENUM_USN_DATA, &from, sizeof(from), buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
            code = GetLastError();
            return code == ERROR_HANDLE_EOF;
        }
        const auto next = index::usn_records(std::span<const std::uint8_t>(buffer.data(), got), [&into](const index::Change& change) {
            into.insert(change.file, change.parent, change.name);
        });
        if (!next || *next <= from.StartFileReferenceNumber) {
            return true; // no progress: the end
        }
        from.StartFileReferenceNumber = *next;
    }
}

/// Applies journal records as they come, until the journal cannot be followed any more or a stop is asked for.
/// Returns the Windows error that ended it.
DWORD follow(State& state, std::stop_token stop) {
    std::vector<std::uint8_t> buffer(1U << 16);
    while (!stop.stop_requested()) {
        READ_USN_JOURNAL_DATA_V0 read = {};
        {
            std::shared_lock guard(state.lock);
            read.StartUsn = state.usn;
            read.UsnJournalID = state.journal_id;
        }
        read.ReasonMask = index::kReasonCreate | index::kReasonDelete | index::kReasonRenameNew;
        read.Timeout = 1;        // with BytesToWaitFor: come back after a second also when nothing changed,
        read.BytesToWaitFor = 1; // so that a stop is noticed
        DWORD got = 0;
        if (!DeviceIoControl(state.volume.get(), FSCTL_READ_USN_JOURNAL, &read, sizeof(read), buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
            return GetLastError();
        }
        std::vector<index::Change> changes;
        const auto next = index::usn_records(std::span<const std::uint8_t>(buffer.data(), got), [&changes](const index::Change& change) { changes.push_back(change); });
        if (!next) {
            return ERROR_INVALID_DATA;
        }
        if (changes.empty() && static_cast<std::int64_t>(*next) == read.StartUsn) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200)); // nothing new
            continue;
        }
        std::unique_lock guard(state.lock);
        for (const index::Change& change : changes) {
            state.index.apply(change);
        }
        state.usn = static_cast<std::int64_t>(*next);
    }
    return ERROR_SUCCESS;
}

bool save(State& state) {
    const std::filesystem::path path = snapshot_path(state.drive);
    if (path.empty()) {
        return false;
    }
    std::vector<std::uint8_t> bytes;
    {
        std::shared_lock guard(state.lock);
        bytes = state.index.snapshot(state.journal_id, state.usn);
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    return static_cast<bool>(write_file_atomic(path, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())));
}

/// The saved index, when it belongs to this journal and is not from its future.
bool load(State& state, const Journal& journal) {
    const std::filesystem::path path = snapshot_path(state.drive);
    if (path.empty()) {
        return false;
    }
    const auto file = read_file(path);
    if (!file || !file.value()) {
        return false;
    }
    const std::string& bytes = *file.value();
    auto loaded = index::Index::load(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()));
    if (!loaded) {
        say(loaded.error().message);
        return false;
    }
    if (loaded.value().journal_id != journal.id || loaded.value().usn < 0 || loaded.value().usn > journal.next) {
        return false; // another journal: what changed in between is unknown
    }
    std::unique_lock guard(state.lock);
    state.index = std::move(loaded.value().index);
    state.journal_id = journal.id;
    state.usn = loaded.value().usn;
    return true;
}

/// Builds the index, then keeps it current; reads everything again, with growing pauses, when the journal was
/// deleted or overran.
void maintain(State& state, std::stop_token stop) {
    const std::wstring pipe_name = pipe::search_pipe(state.drive);
    int pause = 1;
    for (bool first = true; !stop.stop_requested(); first = false) {
        Journal journal;
        DWORD code = 0;
        if (!journal_of(state, journal, code)) {
            say(tf<Text::search_no_journal>(state.drive, code));
        } else if (first && load(state, journal)) {
            state.ready = true;
            say(tf<Text::search_from_snapshot>(state.drive, state.index.live(), pipe_name));
        } else {
            const auto started = std::chrono::steady_clock::now();
            index::Index fresh;
            if (scan(state, journal, fresh, code)) {
                fresh.shrink();
                const std::size_t names = fresh.live();
                {
                    std::unique_lock guard(state.lock);
                    state.index = std::move(fresh);
                    state.journal_id = journal.id;
                    state.usn = journal.next;
                }
                state.ready = true;
                wchar_t seconds[32] = {};
                std::swprintf(seconds, std::size(seconds), L"%.1f", std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
                say(tf<Text::search_ready>(state.drive, names, std::wstring_view(seconds), pipe_name));
                save(state);
                pause = 1;
            } else {
                say(tf<Text::search_scan_failed>(state.drive, code));
            }
        }
        if (state.ready) {
            const auto followed_from = std::chrono::steady_clock::now();
            code = follow(state, stop);
            if (stop.stop_requested()) {
                return;
            }
            say(tf<Text::search_rebuilding>(state.drive, code));
            if (std::chrono::steady_clock::now() - followed_from > std::chrono::minutes(10)) {
                pause = 1; // it held for a while: not a drive that fails every time
            }
        }
        // the old index keeps answering meanwhile
        std::mutex quiet;
        std::condition_variable_any wake;
        std::unique_lock guard(quiet);
        wake.wait_for(guard, stop, std::chrono::seconds(pause), [] { return false; });
        pause = std::min(pause * 2, 300);
    }
}

void save_now_and_then(State& state, std::stop_token stop) {
    std::mutex quiet;
    std::condition_variable_any wake;
    std::int64_t saved_at = -1;
    while (!stop.stop_requested()) {
        std::unique_lock guard(quiet);
        wake.wait_for(guard, stop, std::chrono::minutes(10), [] { return false; });
        std::int64_t now = 0;
        {
            std::shared_lock read(state.lock);
            now = state.usn;
        }
        if (!stop.stop_requested() && state.ready && now != saved_at && save(state)) {
            saved_at = now;
        }
    }
}

pipe::Frame answer(State& state, const pipe::Frame& request) {
    using pipe::Frame, pipe::Kind;
    if (request.kind == Kind::list) {
        // names only: the asking program reads the files itself, with its user's rights
        const auto list = content::parse_list_request(request.payload);
        if (!list || static_cast<wchar_t>(list->folder[0] & ~0x20) != state.drive) {
            return Frame{Kind::error, to_utf8(t(Text::search_bad_list))};
        }
        std::shared_lock guard(state.lock);
        if (!state.ready) {
            return Frame{Kind::error, to_utf8(tf<Text::search_building>(state.drive, state.index.live()))};
        }
        return Frame{Kind::reply, index::to_reply(state.index.files_under(list->folder, list->extensions, static_cast<char>(state.drive), pipe::kMaxReply - 64))};
    }
    if (request.kind != Kind::search) {
        return Frame{Kind::error, to_utf8(t(Text::search_unknown_kind))};
    }
    const std::vector<std::string> words = index::split_words(request.payload);
    if (words.empty()) {
        return Frame{Kind::error, to_utf8(t(Text::search_no_words))};
    }
    std::shared_lock guard(state.lock);
    if (!state.ready) {
        return Frame{Kind::error, to_utf8(tf<Text::search_building>(state.drive, state.index.live()))};
    }
    return Frame{Kind::reply, index::to_reply(state.index.query(words, static_cast<char>(state.drive)))};
}

} // namespace

int serve(wchar_t drive, std::wstring_view allow_sid) {
    State state;
    state.drive = drive;
    const std::wstring path = std::wstring(LR"(\\.\)") + drive + L':';
    state.volume.reset(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!state.volume) {
        say(tf<Text::mft_open_failed>(drive, GetLastError()));
        return 3;
    }
    // the pipe first: a second server for the same drive stops here, before it reads anything
    auto server = pipe::Server::create(pipe::search_pipe(drive), allow_sid);
    if (!server) {
        say(server.error().message);
        return 1;
    }
    std::jthread keeper([&state](std::stop_token stop) { maintain(state, stop); });
    std::jthread saver([&state](std::stop_token stop) { save_now_and_then(state, stop); });
    while (server.value().serve_one([&state](const pipe::Frame& request) { return answer(state, request); })) {
    }
    return 1; // the pipe broke; the threads are stopped and joined on the way out
}

int serve_all(std::wstring_view allow_sid) {
    std::vector<wchar_t> drives;
    const DWORD present = GetLogicalDrives();
    for (wchar_t drive = L'A'; drive <= L'Z'; ++drive) {
        const std::wstring root = std::wstring(1, drive) + L":\\";
        wchar_t file_system[16] = {};
        if ((present & (1U << (drive - L'A'))) != 0 && GetDriveTypeW(root.c_str()) == DRIVE_FIXED &&
            GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, file_system, static_cast<DWORD>(std::size(file_system))) &&
            std::wstring_view(file_system) == L"NTFS") {
            drives.push_back(drive);
        }
    }
    if (drives.empty()) {
        say(std::wstring(t(Text::search_no_drives)));
        return 1;
    }
    const std::wstring allow(allow_sid);
    std::atomic<int> worst{0};
    {
        std::vector<std::jthread> servers;
        for (const wchar_t drive : drives) {
            servers.emplace_back([drive, &allow, &worst] { worst = std::max(worst.load(), serve(drive, allow)); });
        }
    } // joined: every server has ended
    return worst;
}

} // namespace wincpp::search
