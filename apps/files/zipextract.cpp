// Reads ZIP and ZIP64 archives. Parsing is separate from the writer so the file manager can
// inspect an archive without depending on how WinCpp creates one.
#include "zipfile.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

#include <wil/resource.h>
#include <zlib.h>

#include <wincpp/utf16.h>

namespace wincpp::files::zip {
namespace {

constexpr std::uint32_t kEnd = 0x06054B50;
constexpr std::uint32_t kZip64End = 0x06064B50;
constexpr std::uint32_t kZip64Locator = 0x07064B50;
constexpr std::uint32_t kCentral = 0x02014B50;
constexpr std::uint32_t kLocal = 0x04034B50;
constexpr std::uint64_t kMaxDirectory = 256ULL << 20;

template <typename T>
std::optional<T> number(std::span<const std::uint8_t> bytes, std::size_t at) {
    if (at > bytes.size() || bytes.size() - at < sizeof(T)) {
        return std::nullopt;
    }
    T value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        value |= static_cast<T>(static_cast<T>(bytes[at + i]) << (i * 8));
    }
    return value;
}

bool read_at(HANDLE file, std::uint64_t offset, std::uint8_t* data, std::size_t size) {
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN)) {
        return false;
    }
    while (size != 0) {
        const DWORD ask = static_cast<DWORD>(std::min<std::size_t>(size, 1U << 30));
        DWORD got = 0;
        if (!ReadFile(file, data, ask, &got, nullptr) || got == 0) {
            return false;
        }
        data += got;
        size -= got;
    }
    return true;
}

DWORD write_all(HANDLE file, const std::uint8_t* data, std::size_t size) {
    while (size != 0) {
        DWORD wrote = 0;
        const DWORD ask = static_cast<DWORD>(std::min<std::size_t>(size, 1U << 30));
        if (!WriteFile(file, data, ask, &wrote, nullptr)) {
            return GetLastError();
        }
        if (wrote == 0) {
            return ERROR_WRITE_FAULT;
        }
        data += wrote;
        size -= wrote;
    }
    return 0;
}

std::wstring long_path(const std::wstring& path) {
    return path.size() >= 240 && path.size() > 2 && path[1] == L':'
        ? LR"(\\?\)" + path : path;
}

bool reserved_device(std::wstring_view part) {
    std::wstring stem(part.substr(0, part.find(L'.')));
    while (!stem.empty() && stem.back() == L' ') {
        stem.pop_back();
    }
    for (wchar_t& c : stem) {
        if (c >= L'a' && c <= L'z') {
            c = static_cast<wchar_t>(c - L'a' + L'A');
        }
    }
    if (stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL") {
        return true;
    }
    return stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT")) && stem[3] >= L'1' && stem[3] <= L'9';
}

std::optional<std::wstring> safe_name(std::string_view name, bool utf8) {
    if (name.empty() || name.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return std::nullopt;
    }
    const UINT page = utf8 ? CP_UTF8 : CP_OEMCP;
    const DWORD flags = utf8 ? MB_ERR_INVALID_CHARS : 0;
    const int count = MultiByteToWideChar(page, flags, name.data(), static_cast<int>(name.size()), nullptr, 0);
    if (count <= 0) {
        return std::nullopt;
    }
    std::wstring wide(static_cast<std::size_t>(count), L'\0');
    if (MultiByteToWideChar(page, flags, name.data(), static_cast<int>(name.size()), wide.data(), count) != count) {
        return std::nullopt;
    }
    const bool folder = wide.back() == L'/' || wide.back() == L'\\';
    if (folder) {
        wide.pop_back();
    }
    if (wide.empty() || wide.front() == L'/' || wide.front() == L'\\' || (wide.size() > 1 && wide[1] == L':')) {
        return std::nullopt;
    }
    std::wstring result;
    std::size_t at = 0;
    while (at <= wide.size()) {
        const std::size_t end = wide.find_first_of(L"/\\", at);
        const std::size_t stop = end == std::wstring::npos ? wide.size() : end;
        const std::wstring_view part(wide.data() + at, stop - at);
        if (part.empty() || part == L"." || part == L".." || reserved_device(part) || part.back() == L'.' || part.back() == L' ') {
            return std::nullopt;
        }
        for (wchar_t c : part) {
            if (c < 32 || std::wstring_view(L"<>:\"|?*").find(c) != std::wstring_view::npos) {
                return std::nullopt;
            }
        }
        if (!result.empty()) {
            result += L'\\';
        }
        result.append(part);
        if (end == std::wstring::npos) {
            break;
        }
        at = end + 1;
    }
    if (folder) {
        result += L'\\';
    }
    return result;
}

