// The notifications of all other programs, for the centre: Windows shows them itself and keeps them in a small database
// of the signed-in user. It is only read here, never written; "clear all" remembers when it was pressed instead.
#include <map>
#include <string>
#include <vector>

#include <wincpp/utf16.h>

#include "history.h"
#include "notify.h"

#include <shlobj.h>
#include <shlwapi.h>
#include <wil/com.h>
#include <winsqlite/winsqlite3.h>

namespace wincpp::notify {

namespace {

using unique_database = wil::unique_any<sqlite3*, decltype(&sqlite3_close), sqlite3_close>;
using unique_statement = wil::unique_any<sqlite3_stmt*, decltype(&sqlite3_finalize), sqlite3_finalize>;

std::optional<std::filesystem::path> cleared_mark() {
    auto file = history_file();
    if (file) {
        file->replace_filename(L"notifications.cleared");
    }
    return file;
}

std::int64_t cleared_at() {
    const auto mark = cleared_mark();
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!mark || !GetFileAttributesExW(mark->c_str(), GetFileExInfoStandard, &data)) {
        return 0;
    }
    return static_cast<std::int64_t>((static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime);
}

std::wstring column(sqlite3_stmt* row, int at) {
    const void* bytes = sqlite3_column_blob(row, at); // the payload is a blob, the names are text: UTF-8 both
    const int size = sqlite3_column_bytes(row, at);
    return bytes == nullptr || size <= 0 ? std::wstring() : to_wide(std::string_view(static_cast<const char*>(bytes), static_cast<std::size_t>(size)));
}

/// The name the Start menu has for the program, else the one it registered, else its id.
std::wstring app_name(const std::wstring& id, const std::wstring& registered) {
    wil::com_ptr_nothrow<IShellItem> item;
    wil::unique_cotaskmem_string name;
    if (SUCCEEDED(SHCreateItemFromParsingName((L"shell:AppsFolder\\" + id).c_str(), nullptr, IID_PPV_ARGS(&item))) && SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name) {
        return name.get();
    }
    return registered.empty() || registered.starts_with(L"ms-resource") || registered.starts_with(L"@{") ? id : registered;
}

} // namespace

std::wstring other_programs() {
    wchar_t local[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return {};
    }
    const std::wstring file = std::wstring(local) + L"\\Microsoft\\Windows\\Notifications\\wpndatabase.db";
    const wil::unique_hmodule library(LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
    if (!library || GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return {};
    }
    unique_database database;
    unique_statement rows;
    static constexpr char kQuery[] = "SELECT n.ArrivalTime, n.Payload, h.PrimaryId, (SELECT a.AssetValue FROM HandlerAssets a WHERE a.HandlerId = h.RecordId AND a.AssetKey = 'DisplayName') "
                                     "FROM Notification n JOIN NotificationHandler h ON h.RecordId = n.HandlerId WHERE n.Type = 'toast' AND n.ArrivalTime > ? ORDER BY n.ArrivalTime DESC LIMIT 300";
    if (sqlite3_open_v2(to_utf8(file).c_str(), &database, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        return {};
    }
    sqlite3_busy_timeout(database.get(), 300);
    if (sqlite3_prepare_v2(database.get(), kQuery, -1, &rows, nullptr) != SQLITE_OK || sqlite3_bind_int64(rows.get(), 1, cleared_at()) != SQLITE_OK) {
        return {};
    }
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED);
    std::map<std::wstring, std::wstring> names;
    std::vector<std::wstring> lines;
    while (sqlite3_step(rows.get()) == SQLITE_ROW) {
        const auto arrived = static_cast<std::uint64_t>(sqlite3_column_int64(rows.get(), 0));
        const Toast said = toast_text(column(rows.get(), 1));
        if (said.title.empty()) {
            continue; // a picture or a progress bar alone
        }
        const std::wstring id = column(rows.get(), 2);
        auto name = names.find(id);
        if (name == names.end()) {
            name = names.emplace(id, app_name(id, column(rows.get(), 3))).first;
        }
        const FILETIME at = {static_cast<DWORD>(arrived), static_cast<DWORD>(arrived >> 32)};
        lines.push_back(line(stamp_of(at), headed(name->second, said.title), said.text, L"shell:AppsFolder\\" + id));
    }
    std::wstring out;
    for (auto l = lines.rbegin(); l != lines.rend(); ++l) {
        out += *l;
    }
    return out;
}

void forget_other_programs() {
    const auto mark = cleared_mark();
    if (!mark) {
        return;
    }
    const wil::unique_hfile file(CreateFileW(mark->c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    if (file) {
        SetFileTime(file.get(), nullptr, nullptr, &now);
    }
}

std::wstring program_name(const std::wstring& path) {
    DWORD unused = 0;
    if (const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &unused); size != 0) {
        std::vector<BYTE> data(size);
        struct Language {
            WORD language, page;
        }* known = nullptr;
        UINT bytes = 0;
        if (GetFileVersionInfoW(path.c_str(), 0, size, data.data()) && VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&known), &bytes) && bytes >= sizeof(Language)) {
            wchar_t entry[64] = {};
            wchar_t* text = nullptr;
            swprintf_s(entry, L"\\StringFileInfo\\%04x%04x\\FileDescription", known->language, known->page);
            if (VerQueryValueW(data.data(), entry, reinterpret_cast<void**>(&text), &bytes) && bytes > 1 && text[0] != L'\0') {
                return text;
            }
        }
    }
    return std::filesystem::path(path).stem().wstring();
}

} // namespace wincpp::notify
