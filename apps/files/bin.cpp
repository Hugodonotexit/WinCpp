#include "bin.h"

#include <algorithm>
#include <cstring>

#include <windows.h>

#include <sddl.h>

#include <wil/resource.h>

#include <wincpp/files.h>

#include "filecore.h"

namespace wincpp::files::bin {

namespace {

constexpr std::size_t kHead = 24;        // version, size, time: eight bytes each
constexpr std::size_t kOldPath = 260;    // characters of the fixed path
constexpr std::size_t kLongestPath = 32767;

std::uint64_t number(std::span<const std::uint8_t> bytes, std::size_t at, std::size_t length) {
    std::uint64_t out = 0;
    for (std::size_t i = 0; i < length; ++i) {
        out |= static_cast<std::uint64_t>(bytes[at + i]) << (8 * i);
    }
    return out;
}

/// Removes what `path` names: a file, a link, or a folder with all that is in it.
DWORD remove_tree(const std::wstring& path, DWORD attributes) {
    if ((attributes & FILE_ATTRIBUTE_READONLY) != 0) {
        SetFileAttributesW(path.c_str(), attributes & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY));
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return DeleteFileW(path.c_str()) ? ERROR_SUCCESS : GetLastError();
    }
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) { // a junction leads out of the bin: what it points to stays
        WIN32_FIND_DATAW data = {};
        const wil::unique_hfind find(FindFirstFileExW(join(path, L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0));
        for (bool more = find.is_valid(); more; more = FindNextFileW(find.get(), &data) != FALSE) {
            const std::wstring_view name = data.cFileName;
            if (name == L"." || name == L"..") {
                continue;
            }
            if (const DWORD code = remove_tree(join(path, name), data.dwFileAttributes); code != ERROR_SUCCESS) {
                return code;
            }
        }
    }
    return RemoveDirectoryW(path.c_str()) ? ERROR_SUCCESS : GetLastError();
}

std::wstring user_sid() {
    wil::unique_handle token;
    BYTE buffer[256] = {};
    DWORD size = 0;
    wil::unique_hlocal_string text;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) || !GetTokenInformation(token.get(), TokenUser, buffer, sizeof(buffer), &size) ||
        !ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(buffer)->User.Sid, &text)) {
        return {};
    }
    return text.get();
}

} // namespace

std::optional<Info> parse_info(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < kHead + 2) {
        return std::nullopt;
    }
    const std::uint64_t version = number(bytes, 0, 8);
    std::size_t at = kHead, most = 0;
    if (version == 1) {
        most = kOldPath;
    } else if (version == 2 && bytes.size() >= kHead + 4) {
        most = static_cast<std::size_t>(number(bytes, kHead, 4));
        at += 4;
    } else {
        return std::nullopt;
    }
    if (most == 0 || most > kLongestPath || bytes.size() - at < most * 2) {
        return std::nullopt;
    }
    Info out{number(bytes, 8, 8), number(bytes, 16, 8), {}};
    for (std::size_t i = 0; i < most; ++i) {
        const auto unit = static_cast<wchar_t>(number(bytes, at + i * 2, 2));
        if (unit == L'\0') {
            break;
        }
        out.original.push_back(unit);
    }
    // what is written there is put back there: it must be a full path and nothing else
    const auto path = typed_path(out.original);
    if (!path || !same_folder(*path, out.original) || !parent_of(*path).has_value() || parent_of(*path)->empty()) {
        return std::nullopt;
    }
    return out;
}

std::optional<std::wstring> data_name(std::wstring_view info_name) {
    if (info_name.size() < 3 || info_name[0] != L'$' || (info_name[1] != L'I' && info_name[1] != L'i')) {
        return std::nullopt;
    }
    return L"$R" + std::wstring(info_name.substr(2));
}

std::vector<std::filesystem::path> folders() {
    std::vector<std::filesystem::path> out;
    const std::wstring sid = user_sid();
    const DWORD drives = GetLogicalDrives();
    for (wchar_t letter = L'A'; letter <= L'Z' && !sid.empty(); ++letter) {
        const std::wstring root = std::wstring(1, letter) + L":\\";
        const UINT type = GetDriveTypeW(root.c_str());
        if ((drives & (1U << (letter - L'A'))) == 0 || (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)) {
            continue; // a network drive has no bin
        }
        const std::filesystem::path folder = std::filesystem::path(root) / L"$Recycle.Bin" / sid;
        if (const DWORD attributes = GetFileAttributesW(folder.c_str()); attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            out.push_back(folder);
        }
    }
    return out;
}

std::vector<Item> list(const std::filesystem::path& folder) {
    std::vector<Item> out;
    WIN32_FIND_DATAW data = {};
    const wil::unique_hfind find(FindFirstFileExW((folder / L"$I*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH));
    for (bool more = find.is_valid(); more; more = FindNextFileW(find.get(), &data) != FALSE) {
        const auto name = data_name(data.cFileName);
        if (!name || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 || data.nFileSizeHigh != 0 || data.nFileSizeLow > 70000) {
            continue;
        }
        Item item{folder / data.cFileName, folder / *name, {}, false};
        const DWORD attributes = GetFileAttributesW(item.data.c_str());
        const auto bytes = read_file(item.info);
        if (attributes == INVALID_FILE_ATTRIBUTES || !bytes || !bytes.value()) {
            continue;
        }
        const std::string& raw = *bytes.value();
        const auto info = parse_info({reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size()});
        if (!info) {
            continue;
        }
        item.what = *info;
        item.folder = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        out.push_back(std::move(item));
    }
    return out;
}

Result<std::filesystem::path> restore(const Item& item) {
    const std::wstring folder = parent_of(item.what.original).value_or(std::wstring());
    if (folder.empty()) {
        return io_error(item.what.original, ERROR_BAD_PATHNAME);
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) {
        return io_error(folder, static_cast<unsigned long>(ec.value()));
    }
    const std::wstring name = free_name(leaf_of(item.what.original), [&folder](const std::wstring& one) { return GetFileAttributesW(join(folder, one).c_str()) != INVALID_FILE_ATTRIBUTES; });
    const std::filesystem::path target = join(folder, name);
    if (!MoveFileExW(item.data.c_str(), target.c_str(), MOVEFILE_COPY_ALLOWED)) { // never over a file that is there
        return io_error(target.native(), GetLastError());
    }
    DeleteFileW(item.info.c_str());
    return target;
}

Result<void> destroy(const Item& item) {
    const DWORD attributes = GetFileAttributesW(item.data.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        if (const DWORD code = remove_tree(item.data.native(), attributes); code != ERROR_SUCCESS) {
            return io_error(item.what.original, code);
        }
    }
    DeleteFileW(item.info.c_str());
    return {};
}

} // namespace wincpp::files::bin