struct Record {
    std::string raw_name;
    std::wstring relative;
    std::uint64_t packed = 0, plain = 0, offset = 0;
    std::uint32_t crc = 0;
    std::uint16_t flags = 0, method = 0, time = 0, date = 0;
    bool folder = false;
};

std::optional<std::vector<Record>> central_records(std::span<const std::uint8_t> bytes, std::uint64_t count) {
    if (count > bytes.size() / 46 || count > 1'000'000) {
        return std::nullopt;
    }
    std::vector<Record> records;
    records.reserve(static_cast<std::size_t>(count));
    std::size_t at = 0;
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto signature = number<std::uint32_t>(bytes, at);
        if (!signature || *signature != kCentral) {
            return std::nullopt;
        }
        const auto flags = number<std::uint16_t>(bytes, at + 8);
        const auto method = number<std::uint16_t>(bytes, at + 10);
        const auto time = number<std::uint16_t>(bytes, at + 12);
        const auto date = number<std::uint16_t>(bytes, at + 14);
        const auto crc = number<std::uint32_t>(bytes, at + 16);
        const auto packed32 = number<std::uint32_t>(bytes, at + 20);
        const auto plain32 = number<std::uint32_t>(bytes, at + 24);
        const auto name_size = number<std::uint16_t>(bytes, at + 28);
        const auto extra_size = number<std::uint16_t>(bytes, at + 30);
        const auto comment_size = number<std::uint16_t>(bytes, at + 32);
        const auto offset32 = number<std::uint32_t>(bytes, at + 42);
        if (!flags || !method || !time || !date || !crc || !packed32 || !plain32 || !name_size || !extra_size || !comment_size || !offset32) {
            return std::nullopt;
        }
        const std::size_t tail = static_cast<std::size_t>(*name_size) + *extra_size + *comment_size;
        if (at > bytes.size() || bytes.size() - at < 46 || bytes.size() - at - 46 < tail) {
            return std::nullopt;
        }
        const std::string_view raw(reinterpret_cast<const char*>(bytes.data() + at + 46), *name_size);
        Record one;
        one.raw_name.assign(raw);
        one.flags = *flags;
        one.method = *method;
        one.time = *time;
        one.date = *date;
        one.crc = *crc;
        one.packed = *packed32;
        one.plain = *plain32;
        one.offset = *offset32;
        const bool folder = !raw.empty() && (raw.back() == '/' || raw.back() == '\\');
        const auto relative = safe_name(raw, (one.flags & 0x0800) != 0);
        if (!relative) {
            return std::nullopt;
        }
        one.relative = *relative;
        one.folder = folder;
        const auto extra = bytes.subspan(at + 46 + *name_size, *extra_size);
        for (std::size_t e = 0; e + 4 <= extra.size();) {
            const auto tag = number<std::uint16_t>(extra, e);
            const auto length = number<std::uint16_t>(extra, e + 2);
            if (!tag || !length || extra.size() - e - 4 < *length) {
                return std::nullopt;
            }
            if (*tag == 1) {
                std::size_t field = e + 4;
                const std::size_t limit = field + *length;
                for (std::uint64_t* value : {&one.plain, &one.packed, &one.offset}) {
                    if (*value == 0xFFFFFFFFULL) {
                        if (field > limit || limit - field < 8) {
                            return std::nullopt;
                        }
                        const auto wide = number<std::uint64_t>(extra, field);
                        if (!wide) {
                            return std::nullopt;
                        }
                        *value = *wide;
                        field += 8;
                    }
                }
            }
            e += 4 + *length;
        }
        records.push_back(std::move(one));
        at += 46 + tail;
    }
    return records;
}

