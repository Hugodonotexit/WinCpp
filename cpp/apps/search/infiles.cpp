#include "infiles.h"

#include "docfilter.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

#include <windows.h>

#include <shlobj.h>

#include <wil/resource.h>

#include <wincpp/doctext.h>
#include <wincpp/files.h>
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
    std::uint64_t written = 0;
};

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
            files.push_back({std::move(path), written});
        }
    });
    std::sort(files.begin(), files.end(), [](const Candidate& a, const Candidate& b) { return a.written != b.written ? a.written > b.written : a.path < b.path; });

    std::vector<std::size_t> hits;
    std::atomic<std::size_t> opened{0};
    next = 0;
    each_thread([&] {
        for (std::size_t i = next++; i < files.size() && alive(); i = next++) {
            {
                const std::lock_guard guard(lock);
                if (hits.size() >= content::kMaxHits) {
                    return;
                }
            }
            // with this user's rights: a file they may not read is skipped
            bool holds = false;
            const doctext::Kind kind = doctext::kind_of(to_utf8(files[i].path));
            if (kind == doctext::Kind::filter) {
                const auto text = filtered_text(files[i].path); // Windows' filter, in a process apart
                if (!text) {
                    continue;
                }
                holds = index::lower(*text).find(query.phrase) != std::string::npos;
            } else {
                const auto bytes = read_file(files[i].path);
                if (!bytes || !bytes.value()) {
                    continue;
                }
                if (kind == doctext::Kind::ooxml) {
                    const auto text = doctext::ooxml_text(*bytes.value());
                    holds = text && index::lower(*text).find(query.phrase) != std::string::npos;
                } else {
                    holds = content::holds(*bytes.value(), query.phrase);
                }
            }
            ++opened;
            if (holds) {
                const std::lock_guard guard(lock);
                hits.push_back(i);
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
    return std::optional<InFiles>(std::move(out));
}

} // namespace wincpp::search
