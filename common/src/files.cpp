#include <wincpp/files.h>

#include <windows.h>
#include <shlobj.h>

#include <wil/resource.h>

#include <wincpp/text.h>
#include <wincpp/utf16.h>

namespace wincpp {

namespace {

std::filesystem::path known_folder(REFKNOWNFOLDERID id) {
    wil::unique_cotaskmem_string path;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path))) {
        return {};
    }
    return path.get();
}

void write_to(DWORD which, std::wstring_view text) {
    const HANDLE h = GetStdHandle(which);
    if (h == nullptr || h == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD mode = 0, done = 0;
    if (GetConsoleMode(h, &mode)) {
        WriteConsoleW(h, text.data(), static_cast<DWORD>(text.size()), &done, nullptr);
        return;
    }
    const std::string utf8 = to_utf8(text);
    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &done, nullptr);
}

constexpr std::uint64_t kMaxFile = 64u << 20; // settings and journals are small: anything bigger is not ours

} // namespace

std::filesystem::path program_files() {
    return known_folder(FOLDERID_ProgramFiles);
}

std::filesystem::path roaming_app_data() {
    // what Windows gave the process at its start, where it is there: asking the shell for the folder loads
    // shell32.dll, which the small programs that only read their settings otherwise never need
    wchar_t given[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", given, MAX_PATH);
    if (n > 3 && n < MAX_PATH && given[1] == L':' && given[2] == L'\\') {
        return given;
    }
    return known_folder(FOLDERID_RoamingAppData);
}

std::filesystem::path program_data() {
    return known_folder(FOLDERID_ProgramData);
}

std::filesystem::path exe_path() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) {
            return {};
        }
        if (n < buf.size()) {
            buf.resize(n);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

std::filesystem::path install_root() {
    return program_files() / L"WinCpp";
}

std::filesystem::path config_path() {
    return roaming_app_data() / L"WinCpp" / L"config.ini";
}

Error io_error(std::wstring_view what, unsigned long code) {
    std::wstring message = tf<Text::io_failed>(what, code);
    if (const std::wstring why = system_text(code); !why.empty()) {
        message += L" (" + why + L")";
    }
    return Error{std::move(message)};
}

std::wstring system_text(unsigned long code) {
    wchar_t buffer[512] = {};
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK, nullptr, code, 0, buffer, static_cast<DWORD>(std::size(buffer)), nullptr);
    std::wstring out(buffer, n);
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.' || out.back() == L'\u3002')) {
        out.pop_back();
    }
    return out;
}

Result<std::optional<std::string>> read_file(const std::filesystem::path& path) {
    const wil::unique_hfile file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) {
        const DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
            return std::optional<std::string>{};
        }
        return io_error(path.native(), code);
    }
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(file.get(), &size)) {
        return io_error(path.native(), GetLastError());
    }
    if (static_cast<std::uint64_t>(size.QuadPart) > kMaxFile) {
        return io_error(path.native(), ERROR_FILE_TOO_LARGE);
    }
    std::string text(static_cast<std::size_t>(size.QuadPart), '\0');
    std::size_t have = 0;
    while (have < text.size()) {
        DWORD got = 0;
        if (!ReadFile(file.get(), text.data() + have, static_cast<DWORD>(text.size() - have), &got, nullptr)) {
            return io_error(path.native(), GetLastError());
        }
        if (got == 0) {
            break; // the file shrank while we read it
        }
        have += got;
    }
    text.resize(have);
    return std::optional<std::string>(std::move(text));
}

Result<void> write_file_atomic(const std::filesystem::path& path, std::string_view bytes) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::filesystem::path tmp = path;
    tmp += L".tmp";
    {
        const wil::unique_hfile file(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!file) {
            return io_error(tmp.native(), GetLastError());
        }
        std::size_t done = 0;
        while (done < bytes.size()) {
            DWORD wrote = 0;
            if (!WriteFile(file.get(), bytes.data() + done, static_cast<DWORD>(bytes.size() - done), &wrote, nullptr) || wrote == 0) {
                const DWORD code = GetLastError();
                DeleteFileW(tmp.c_str());
                return io_error(tmp.native(), code);
            }
            done += wrote;
        }
        FlushFileBuffers(file.get());
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        DeleteFileW(tmp.c_str());
        return io_error(path.native(), code);
    }
    return {};
}

Result<void> write_file_in_place(const std::filesystem::path& path, std::string_view bytes) {
    const wil::unique_hfile file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) {
        return io_error(path.native(), GetLastError());
    }
    std::size_t done = 0;
    while (done < bytes.size()) {
        DWORD wrote = 0;
        if (!WriteFile(file.get(), bytes.data() + done, static_cast<DWORD>(bytes.size() - done), &wrote, nullptr) || wrote == 0) {
            return io_error(path.native(), GetLastError());
        }
        done += wrote;
    }
    FlushFileBuffers(file.get());
    return {};
}

void write_out(std::wstring_view text) {
    write_to(STD_OUTPUT_HANDLE, text);
}

void write_err(std::wstring_view text) {
    write_to(STD_ERROR_HANDLE, text);
}

} // namespace wincpp