bool has_reparse_attribute(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(long_path(path).c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

DWORD make_folder(const std::wstring& path) {
    if (CreateDirectoryW(long_path(path).c_str(), nullptr)) {
        return 0;
    }
    const DWORD error = GetLastError();
    if (error != ERROR_ALREADY_EXISTS) {
        return error;
    }
    const DWORD attrs = GetFileAttributesW(long_path(path).c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0 ? 0 : ERROR_ACCESS_DENIED;
}

DWORD extract_record(HANDLE archive, std::uint64_t archive_size, std::uint64_t directory_at, const Record& record, const std::wstring& destination) {
    std::array<std::uint8_t, 30> local{};
    if (record.offset > archive_size || archive_size - record.offset < local.size() ||
        !read_at(archive, record.offset, local.data(), local.size())) {
        return ERROR_FILE_CORRUPT;
    }
    const auto signature = number<std::uint32_t>(local, 0);
    const auto flags = number<std::uint16_t>(local, 6);
    const auto method = number<std::uint16_t>(local, 8);
    const auto name_size = number<std::uint16_t>(local, 26);
    const auto extra_size = number<std::uint16_t>(local, 28);
    if (!signature || *signature != kLocal || !flags || !method || !name_size || !extra_size ||
        *method != record.method || *flags != record.flags) {
        return ERROR_FILE_CORRUPT;
    }
    if (*name_size != record.raw_name.size()) {
        return ERROR_FILE_CORRUPT;
    }
    std::string local_name(*name_size, '\\0');
    if (!local_name.empty() && !read_at(archive, record.offset + 30, reinterpret_cast<std::uint8_t*>(local_name.data()), local_name.size())) {
        return ERROR_FILE_CORRUPT;
    }
    const std::uint64_t data_at = record.offset + 30ULL + *name_size + *extra_size;
    if (record.offset >= directory_at || data_at > directory_at || record.packed > directory_at - data_at ||
        data_at > archive_size || record.packed > archive_size - data_at || local_name != record.raw_name) {
        return ERROR_FILE_CORRUPT;
    }
    wil::unique_hfile output(CreateFileW(long_path(destination).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!output) {
        return GetLastError();
    }
    std::vector<std::uint8_t> input(1U << 20);
    std::vector<std::uint8_t> plain(1U << 20);
    std::uint64_t consumed = 0, produced = 0;
    uLong checksum = crc32(0, nullptr, 0);
    DWORD error = 0;
    const bool compressed = record.method == 8;
    z_stream stream{};
    if (compressed && inflateInit2(&stream, -15) != Z_OK) {
        output.reset();
        DeleteFileW(long_path(destination).c_str());
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    const auto finish = wil::scope_exit([&] { if (compressed) inflateEnd(&stream); });
    bool ended = !compressed;
    while (error == 0 && consumed < record.packed) {
        const std::size_t amount = static_cast<std::size_t>(std::min<std::uint64_t>(input.size(), record.packed - consumed));
        if (!read_at(archive, data_at + consumed, input.data(), amount)) {
            error = ERROR_FILE_CORRUPT;
            break;
        }
        consumed += amount;
        if (!compressed) {
            if (produced > record.plain || amount > record.plain - produced) {
                error = ERROR_FILE_CORRUPT;
                break;
            }
            checksum = crc32(checksum, input.data(), static_cast<uInt>(amount));
            error = write_all(output.get(), input.data(), amount);
            if (error != 0) {
                break;
            }
            produced += amount;
            continue;
        }
        stream.next_in = input.data();
        stream.avail_in = static_cast<uInt>(amount);
        while (error == 0 && (stream.avail_in != 0 || stream.avail_out == 0) && !ended) {
            stream.next_out = plain.data();
            stream.avail_out = static_cast<uInt>(plain.size());
            const int state = inflate(&stream, Z_NO_FLUSH);
            if (state != Z_OK && state != Z_STREAM_END && state != Z_BUF_ERROR) {
                error = ERROR_FILE_CORRUPT;
                break;
            }
            const std::size_t made = plain.size() - stream.avail_out;
            if (produced > record.plain || made > record.plain - produced) {
                error = ERROR_FILE_CORRUPT;
                break;
            }
            if (made != 0) {
                checksum = crc32(checksum, plain.data(), static_cast<uInt>(made));
                error = write_all(output.get(), plain.data(), made);
                if (error != 0) {
                    break;
                }
                produced += made;
            }
            ended = state == Z_STREAM_END;
            if (state == Z_BUF_ERROR && made == 0) {
                if (stream.avail_in != 0) {
                    error = ERROR_FILE_CORRUPT;
                }
                break;
            }
        }
        if (ended && (consumed != record.packed || stream.avail_in != 0)) {
            error = ERROR_FILE_CORRUPT;
        }
    }
    if (error == 0 && (!ended || produced != record.plain)) {
        error = ERROR_FILE_CORRUPT;
    }
    if (error == 0 && static_cast<std::uint32_t>(checksum) != record.crc) {
        error = ERROR_CRC;
    }
    if (error == 0) {
        FILETIME local_time{}, utc{};
        if (DosDateTimeToFileTime(record.date, record.time, &local_time) && LocalFileTimeToFileTime(&local_time, &utc)) {
            SetFileTime(output.get(), nullptr, nullptr, &utc);
        }
    }
    output.reset();
    if (error != 0) {
        DeleteFileW(long_path(destination).c_str());
    }
    return error;
}

} // namespace

std::optional<std::wstring> place_of(std::string_view name) {
    return safe_name(name, true);
}

DWORD unpack(const std::wstring& zip, const std::wstring& into) {
    wil::unique_hfile archive(CreateFileW(long_path(zip).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    LARGE_INTEGER length{};
    if (!archive || !GetFileSizeEx(archive.get(), &length)) {
        return GetLastError();
    }
    if (length.QuadPart < 22) {
        return ERROR_FILE_CORRUPT;
    }
    const std::uint64_t size = static_cast<std::uint64_t>(length.QuadPart);
    const std::size_t tail_size = static_cast<std::size_t>(std::min<std::uint64_t>(size, 22 + 0xFFFF));
    std::vector<std::uint8_t> tail(tail_size);
    if (!read_at(archive.get(), size - tail_size, tail.data(), tail.size())) {
        return ERROR_FILE_CORRUPT;
    }
    std::size_t eocd = std::numeric_limits<std::size_t>::max();
    for (std::size_t at = tail.size() - 22 + 1; at-- > 0;) {
        const auto mark = number<std::uint32_t>(tail, at);
        const auto comment = number<std::uint16_t>(tail, at + 20);
        if (mark && *mark == kEnd && comment && at + 22 + *comment == tail.size()) {
            eocd = at;
            break;
        }
    }
    if (eocd == std::numeric_limits<std::size_t>::max()) {
        return ERROR_FILE_CORRUPT;
    }
    const auto disk = number<std::uint16_t>(tail, eocd + 4);
    const auto central_disk = number<std::uint16_t>(tail, eocd + 6);
    const auto disk_entries = number<std::uint16_t>(tail, eocd + 8);
    const auto at32 = number<std::uint32_t>(tail, eocd + 16);
    const auto size32 = number<std::uint32_t>(tail, eocd + 12);
    const auto count16 = number<std::uint16_t>(tail, eocd + 10);
    if (!disk || !central_disk || !disk_entries || *disk != 0 || *central_disk != 0 || !at32 || !size32 || !count16) {
        return ERROR_FILE_CORRUPT;
    }
    std::optional<std::uint64_t> directory_at, directory_size, entries;
    if (*at32 != 0xFFFFFFFFU && *size32 != 0xFFFFFFFFU && *count16 != 0xFFFFU) {
        directory_at = *at32;
        directory_size = *size32;
        entries = *count16;
    } else {
        if (eocd < 20 || number<std::uint32_t>(tail, eocd - 20) != kZip64Locator) {
            return ERROR_FILE_CORRUPT;
        }
        const auto wide_at = number<std::uint64_t>(tail, eocd - 12);
        if (!wide_at || *wide_at > size || size - *wide_at < 56) {
            return ERROR_FILE_CORRUPT;
        }
        std::array<std::uint8_t, 56> wide{};
        if (!read_at(archive.get(), *wide_at, wide.data(), wide.size()) || number<std::uint32_t>(wide, 0) != kZip64End) {
            return ERROR_FILE_CORRUPT;
        }
        directory_at = number<std::uint64_t>(wide, 48);
        directory_size = number<std::uint64_t>(wide, 40);
        entries = number<std::uint64_t>(wide, 32);
    }
    if (!directory_at || !directory_size || !entries || *directory_size > kMaxDirectory ||
        *directory_at > size || *directory_size > size - *directory_at) {
        return ERROR_FILE_CORRUPT;
    }
    std::vector<std::uint8_t> directory(static_cast<std::size_t>(*directory_size));
    if (!directory.empty() && !read_at(archive.get(), *directory_at, directory.data(), directory.size())) {
        return ERROR_FILE_CORRUPT;
    }
    auto records = central_records(directory, *entries);
    if (!records) {
        return ERROR_FILE_CORRUPT;
    }

    const DWORD base_attrs = GetFileAttributesW(long_path(into).c_str());
    if (base_attrs == INVALID_FILE_ATTRIBUTES || (base_attrs & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (base_attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return ERROR_PATH_NOT_FOUND;
    }
    std::wstring base = into;
    while (base.size() > 3 && (base.back() == L'\\' || base.back() == L'/')) {
        base.pop_back();
    }
    std::vector<std::wstring> directories;
    std::vector<std::pair<const Record*, std::wstring>> files;
    std::vector<std::wstring> unique;
    for (const Record& record : *records) {
        if ((record.flags & (1 | 0x40)) != 0 || (record.method != 0 && record.method != 8)) {
            return ERROR_NOT_SUPPORTED;
        }
        std::wstring target = base + L"\\" + record.relative;
        std::wstring parent = target;
        if (record.folder) {
            parent.pop_back();
        }
        for (std::size_t slash = parent.find(L'\\', base.size() + 1); slash != std::wstring::npos; slash = parent.find(L'\\', slash + 1)) {
            directories.push_back(parent.substr(0, slash));
        }
        if (record.folder) {
            directories.push_back(std::move(parent));
        } else {
            files.emplace_back(&record, std::move(target));
        }
        std::wstring folded = record.relative;
        if (!folded.empty() && folded.back() == L'\\') { folded.pop_back(); }
        CharLowerBuffW(folded.data(), static_cast<DWORD>(folded.size()));
        unique.push_back(std::move(folded));
    }
    std::sort(unique.begin(), unique.end());
    if (std::adjacent_find(unique.begin(), unique.end()) != unique.end()) {
        return ERROR_INVALID_NAME;
    }
    std::sort(directories.begin(), directories.end());
    directories.erase(std::unique(directories.begin(), directories.end()), directories.end());
    for (const std::wstring& folder : directories) {
        if (const DWORD error = make_folder(folder); error != 0) {
            return error;
        }
        if (has_reparse_attribute(folder)) {
            return ERROR_ACCESS_DENIED;
        }
    }
    for (const auto& [record, target] : files) {
        if (has_reparse_attribute(target.substr(0, target.find_last_of(L'\\')))) {
            return ERROR_ACCESS_DENIED;
        }
        if (const DWORD error = extract_record(archive.get(), size, *directory_at, *record, target); error != 0) {
            return error;
        }
    }
    return 0;
}

} // namespace wincpp::files::zip
