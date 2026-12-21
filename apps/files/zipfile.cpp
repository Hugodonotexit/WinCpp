#include "zipfile.h"

#include <algorithm>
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

DWORD walk(const std::wstring& path, const std::string& name, const std::wstring& skip, std::vector<Source>& out, int depth) {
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
            if (const DWORD code = walk(child, child_name, skip, out, depth + 1); code != 0) {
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
DWORD pack_stream(const Source& source, Writer& to, Entry& entry) {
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
        DWORD got = 0;
        if (!ReadFile(file.get(), plain.data(), static_cast<DWORD>(plain.size()), &got, nullptr)) {
            return GetLastError();
        }
        last = got == 0;
        crc = crc32(crc, plain.data(), got);
        entry.size += got;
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

DWORD pack(const std::wstring& folder, std::span<const std::wstring> names, const std::wstring& zip) {
    std::vector<Source> sources;
    const std::wstring base = folder.ends_with(L'\\') ? folder.substr(0, folder.size() - 1) : folder;
    for (const std::wstring& name : names) {
        if (name.empty() || name.find_first_of(L"\\/:") != std::wstring::npos || name == L"." || name == L"..") {
            return ERROR_INVALID_NAME; // a name of this folder, never a way out of it
        }
        if (const DWORD code = walk(base + L"\\" + name, to_utf8(name), zip, sources, 0); code != 0) {
            return code;
        }
    }
    if (sources.empty()) {
        return ERROR_FILE_NOT_FOUND;
    }
    if (std::any_of(sources.begin(), sources.end(), [](const Source& s) { return s.name.size() > 0xFFFF; })) {
        return ERROR_FILENAME_EXCED_RANGE;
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
            if (source.folder) {
                Entry entry = entry_of(source);
                entry.offset = to.at;
                to.write(local_header(entry, false));
                entries.push_back(std::move(entry));
            } else if (source.size > kInMemory) {
                Entry entry;
                error = pack_stream(source, to, entry);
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

} // namespace wincpp::files::zip
