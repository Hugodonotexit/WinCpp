#include "infiles.h"

#include "docfilter.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <thread>

#include <windows.h>

#include <shlobj.h>

#include <wil/resource.h>

#include <wincpp/doctext.h>
#include <wincpp/files.h>
#include <wincpp/fingerprint.h>
#include <wincpp/index.h>
#include <wincpp/pipe.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

namespace wincpp::search {

namespace {

// offline, recall on open, recall on data access: reading a cloud placeholder would download it
constexpr DWORD kInCloud = 0x1000 | 0x40000 | 0x400000;

struct Candidate {
    std::wstring path;
    std::string name; // as the index names it: the key of its fingerprint
    std::uint64_t written = 0, size = 0;
};

/// The memory of earlier searches lies with the user's own data: it is made of their files' contents.
std::filesystem::path memory_file() {
    wil::unique_cotaskmem_string local;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        return {};
    }
    return std::filesystem::path(local.get()) / L"WinCpp" / L"search-fingerprints.bin";
}

void each_thread(const std::function<void()>& work) {
    // more threads than cores: they mostly wait for the disk
    const unsigned threads = std::clamp(std::thread::hardware_concurrency() * 2, 2U, 32U);
    std::vector<std::jthread> pool;
    for (unsigned i = 0; i < threads; ++i) {
        pool.emplace_back(work);
    }
}

} // namespace

Result<std::optional<InFiles>> find_in_files(const content::Query& query, const std::function<bool()>& alive) {
    std::string folder;
    if (query.folder) {
        folder = *query.folder;
    } else {
        wil::unique_cotaskmem_string profile;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &profile))) {
            return Error{std::wstring(t(Text::search_no_folder))};
        }
        folder = to_utf8(profile.get());
    }
    if (folder.size() < 2 || folder[1] != ':') {
        return Error{std::wstring(t(Text::search_no_folder))};
    }
    const auto drive = static_cast<wchar_t>(folder[0] & ~0x20);
    const auto reply = pipe::ask(pipe::search_pipe(drive), pipe::Frame{pipe::Kind::list, content::list_request(folder, query.extensions)}, true);
    if (!reply) {
        return reply.error();
    }
    if (!reply.value()) {
        return std::optional<InFiles>{};
    }
    if (reply.value()->kind != pipe::Kind::reply) {
        return Error{reply.value()->kind == pipe::Kind::error ? to_wide(reply.value()->payload) : std::wstring(t(Text::idx_bad_reply))};
    }
    const auto listed = index::from_reply(reply.value()->payload);
    if (!listed) {
        return listed.error();
    }
    InFiles out;
    out.cut = listed.value().total > listed.value().paths.size();

    // the files worth reading: there, not huge, not only in the cloud; most recently changed first
    std::vector<Candidate> files;
    std::mutex lock;
    std::atomic<std::size_t> next{0};
    const std::vector<std::string>& names = listed.value().paths;
    each_thread([&] {
        for (std::size_t i = next++; i < names.size() && alive(); i = next++) {
            if (content::skipped(names[i], !query.folder.has_value())) {
                continue;
            }
            std::wstring path = to_wide(names[i]);
            WIN32_FILE_ATTRIBUTE_DATA data = {};
            if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) || (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | kInCloud)) != 0) {
                continue;
            }
            const std::uint64_t size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            if (size == 0 || size > (doctext::kind_of(names[i]) == doctext::Kind::plain ? content::kMaxFileBytes : content::kMaxDocumentBytes)) {
                continue;
            }
            const std::uint64_t written = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
            const std::lock_guard guard(lock);
            files.push_back({std::move(path), names[i], written, size});
        }
    });
    std::sort(files.begin(), files.end(), [](const Candidate& a, const Candidate& b) { return a.written != b.written ? a.written > b.written : a.path < b.path; });

    // what earlier searches learned: a file that is as it was then, and surely lacks the phrase, is not read again
    const std::filesystem::path memory_path = memory_file();
    fingerprint::Store memory;
    bool keep_memory = !memory_path.empty();
    if (keep_memory) {
        if (const auto bytes = read_file(memory_path); bytes && bytes.value()) {
            auto parsed = fingerprint::parse(*bytes.value());
            keep_memory = parsed.has_value(); // another version's file is left alone
            if (parsed) {
                memory = std::move(*parsed);
            }
        }
    }
    std::vector<std::pair<std::size_t, std::string>> learned; // which file, its set

    std::vector<std::size_t> hits;
    std::atomic<std::size_t> opened{0}, known{0};
    next = 0;
    each_thread([&] {
        for (std::size_t i = next++; i < files.size() && alive(); i = next++) {
            {
                const std::lock_guard guard(lock);
                if (hits.size() >= content::kMaxHits) {
                    return;
                }
            }
            // the memory is only read here, so it needs no lock
            const auto remembered = memory.find(files[i].name);
            const bool fresh = remembered != memory.end() && remembered->second.size == files[i].size && remembered->second.written == files[i].written;
            if (fresh && !fingerprint::may_hold(remembered->second.set, query.phrase)) {
                ++known;
                continue;
            }
            // with this user's rights: a file they may not read is skipped
            bool holds = false;
            std::string lowered; // the text the phrase is looked for in
            const doctext::Kind kind = doctext::kind_of(files[i].name);
            if (kind == doctext::Kind::filter) {
                const auto text = filtered_text(files[i].path); // Windows' filter, in a process apart
                if (!text) {
                    continue;
                }
                lowered = index::lower(*text);
                holds = lowered.find(query.phrase) != std::string::npos;
            } else {
                const auto bytes = read_file(files[i].path);
                if (!bytes || !bytes.value()) {
                    continue;
                }
                if (kind == doctext::Kind::ooxml) {
                    const auto text = doctext::ooxml_text(*bytes.value());
                    lowered = text ? index::lower(*text) : std::string();
                    holds = text && lowered.find(query.phrase) != std::string::npos;
                } else {
                    holds = content::holds(*bytes.value(), query.phrase);
                    if (!fresh) {
                        lowered = content::searchable(*bytes.value());
                    }
                }
            }
            ++opened;
            std::string set = fresh ? std::string() : fingerprint::make(lowered);
            const std::lock_guard guard(lock);
            if (holds) {
                hits.push_back(i);
            }
            if (!fresh) {
                learned.emplace_back(i, std::move(set));
            }
        }
    });
    std::sort(hits.begin(), hits.end()); // back into "newest first"
    if (hits.size() > content::kMaxHits) {
        hits.resize(content::kMaxHits);
    }
    for (const std::size_t i : hits) {
        out.paths.push_back(std::move(files[i].path));
    }
    out.read = opened;
    out.known = known;
    if (keep_memory && !learned.empty()) {
        if (memory.size() + learned.size() > fingerprint::kMaxEntries) {
            memory.clear(); // full: start over with what is searched now
        }
        for (auto& [i, set] : learned) {
            memory.insert_or_assign(files[i].name, fingerprint::Entry{files[i].size, files[i].written, std::move(set)});
        }
        std::error_code ec;
        std::filesystem::create_directories(memory_path.parent_path(), ec);
        (void)write_file_atomic(memory_path, fingerprint::format(memory)); // a memory: a failed write costs time, nothing else
    }
    return std::optional<InFiles>(std::move(out));
}

} // namespace wincpp::search
