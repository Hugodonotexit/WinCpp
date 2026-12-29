#include "zipfile.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#include <wil/resource.h>
#include <zlib.h>

#include <wincpp/utf16.h>

namespace wincpp::files::zip {

namespace {

constexpr std::uint64_t kInMemory = 32ULL << 20; // a file up to this size is compressed whole, on a worker
constexpr std::uint64_t kHeld = 512ULL << 20;    // the workers' files that wait to be written together stay under this
constexpr int kLevel = 6;                        // zlib's own middle: what other ZIP programs use

template <typename T>
void put(std::vector<std::uint8_t>& out, T value) {
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        out.push_back(static_cast<std::uint8_t>(static_cast<std::uint64_t>(value) >> (8 * i)));
    }
}

std::uint32_t narrow(std::uint64_t value) {
    return value >= kWide ? static_cast<std::uint32_t>(kWide) : static_cast<std::uint32_t>(value);
}

constexpr std::uint16_t kUtf8 = 0x0800; // the names are UTF-8

/// What is read from the disk before anything is packed.
struct Source {
    std::wstring path;
    std::string name;
    std::uint64_t size = 0;
    FILETIME written{};
    DWORD attributes = 0;
    bool folder = false;
};

bool stopped(const Progress* progress) {
    return progress != nullptr && (progress->cancel || (progress->most != 0 && progress->done > progress->most));
}

void advance(Progress* progress, std::uint64_t bytes) {
    if (progress != nullptr) {
        progress->done += bytes;
    }
}

DWORD walk(const std::wstring& path, const std::string& name, const std::wstring& skip, std::vector<Source>& out, int depth, const Progress* progress) {
    if (stopped(progress)) {
        return ERROR_CANCELLED;
    }
    WIN32_FILE_ATTRIBUTE_DATA facts{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &facts)) {
        return GetLastError();
    }
    const bool folder = (facts.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (!folder) {
        if (_wcsicmp(path.c_str(), skip.c_str()) != 0) {
            out.push_back({path, name, (static_cast<std::uint64_t>(facts.nFileSizeHigh) << 32) | facts.nFileSizeLow, facts.ftLastWriteTime, facts.dwFileAttributes, false});
        }
        return 0;
    }
    out.push_back({path, name + "/", 0, facts.ftLastWriteTime, facts.dwFileAttributes, true});
    if ((facts.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 || depth > 200) {
        return 0; // a link to another folder is listed, not followed: it may lead back here
    }
    WIN32_FIND_DATAW found{};
    const wil::unique_hfind find(FindFirstFileExW((path + L"\\*").c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH));
    if (!find) {
        const DWORD code = GetLastError();
        return code == ERROR_FILE_NOT_FOUND ? 0 : code;
    }
    do {
        const std::wstring_view leaf = found.cFileName;
        if (leaf == L"." || leaf == L"..") {
            continue;
        }
        const std::wstring child = path + L"\\" + std::wstring(leaf);
        const std::string child_name = name + "/" + to_utf8(leaf);
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (const DWORD code = walk(child, child_name, skip, out, depth + 1, progress); code != 0) {
                return code;
            }
        } else if (_wcsicmp(child.c_str(), skip.c_str()) != 0) {
            out.push_back({child, child_name, (static_cast<std::uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow, found.ftLastWriteTime, found.dwFileAttributes, false});
        }
    } while (FindNextFileW(find.get(), &found));
    return 0;
}

Entry entry_of(const Source& source) {
    Entry entry;
    entry.name = source.name;
    entry.attributes = source.attributes;
    FILETIME local{};
    WORD date = 0, time = 0;
    if (FileTimeToLocalFileTime(&source.written, &local) && FileTimeToDosDateTime(&local, &date, &time)) {
        entry.date = date;
        entry.time = time;
    } else {
        entry.date = (1 << 5) | 1; // the first day MS-DOS knows: 1 January 1980
    }
    return entry;
}

wil::unique_hfile open(const std::wstring& path) {
    return wil::unique_hfile(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
}

/// One small file, read and compressed: what a worker hands to the writer.
struct Packed {
    Entry entry;
    std::vector<std::uint8_t> bytes;
    DWORD error = 0;
    bool done = false;
};

/// What a worker keeps from one file to the next: the compressor's own memory is a quarter of a megabyte, and
/// asking for it anew for each of thousands of small files costs more than packing them.
struct Bench {
    z_stream stream{};
    bool ready = false;
    std::vector<std::uint8_t> plain, small;

    Bench() { ready = deflateInit2(&stream, kLevel, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK; }
    ~Bench() {
        if (ready) {
            deflateEnd(&stream);
        }
    }
    Bench(const Bench&) = delete;
    Bench& operator=(const Bench&) = delete;
};

void pack_whole(const Source& source, Packed& out, Bench& bench) {
    out.entry = entry_of(source);
    const wil::unique_hfile file = open(source.path);
    if (!file) {
        out.error = GetLastError();
        return;
    }
    std::vector<std::uint8_t>& plain = bench.plain;
    if (plain.size() < source.size + 1) {
        plain.resize(static_cast<std::size_t>(source.size) + 1); // one more: the read that finds the end fills nothing
    }
    std::size_t have = 0;
    for (;;) { // a file that grew since it was listed is read to its end all the same
        if (have == plain.size()) {
            plain.resize(plain.size() * 2);
        }
        DWORD got = 0;
        if (!ReadFile(file.get(), plain.data() + have, static_cast<DWORD>(std::min<std::size_t>(plain.size() - have, 1U << 30)), &got, nullptr)) {
            out.error = GetLastError();
            return;
        }
        if (got == 0) {
            break;
        }
        have += got;
    }
    out.entry.size = have;
    out.entry.crc = static_cast<std::uint32_t>(crc32(0, plain.data(), static_cast<uInt>(have)));
    if (have > 0 && bench.ready && deflateReset(&bench.stream) == Z_OK) {
        std::vector<std::uint8_t>& small = bench.small;
        if (const uLong bound = deflateBound(&bench.stream, static_cast<uLong>(have)); small.size() < bound) {
            small.resize(bound);
        }
        bench.stream.next_in = plain.data();
        bench.stream.avail_in = static_cast<uInt>(have);
        bench.stream.next_out = small.data();
        bench.stream.avail_out = static_cast<uInt>(small.size());
        const bool whole = deflate(&bench.stream, Z_FINISH) == Z_STREAM_END;
        const std::size_t made = small.size() - bench.stream.avail_out;
        if (whole && made < have) {
            out.entry.method = 8;
            out.entry.packed = made;
            out.bytes.assign(small.begin(), small.begin() + static_cast<std::ptrdiff_t>(made));
            return;
        }
    }
    out.entry.method = 0; // nothing to gain: a picture, a video, an archive
    out.entry.packed = have;
    out.bytes.assign(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(have));
}

/// The archive being written: its bytes go through a buffer, and it knows where the next byte lands.
struct Writer {
    wil::unique_hfile file;
    std::vector<std::uint8_t> buffer;
    std::uint64_t at = 0;
    DWORD error = 0;

    void flush() {
        std::size_t sent = 0;
        while (error == 0 && sent < buffer.size()) {
            DWORD wrote = 0;
            if (!WriteFile(file.get(), buffer.data() + sent, static_cast<DWORD>(buffer.size() - sent), &wrote, nullptr)) {
                error = GetLastError();
            }
            sent += wrote;
        }
        buffer.clear();
    }
    void write(std::span<const std::uint8_t> bytes) {
        if (buffer.size() + bytes.size() > (1U << 20)) {
            flush();
        }
        if (bytes.size() >= (1U << 20)) { // too big for the buffer: straight to the file
            std::size_t sent = 0;
            while (error == 0 && sent < bytes.size()) {
                DWORD wrote = 0;
                if (!WriteFile(file.get(), bytes.data() + sent, static_cast<DWORD>(std::min<std::size_t>(bytes.size() - sent, 1U << 30)), &wrote, nullptr)) {
                    error = GetLastError();
                }
                sent += wrote;
            }
        } else {
            buffer.insert(buffer.end(), bytes.begin(), bytes.end());
        }
        at += bytes.size();
    }
    /// Writes over bytes that are in the file already, and comes back to the end.
    void rewrite(std::uint64_t place, std::span<const std::uint8_t> bytes) {
        flush();
        LARGE_INTEGER to{}, end{};
        to.QuadPart = static_cast<LONGLONG>(place);
        end.QuadPart = static_cast<LONGLONG>(at);
        DWORD wrote = 0;
        if (error == 0 && (!SetFilePointerEx(file.get(), to, nullptr, FILE_BEGIN) || !WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &wrote, nullptr)
                              || !SetFilePointerEx(file.get(), end, nullptr, FILE_BEGIN))) {
            error = GetLastError();
        }
    }
};

/// A big file: compressed piece by piece as it is written, its header filled in afterwards.
DWORD pack_stream(const Source& source, Writer& to, Entry& entry, Progress* progress) {
    entry = entry_of(source);
    entry.offset = to.at;
    entry.method = 8;
    const wil::unique_hfile file = open(source.path);
    if (!file) {
        return GetLastError();
    }
    to.write(local_header(entry, true));
    const std::uint64_t start = to.at;
    z_stream stream{};
    if (deflateInit2(&stream, kLevel, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    const auto end = wil::scope_exit([&stream] { deflateEnd(&stream); });
    std::vector<std::uint8_t> plain(1U << 20), small(1U << 20);
    uLong crc = crc32(0, nullptr, 0);
    for (bool last = false; !last;) {
        if (stopped(progress)) {
            return ERROR_CANCELLED;
        }
        if (to.error != 0) {
            return to.error; // a full disk: no use in reading the rest
        }
        DWORD got = 0;
        if (!ReadFile(file.get(), plain.data(), static_cast<DWORD>(plain.size()), &got, nullptr)) {
            return GetLastError();
        }
        last = got == 0;
        crc = crc32(crc, plain.data(), got);
        entry.size += got;
        advance(progress, got);
        stream.next_in = plain.data();
        stream.avail_in = got;
        do {
            stream.next_out = small.data();
            stream.avail_out = static_cast<uInt>(small.size());
            deflate(&stream, last ? Z_FINISH : Z_NO_FLUSH);
            to.write(std::span<const std::uint8_t>(small.data(), small.size() - stream.avail_out));
        } while (stream.avail_out == 0);
    }
    entry.crc = static_cast<std::uint32_t>(crc);
    entry.packed = to.at - start;
    to.rewrite(entry.offset, local_header(entry, true));
    return to.error;
}

} // namespace

std::vector<std::uint8_t> local_header(const Entry& entry, bool wide) {
    const bool big = wide || entry.size >= kWide || entry.packed >= kWide;
    std::vector<std::uint8_t> out;
    put<std::uint32_t>(out, 0x04034B50);
    put<std::uint16_t>(out, big ? 45 : 20);
    put<std::uint16_t>(out, kUtf8);
    put<std::uint16_t>(out, entry.method);
    put<std::uint16_t>(out, entry.time);
    put<std::uint16_t>(out, entry.date);
    put<std::uint32_t>(out, entry.crc);
    put<std::uint32_t>(out, big ? static_cast<std::uint32_t>(kWide) : static_cast<std::uint32_t>(entry.packed));
    put<std::uint32_t>(out, big ? static_cast<std::uint32_t>(kWide) : static_cast<std::uint32_t>(entry.size));
    put<std::uint16_t>(out, static_cast<std::uint16_t>(entry.name.size()));
    put<std::uint16_t>(out, static_cast<std::uint16_t>(big ? 20 : 0));
    out.insert(out.end(), entry.name.begin(), entry.name.end());
    if (big) {
        put<std::uint16_t>(out, 0x0001);
        put<std::uint16_t>(out, 16);
        put<std::uint64_t>(out, entry.size);
        put<std::uint64_t>(out, entry.packed);
    }
    return out;
}

std::vector<std::uint8_t> directory(std::span<const Entry> entries, std::uint64_t at) {
    std::vector<std::uint8_t> out;
    for (const Entry& entry : entries) {
        std::vector<std::uint8_t> extra;
        if (entry.size >= kWide || entry.packed >= kWide || entry.offset >= kWide) {
            put<std::uint16_t>(extra, 0x0001); // only the values that did not fit, in this order
            put<std::uint16_t>(extra, 0);
            if (entry.size >= kWide) {
                put<std::uint64_t>(extra, entry.size);
            }
            if (entry.packed >= kWide) {
                put<std::uint64_t>(extra, entry.packed);
            }
            if (entry.offset >= kWide) {
                put<std::uint64_t>(extra, entry.offset);
            }
            extra[2] = static_cast<std::uint8_t>(extra.size() - 4);
        }
        put<std::uint32_t>(out, 0x02014B50);
        put<std::uint16_t>(out, 45); // made by: MS-DOS attributes, version 4.5
        put<std::uint16_t>(out, extra.empty() ? 20 : 45);
        put<std::uint16_t>(out, kUtf8);
        put<std::uint16_t>(out, entry.method);
        put<std::uint16_t>(out, entry.time);
        put<std::uint16_t>(out, entry.date);
        put<std::uint32_t>(out, entry.crc);
        put<std::uint32_t>(out, narrow(entry.packed));
        put<std::uint32_t>(out, narrow(entry.size));
        put<std::uint16_t>(out, static_cast<std::uint16_t>(entry.name.size()));
        put<std::uint16_t>(out, static_cast<std::uint16_t>(extra.size()));
        put<std::uint16_t>(out, 0); // no comment
        put<std::uint16_t>(out, 0); // one archive file
        put<std::uint16_t>(out, 0);
        put<std::uint32_t>(out, entry.attributes & 0xFF);
        put<std::uint32_t>(out, narrow(entry.offset));
        out.insert(out.end(), entry.name.begin(), entry.name.end());
        out.insert(out.end(), extra.begin(), extra.end());
    }
    const std::uint64_t size = out.size();
    if (entries.size() >= 0xFFFF || size >= kWide || at >= kWide) {
        put<std::uint32_t>(out, 0x06064B50); // the ZIP64 closing record
        put<std::uint64_t>(out, 44);
        put<std::uint16_t>(out, 45);
        put<std::uint16_t>(out, 45);
        put<std::uint32_t>(out, 0);
        put<std::uint32_t>(out, 0);
        put<std::uint64_t>(out, entries.size());
        put<std::uint64_t>(out, entries.size());
        put<std::uint64_t>(out, size);
        put<std::uint64_t>(out, at);
        put<std::uint32_t>(out, 0x07064B50); // and where it is
        put<std::uint32_t>(out, 0);
        put<std::uint64_t>(out, at + size);
        put<std::uint32_t>(out, 1);
    }
    put<std::uint32_t>(out, 0x06054B50);
    put<std::uint16_t>(out, 0);
    put<std::uint16_t>(out, 0);
    put<std::uint16_t>(out, static_cast<std::uint16_t>(std::min<std::size_t>(entries.size(), 0xFFFF)));
    put<std::uint16_t>(out, static_cast<std::uint16_t>(std::min<std::size_t>(entries.size(), 0xFFFF)));
    put<std::uint32_t>(out, narrow(size));
    put<std::uint32_t>(out, narrow(at));
    put<std::uint16_t>(out, 0);
    return out;
}

std::optional<std::uint64_t> seconds_left(std::uint64_t done, std::uint64_t total, std::uint64_t elapsed_ms) noexcept {
    if (done == 0 || done >= total || elapsed_ms < 2000) {
        return std::nullopt;
    }
    const double left = static_cast<double>(elapsed_ms) / 1000.0 * static_cast<double>(total - done) / static_cast<double>(done);
    return left > 359'999.0 ? std::nullopt : std::optional(static_cast<std::uint64_t>(left) + 1);
}

DWORD pack(const std::wstring& folder, std::span<const std::wstring> names, const std::wstring& zip, Progress* progress) {
    std::vector<Source> sources;
    const std::wstring base = folder.ends_with(L'\\') ? folder.substr(0, folder.size() - 1) : folder;
    for (const std::wstring& name : names) {
        if (name.empty() || name.find_first_of(L"\\/:") != std::wstring::npos || name == L"." || name == L"..") {
            return ERROR_INVALID_NAME; // a name of this folder, never a way out of it
        }
        if (const DWORD code = walk(base + L"\\" + name, to_utf8(name), zip, sources, 0, progress); code != 0) {
            return code;
        }
    }
    if (sources.empty()) {
        return ERROR_FILE_NOT_FOUND;
    }
    if (std::any_of(sources.begin(), sources.end(), [](const Source& s) { return s.name.size() > 0xFFFF; })) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    if (progress != nullptr) {
        std::uint64_t total = 0;
        for (const Source& source : sources) {
            total += source.size;
        }
        progress->total = total;
    }
    Writer to;
    to.file.reset(CreateFileW(zip.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!to.file) {
        return GetLastError();
    }
    to.buffer.reserve(1U << 20);

    // the small files, in the order of the archive: workers take the next one, the writer waits for each in turn
    std::vector<std::size_t> small;
    for (std::size_t i = 0; i < sources.size(); ++i) {
        if (!sources[i].folder && sources[i].size <= kInMemory) {
            small.push_back(i);
        }
    }
    std::vector<Packed> packed(small.size());
    std::mutex lock;
    std::condition_variable ready, room;
    std::size_t next = 0, written = 0; // into `small`: the next to take, the next to write
    std::uint64_t held = 0;
    bool stop = false;
    const std::size_t threads = std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 32);
    const std::size_t window = threads * 8;
    DWORD error = 0;
    std::vector<Entry> entries;
    entries.reserve(sources.size());
    {
        std::vector<std::jthread> workers;
        for (std::size_t t = 0; t < std::min(threads, small.size()); ++t) {
            workers.emplace_back([&] {
                Bench bench;
                for (;;) {
                    std::size_t mine = 0;
                    {
                        std::unique_lock hold(lock);
                        room.wait(hold, [&] { return stop || next >= small.size() || (next - written < window && (held < kHeld || next == written)); });
                        if (stop || next >= small.size()) {
                            return;
                        }
                        mine = next++;
                        held += sources[small[mine]].size;
                    }
                    pack_whole(sources[small[mine]], packed[mine], bench);
                    {
                        const std::scoped_lock hold(lock);
                        packed[mine].done = true;
                    }
                    ready.notify_all();
                }
            });
        }
        std::size_t turn = 0; // into `small`
        for (std::size_t i = 0; i < sources.size() && error == 0; ++i) {
            const Source& source = sources[i];
            if (stopped(progress)) {
                error = ERROR_CANCELLED;
                break;
            }
            if (source.folder) {
                Entry entry = entry_of(source);
                entry.offset = to.at;
                to.write(local_header(entry, false));
                entries.push_back(std::move(entry));
            } else if (source.size > kInMemory) {
                Entry entry;
                error = pack_stream(source, to, entry, progress);
                entries.push_back(std::move(entry));
            } else {
                Packed& one = packed[turn];
                {
                    std::unique_lock hold(lock);
                    ready.wait(hold, [&one] { return one.done; });
                }
                error = one.error;
                if (error == 0) {
                    one.entry.offset = to.at;
                    to.write(local_header(one.entry, false));
                    to.write(one.bytes);
                    advance(progress, source.size);
                    entries.push_back(std::move(one.entry));
                }
                std::vector<std::uint8_t>().swap(one.bytes);
                {
                    const std::scoped_lock hold(lock);
                    held -= std::min(held, source.size);
                    written = ++turn;
                }
                room.notify_all();
            }
            if (error == 0) {
                error = to.error;
            }
        }
        {
            const std::scoped_lock hold(lock);
            stop = true;
        }
        room.notify_all();
    } // the workers are joined here
    if (error == 0) {
        to.write(directory(entries, to.at));
        to.flush();
        error = to.error;
    }
    to.file.reset();
    if (error != 0) {
        DeleteFileW(zip.c_str());
    }
    return error;
}

namespace {

template <typename T>
T get(std::span<const std::uint8_t> bytes, std::size_t place) {
    T value{};
    std::memcpy(&value, bytes.data() + place, sizeof(T)); // the callers have checked the room
    return value;
}

constexpr std::uint32_t kEndMark = 0x06054B50, kWideEndMark = 0x06064B50, kWideWhereMark = 0x07064B50, kListMark = 0x02014B50, kLocalMark = 0x04034B50;
constexpr std::size_t kEndBytes = 22, kListBytes = 46, kLocalBytes = 30;

/// A name as UTF-8: it is that already, or it is in the code page of the old ZIP programs.
std::string name_of(std::string_view raw, bool says_utf8) {
    if (says_utf8 || raw.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), nullptr, 0) > 0) {
        return std::string(raw);
    }
    std::wstring wide(raw.size(), L'\0');
    const int n = MultiByteToWideChar(CP_OEMCP, 0, raw.data(), static_cast<int>(raw.size()), wide.data(), static_cast<int>(wide.size()));
    wide.resize(static_cast<std::size_t>(std::max(n, 0)));
    return to_utf8(wide);
}

bool device_name(std::wstring_view part) {
    std::wstring stem(part.substr(0, part.find(L'.')));
    while (!stem.empty() && stem.back() == L' ') {
        stem.pop_back();
    }
    for (wchar_t& c : stem) {
        c = static_cast<wchar_t>(c >= L'a' && c <= L'z' ? c - 32 : c);
    }
    if (stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL") {
        return true;
    }
    return stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT")) && stem[3] >= L'0' && stem[3] <= L'9';
}

/// A path past the 260 places Windows takes as they are.
std::wstring long_path(const std::wstring& path) {
    return path.size() >= 240 && path.size() > 2 && path[1] == L':' ? LR"(\\?\)" + path : path;
}

bool read_at(HANDLE file, std::uint64_t at, std::uint8_t* to, std::size_t bytes) {
    while (bytes > 0) {
        OVERLAPPED where{};
        where.Offset = static_cast<DWORD>(at);
        where.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD got = 0;
        if (!ReadFile(file, to, static_cast<DWORD>(std::min<std::size_t>(bytes, 1U << 30)), &got, &where) || got == 0) {
            return false;
        }
        at += got;
        to += got;
        bytes -= got;
    }
    return true;
}

bool write_all(HANDLE file, const std::uint8_t* from, std::size_t bytes) {
    while (bytes > 0) {
        DWORD wrote = 0;
        if (!WriteFile(file, from, static_cast<DWORD>(std::min<std::size_t>(bytes, 1U << 30)), &wrote, nullptr) || wrote == 0) {
            return false;
        }
        from += wrote;
        bytes -= wrote;
    }
    return true;
}

/// What an unpacking worker keeps from one file to the next.
struct Unbench {
    z_stream stream{};
    bool ready = false;
    std::vector<std::uint8_t> packed, plain;

    Unbench() : packed(1U << 18), plain(1U << 20) { ready = inflateInit2(&stream, -15) == Z_OK; }
    ~Unbench() {
        if (ready) {
            inflateEnd(&stream);
        }
    }
    Unbench(const Unbench&) = delete;
    Unbench& operator=(const Unbench&) = delete;
};

/// One file of the archive `from`, `size` bytes long, into the new file `path`.
DWORD unpack_one(HANDLE from, std::uint64_t size, const Entry& entry, const std::wstring& path, Unbench& bench, Progress* progress) {
    std::uint8_t head[kLocalBytes] = {};
    if (entry.offset > size || size - entry.offset < kLocalBytes || !read_at(from, entry.offset, head, kLocalBytes) || get<std::uint32_t>(head, 0) != kLocalMark) {
        return ERROR_FILE_CORRUPT;
    }
    std::uint64_t at = entry.offset + kLocalBytes + get<std::uint16_t>(head, 26) + get<std::uint16_t>(head, 28);
    if (at > size || size - at < entry.packed) {
        return ERROR_FILE_CORRUPT;
    }
    wil::unique_hfile out(CreateFileW(long_path(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!out) {
        return GetLastError();
    }
    DWORD code = 0;
    std::uint64_t left = entry.packed, made = 0;
    uLong crc = crc32(0, nullptr, 0);
    if (entry.method == 8) {
        inflateReset(&bench.stream);
    }
    bool ended = entry.method != 8 || entry.packed == 0; // nothing packed: an empty file, or the sizes will not match
    while (code == 0 && (left > 0 || !ended)) {
        if (stopped(progress)) {
            code = ERROR_CANCELLED;
            break;
        }
        const auto take = static_cast<std::size_t>(std::min<std::uint64_t>(left, bench.packed.size()));
        if (take == 0 && entry.method == 8) {
            code = ERROR_FILE_CORRUPT; // the packed bytes ran out before their end mark
            break;
        }
        if (!read_at(from, at, bench.packed.data(), take)) {
            code = ERROR_FILE_CORRUPT;
            break;
        }
        at += take;
        left -= take;
        if (entry.method != 8) {
            crc = crc32(crc, bench.packed.data(), static_cast<uInt>(take));
            made += take;
            advance(progress, take);
            code = write_all(out.get(), bench.packed.data(), take) ? 0 : GetLastError();
            continue;
        }
        bench.stream.next_in = bench.packed.data();
        bench.stream.avail_in = static_cast<uInt>(take);
        while (code == 0 && !ended && (bench.stream.avail_in > 0 || bench.stream.avail_out == 0)) {
            bench.stream.next_out = bench.plain.data();
            bench.stream.avail_out = static_cast<uInt>(bench.plain.size());
            const int state = inflate(&bench.stream, Z_NO_FLUSH);
            if (state != Z_OK && state != Z_STREAM_END && state != Z_BUF_ERROR) {
                code = ERROR_FILE_CORRUPT;
                break;
            }
            const std::size_t got = bench.plain.size() - bench.stream.avail_out;
            crc = crc32(crc, bench.plain.data(), static_cast<uInt>(got));
            made += got;
            advance(progress, got);
            if (got > 0 && !write_all(out.get(), bench.plain.data(), got)) {
                code = GetLastError();
            }
            ended = state == Z_STREAM_END;
            if (state == Z_BUF_ERROR && got == 0) {
                break; // it wants more packed bytes
            }
        }
        if (ended && left > 0) {
            code = ERROR_FILE_CORRUPT; // bytes after the end mark
        }
    }
    if (code == 0 && (made != entry.size || static_cast<std::uint32_t>(crc) != entry.crc)) {
        code = made != entry.size ? ERROR_FILE_CORRUPT : ERROR_CRC;
    }
    FILETIME local{}, written{};
    if (code == 0 && DosDateTimeToFileTime(entry.date, entry.time, &local) && LocalFileTimeToFileTime(&local, &written)) {
        SetFileTime(out.get(), nullptr, nullptr, &written);
    }
    out.reset();
    if (code != 0) {
        DeleteFileW(long_path(path).c_str()); // not a file that looks whole and is not
    }
    return code;
}

} // namespace

std::optional<End> end_of(std::span<const std::uint8_t> tail, std::uint64_t tail_at) {
    if (tail.size() < kEndBytes) {
        return std::nullopt;
    }
    for (std::size_t back = kEndBytes; back <= tail.size() && back <= kEndBytes + 0xFFFF; ++back) {
        const std::size_t place = tail.size() - back;
        if (get<std::uint32_t>(tail, place) != kEndMark || get<std::uint16_t>(tail, place + 20) != back - kEndBytes) {
            continue; // not the record, or its comment does not end where the file ends
        }
        End end{get<std::uint32_t>(tail, place + 16), get<std::uint32_t>(tail, place + 12), get<std::uint16_t>(tail, place + 10)};
        if (end.at != kWide && end.size != kWide && end.entries != 0xFFFF) {
            return end;
        }
        // the true figures are in the ZIP64 record, which a short record before this one points to
        if (place < 20 || get<std::uint32_t>(tail, place - 20) != kWideWhereMark) {
            return std::nullopt;
        }
        const auto wide_at = get<std::uint64_t>(tail, place - 12);
        if (wide_at < tail_at || wide_at - tail_at > tail.size() || tail.size() - (wide_at - tail_at) < 56) {
            return std::nullopt;
        }
        const auto wide = static_cast<std::size_t>(wide_at - tail_at);
        if (get<std::uint32_t>(tail, wide) != kWideEndMark) {
            return std::nullopt;
        }
        return End{get<std::uint64_t>(tail, wide + 48), get<std::uint64_t>(tail, wide + 40), get<std::uint64_t>(tail, wide + 32)};
    }
    return std::nullopt;
}

std::optional<std::vector<Entry>> entries_of(std::span<const std::uint8_t> list, std::uint64_t count) {
    if (count > list.size() / kListBytes) {
        return std::nullopt; // more entries than could stand in these bytes
    }
    std::vector<Entry> out;
    out.reserve(static_cast<std::size_t>(count));
    std::size_t at = 0;
    for (std::uint64_t i = 0; i < count; ++i) {
        if (list.size() - at < kListBytes || get<std::uint32_t>(list, at) != kListMark) {
            return std::nullopt;
        }
        const std::size_t name = get<std::uint16_t>(list, at + 28), extra = get<std::uint16_t>(list, at + 30), comment = get<std::uint16_t>(list, at + 32);
        if (list.size() - at - kListBytes < name + extra + comment) {
            return std::nullopt;
        }
        Entry entry;
        entry.flags = get<std::uint16_t>(list, at + 8);
        entry.method = get<std::uint16_t>(list, at + 10);
        entry.time = get<std::uint16_t>(list, at + 12);
        entry.date = get<std::uint16_t>(list, at + 14);
        entry.crc = get<std::uint32_t>(list, at + 16);
        entry.packed = get<std::uint32_t>(list, at + 20);
        entry.size = get<std::uint32_t>(list, at + 24);
        entry.attributes = get<std::uint32_t>(list, at + 38);
        entry.offset = get<std::uint32_t>(list, at + 42);
        entry.name = name_of(std::string_view(reinterpret_cast<const char*>(list.data()) + at + kListBytes, name), (entry.flags & kUtf8) != 0);
        // sizes and the place past 4 GB stand in an extra field, only those that did not fit, in this order
        const std::span<const std::uint8_t> extras = list.subspan(at + kListBytes + name, extra);
        for (std::size_t e = 0; e + 4 <= extras.size();) {
            const std::size_t length = get<std::uint16_t>(extras, e + 2);
            if (extras.size() - e - 4 < length) {
                return std::nullopt;
            }
            if (get<std::uint16_t>(extras, e) == 0x0001) {
                std::size_t in = e + 4;
                for (std::uint64_t* field : {&entry.size, &entry.packed, &entry.offset}) {
                    if (*field == kWide) {
                        if (in + 8 > e + 4 + length) {
                            return std::nullopt;
                        }
                        *field = get<std::uint64_t>(extras, in);
                        in += 8;
                    }
                }
            }
            e += 4 + length;
        }
        out.push_back(std::move(entry));
        at += kListBytes + name + extra + comment;
    }
    return out;
}

std::optional<std::wstring> place_of(std::string_view name) {
    const std::wstring wide = to_wide(name);
    if (wide.empty() || wide.front() == L'/' || wide.front() == L'\\') {
        return std::nullopt; // from the root
    }
    std::wstring out;
    for (std::size_t at = 0; at <= wide.size();) {
        const std::size_t end = std::min(wide.find_first_of(L"/\\", at), wide.size());
        const std::wstring_view part = std::wstring_view(wide).substr(at, end - at);
        at = end + 1;
        if (part.empty() || part == L".") {
            continue;
        }
        if (part == L".." || device_name(part) || part.back() == L'.' || part.back() == L' ') {
            return std::nullopt; // Windows drops a dot or a space at the end: two names would be one file
        }
        for (const wchar_t c : part) {
            if (c < 32 || std::wstring_view(L"<>:\"|?*").find(c) != std::wstring_view::npos) {
                return std::nullopt;
            }
        }
        out += (out.empty() ? L"" : L"\\") + std::wstring(part);
    }
    return out.empty() ? std::nullopt : std::optional<std::wstring>(std::move(out));
}

DWORD unpack(const std::wstring& zip, const std::wstring& into, Progress* progress) {
    const wil::unique_hfile file = open(zip);
    LARGE_INTEGER length{};
    if (!file || !GetFileSizeEx(file.get(), &length)) {
        return GetLastError();
    }
    const auto size = static_cast<std::uint64_t>(length.QuadPart);
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(std::min<std::uint64_t>(size, 128U << 10)));
    if (!tail.empty() && !read_at(file.get(), size - tail.size(), tail.data(), tail.size())) {
        return ERROR_FILE_CORRUPT;
    }
    const auto end = end_of(tail, size - tail.size());
    if (!end || end->at > size || size - end->at < end->size || end->size > (1ULL << 31)) {
        return ERROR_FILE_CORRUPT;
    }
    std::vector<std::uint8_t> list(static_cast<std::size_t>(end->size));
    if (!list.empty() && !read_at(file.get(), end->at, list.data(), list.size())) {
        return ERROR_FILE_CORRUPT;
    }
    const auto entries = entries_of(list, end->entries);
    if (!entries) {
        return ERROR_FILE_CORRUPT;
    }
    list = {};
    // every name is looked at before anything is written: an archive with one way out of the folder unpacks nothing
    const std::wstring base = into.ends_with(L'\\') ? into.substr(0, into.size() - 1) : into;
    struct File {
        std::size_t entry;
        std::wstring path;
    };
    std::vector<File> files;
    std::vector<std::wstring> folders;
    for (std::size_t i = 0; i < entries->size(); ++i) {
        const Entry& entry = (*entries)[i];
        const auto place = place_of(entry.name);
        if (!place) {
            return ERROR_INVALID_NAME;
        }
        const bool folder = entry.name.ends_with('/') || entry.name.ends_with('\\');
        if (!folder && ((entry.flags & 1) != 0 || (entry.method != 0 && entry.method != 8))) {
            return ERROR_NOT_SUPPORTED;
        }
        std::wstring path = base + L"\\" + *place;
        for (std::size_t slash = path.find(L'\\', base.size() + 1); slash != std::wstring::npos; slash = path.find(L'\\', slash + 1)) {
            folders.push_back(path.substr(0, slash));
        }
        if (folder) {
            folders.push_back(std::move(path));
        } else {
            files.push_back({i, std::move(path)});
        }
    }
    std::sort(folders.begin(), folders.end()); // a folder before what is in it
    folders.erase(std::unique(folders.begin(), folders.end()), folders.end());
    for (const std::wstring& folder : folders) {
        if (!CreateDirectoryW(long_path(folder).c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
            return GetLastError();
        }
    }
    // a name that is there twice, as Windows compares names: the later entry is the file, as when unpacked in turn
    {
        std::vector<std::pair<std::wstring, std::size_t>> seen;
        seen.reserve(files.size());
        for (std::size_t i = 0; i < files.size(); ++i) {
            std::wstring low = files[i].path;
            CharLowerBuffW(low.data(), static_cast<DWORD>(low.size()));
            seen.emplace_back(std::move(low), i);
        }
        std::sort(seen.begin(), seen.end());
        std::vector<bool> drop(files.size(), false);
        for (std::size_t i = 0; i + 1 < seen.size(); ++i) {
            drop[seen[i].second] = seen[i].first == seen[i + 1].first;
        }
        std::size_t kept = 0;
        for (std::size_t i = 0; i < files.size(); ++i) {
            if (!drop[i]) {
                if (kept != i) {
                    files[kept] = std::move(files[i]);
                }
                ++kept;
            }
        }
        files.resize(kept);
    }
    if (progress != nullptr) {
        std::uint64_t total = 0;
        for (const File& file_of : files) {
            total += (*entries)[file_of.entry].size;
        }
        progress->total = total;
    }
    std::atomic<std::size_t> next{0};
    std::atomic<DWORD> failed{0};
    const auto work = [&] {
        const wil::unique_hfile mine = open(zip); // a handle of its own: readers of one handle wait for each other
        Unbench bench;
        if (!mine || !bench.ready) {
            DWORD none = 0;
            failed.compare_exchange_strong(none, mine ? ERROR_OUTOFMEMORY : GetLastError());
            return;
        }
        for (std::size_t i = next++; i < files.size() && failed == 0; i = next++) {
            if (stopped(progress)) {
                failed = ERROR_CANCELLED;
                return;
            }
            if (const DWORD code = unpack_one(mine.get(), size, (*entries)[files[i].entry], files[i].path, bench, progress); code != 0) {
                DWORD none = 0;
                failed.compare_exchange_strong(none, code);
            }
        }
    };
    {
        const std::size_t workers = std::min<std::size_t>(std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 32), std::max<std::size_t>(files.size(), 1));
        std::vector<std::jthread> others;
        for (std::size_t i = 1; i < workers; ++i) {
            others.emplace_back(work);
        }
        work();
    } // joined here
    return failed;
}

} // namespace wincpp::files::zip
