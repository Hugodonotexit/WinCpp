#include <wincpp/journal.h>

#include <charconv>

#include <windows.h>

#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/textblock.h>
#include <wincpp/utf16.h>

namespace wincpp::journal {

namespace {

constexpr std::string_view kMagic = "wincpp-journal";
constexpr char kHex[] = "0123456789abcdef";

/// A text field: UTF-8 with the separators escaped. No value when the text would not read back the same.
std::optional<std::string> escape(std::wstring_view text) {
    const std::string utf8 = to_utf8(text);
    if (to_wide(utf8) != text) {
        return std::nullopt; // a lone surrogate: UTF-8 cannot hold it
    }
    std::string out;
    out.reserve(utf8.size());
    for (const char c : utf8) {
        switch (c) {
        case '%': out += "%25"; break;
        case '\t': out += "%09"; break;
        case '\n': out += "%0A"; break;
        case '\r': out += "%0D"; break;
        default: out += c;
        }
    }
    return out;
}

int hex_digit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::optional<std::wstring> unescape(std::string_view field) {
    std::string utf8;
    utf8.reserve(field.size());
    for (std::size_t i = 0; i < field.size(); ++i) {
        if (field[i] != '%') {
            utf8 += field[i];
            continue;
        }
        if (i + 2 >= field.size()) {
            return std::nullopt;
        }
        const int hi = hex_digit(field[i + 1]), lo = hex_digit(field[i + 2]);
        if (hi < 0 || lo < 0 || (hi == 0 && lo == 0)) { // no zero inside a name: Windows would cut the text there
            return std::nullopt;
        }
        utf8 += static_cast<char>(hi * 16 + lo);
        i += 2;
    }
    return to_wide(utf8);
}

std::string to_hex(const std::vector<std::uint8_t>& bytes) {
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const std::uint8_t b : bytes) {
        out += kHex[b >> 4];
        out += kHex[b & 15];
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> from_hex(std::string_view text) {
    if (text.size() % 2 != 0) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const int hi = hex_digit(text[i]), lo = hex_digit(text[i + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out.push_back(static_cast<std::uint8_t>(hi * 16 + lo));
    }
    return out;
}

std::vector<std::string_view> fields_of(std::string_view line) {
    std::vector<std::string_view> out;
    for (;;) {
        const std::size_t tab = line.find('\t');
        out.push_back(line.substr(0, tab));
        if (tab == std::string_view::npos) {
            return out;
        }
        line.remove_prefix(tab + 1);
    }
}

template <class T>
std::optional<T> number(std::string_view text) noexcept {
    T value{};
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc() || end != text.data() + text.size() || text.empty()) {
        return std::nullopt;
    }
    return value;
}

template <class... F>
struct Overloaded : F... {
    using F::operator()...;
};
template <class... F>
Overloaded(F...) -> Overloaded<F...>;

bool gone(DWORD code) noexcept {
    return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND;
}

/// The whole content of an open file, from its start.
DWORD read_all(HANDLE file, std::string& text) {
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(file, &size) || !SetFilePointerEx(file, LARGE_INTEGER{}, nullptr, FILE_BEGIN)) {
        return GetLastError();
    }
    if (size.QuadPart > (64 << 20)) {
        return ERROR_FILE_TOO_LARGE;
    }
    text.resize(static_cast<std::size_t>(size.QuadPart));
    std::size_t have = 0;
    while (have < text.size()) {
        DWORD got = 0;
        if (!ReadFile(file, text.data() + have, static_cast<DWORD>(text.size() - have), &got, nullptr)) {
            return GetLastError();
        }
        if (got == 0) {
            break;
        }
        have += got;
    }
    text.resize(have);
    return ERROR_SUCCESS;
}

} // namespace

std::optional<std::string> to_line(const Entry& entry) {
    const auto join = [](std::string_view kind, std::initializer_list<std::optional<std::string>> parts) -> std::optional<std::string> {
        std::string line(kind);
        for (const auto& part : parts) {
            if (!part) {
                return std::nullopt;
            }
            line += '\t';
            line += *part;
        }
        return line;
    };
    return std::visit(Overloaded{
        [&](const RegEntry& e) -> std::optional<std::string> {
            if (e.key.empty()) {
                return std::nullopt;
            }
            if (!e.old) {
                return join("reg", {escape(e.key), escape(e.name), std::string("-")});
            }
            return join("reg", {escape(e.key), escape(e.name), std::to_string(e.old->type), to_hex(e.old->data)});
        },
        [&](const KeyEntry& e) -> std::optional<std::string> { return e.key.empty() ? std::nullopt : join("key", {escape(e.key)}); },
        [&](const SvcEntry& e) -> std::optional<std::string> {
            return e.name.empty() ? std::nullopt : join("svc", {escape(e.name), std::string(to_string(e.mode))});
        },
        [&](const FileEntry& e) -> std::optional<std::string> { return e.path.empty() ? std::nullopt : join("file", {escape(e.path)}); },
        [&](const DirEntry& e) -> std::optional<std::string> { return e.path.empty() ? std::nullopt : join("dir", {escape(e.path)}); },
        [&](const TaskEntry& e) -> std::optional<std::string> {
            return e.path.empty() ? std::nullopt : join("task", {escape(e.path), std::string(e.enabled ? "on" : "off")});
        },
        [&](const NewTaskEntry& e) -> std::optional<std::string> { return e.path.empty() ? std::nullopt : join("newtask", {escape(e.path)}); },
        [&](const DefenderEntry& e) -> std::optional<std::string> {
            return e.value.empty() ? std::nullopt : join("mpx", {std::string(e.kind == defender::Kind::path ? "path" : "proc"), escape(e.value)});
        },
        [&](const BlockEntry& e) -> std::optional<std::string> {
            return e.file.empty() || e.begin.empty() || e.end.empty() ? std::nullopt : join("block", {escape(e.file), escape(e.begin), escape(e.end)});
        },
    }, entry);
}

std::optional<Entry> parse_line(std::string_view line) {
    const std::vector<std::string_view> f = fields_of(line);
    const std::string_view kind = f[0];
    // every record names its target in the second field
    if (f.size() < 2) {
        return std::nullopt;
    }
    const auto target = unescape(f[1]);
    if (!target || target->empty()) {
        return std::nullopt;
    }
    if (kind == "reg" && (f.size() == 4 || f.size() == 5)) {
        const auto name = unescape(f[2]);
        if (!name) {
            return std::nullopt;
        }
        if (f.size() == 4) {
            if (f[3] != "-") {
                return std::nullopt;
            }
            return Entry{RegEntry{*target, *name, std::nullopt}};
        }
        const auto type = number<std::uint32_t>(f[3]);
        auto data = from_hex(f[4]);
        if (!type || !data) {
            return std::nullopt;
        }
        return Entry{RegEntry{*target, *name, RegValue{*type, std::move(*data)}}};
    }
    if (kind == "key" && f.size() == 2) {
        return Entry{KeyEntry{*target}};
    }
    if (kind == "svc" && f.size() == 3) {
        const auto mode = start_mode_from_string(f[2]);
        if (!mode) {
            return std::nullopt;
        }
        return Entry{SvcEntry{*target, *mode}};
    }
    if (kind == "file" && f.size() == 2) {
        return Entry{FileEntry{*target}};
    }
    if (kind == "dir" && f.size() == 2) {
        return Entry{DirEntry{*target}};
    }
    if (kind == "task" && f.size() == 3 && (f[2] == "on" || f[2] == "off")) {
        return Entry{TaskEntry{*target, f[2] == "on"}};
    }
    if (kind == "newtask" && f.size() == 2) {
        return Entry{NewTaskEntry{*target}};
    }
    if (kind == "mpx" && f.size() == 3 && (f[1] == "path" || f[1] == "proc")) {
        const auto value = unescape(f[2]);
        if (!value || value->empty()) {
            return std::nullopt;
        }
        return Entry{DefenderEntry{f[1] == "path" ? defender::Kind::path : defender::Kind::process, *value}};
    }
    if (kind == "block" && f.size() == 4) {
        const auto begin = unescape(f[2]), end = unescape(f[3]);
        if (!begin || !end || begin->empty() || end->empty()) {
            return std::nullopt;
        }
        return Entry{BlockEntry{*target, *begin, *end}};
    }
    return std::nullopt;
}

bool same_target(const Entry& a, const Entry& b) noexcept {
    if (a.index() != b.index()) {
        return false;
    }
    return std::visit(Overloaded{
        [&](const RegEntry& x) { const auto& y = std::get<RegEntry>(b); return iequals(x.key, y.key) && iequals(x.name, y.name); },
        [&](const KeyEntry& x) { return iequals(x.key, std::get<KeyEntry>(b).key); },
        [&](const SvcEntry& x) { return iequals(x.name, std::get<SvcEntry>(b).name); },
        [&](const FileEntry& x) { return iequals(x.path, std::get<FileEntry>(b).path); },
        [&](const DirEntry& x) { return iequals(x.path, std::get<DirEntry>(b).path); },
        [&](const TaskEntry& x) { return iequals(x.path, std::get<TaskEntry>(b).path); },
        [&](const NewTaskEntry& x) { return iequals(x.path, std::get<NewTaskEntry>(b).path); },
        [&](const DefenderEntry& x) { const auto& y = std::get<DefenderEntry>(b); return x.kind == y.kind && iequals(x.value, y.value); },
        [&](const BlockEntry& x) { const auto& y = std::get<BlockEntry>(b); return iequals(x.file, y.file) && x.begin == y.begin; },
    }, a);
}

Result<Parsed> parse(std::string_view text, std::wstring_view where) {
    Parsed out;
    std::size_t pos = 0, line_no = 0;
    for (;;) {
        const std::size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) {
            break; // a tail without its line end was never finished: the change it describes was not made
        }
        std::string_view line = text.substr(pos, nl - pos);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        ++line_no;
        if (line_no == 1) {
            const auto f = fields_of(line);
            if (f.size() != 2 || f[0] != kMagic) {
                return Error{tf<Text::journal_no_header>(where)};
            }
            const auto version = number<int>(f[1]);
            if (!version) {
                return Error{tf<Text::journal_no_header>(where)};
            }
            if (*version != kVersion) {
                return Error{tf<Text::journal_bad_version>(where, *version, kVersion)};
            }
        } else {
            auto entry = parse_line(line);
            if (!entry) {
                return Error{tf<Text::journal_bad_line>(where, line_no)};
            }
            out.entries.push_back(std::move(*entry));
        }
        pos = nl + 1;
        out.valid_bytes = pos;
    }
    return out;
}

Result<void> restore(const Entry& entry) {
    return std::visit(Overloaded{
        [](const RegEntry& e) -> Result<void> { return e.old ? reg_write(e.key, e.name, *e.old) : reg_delete_value(e.key, e.name); },
        [](const KeyEntry& e) -> Result<void> { return reg_delete_key_if_empty(e.key); },
        [](const SvcEntry& e) -> Result<void> {
            const auto now = service_start_mode(e.name);
            if (now && !now.value()) {
                return {}; // the service is gone since: nothing to restore
            }
            return set_service_start_mode(e.name, e.mode);
        },
        [](const FileEntry& e) -> Result<void> {
            if (!DeleteFileW(e.path.c_str()) && !gone(GetLastError())) {
                return io_error(e.path, GetLastError());
            }
            return {};
        },
        [](const DirEntry& e) -> Result<void> {
            if (!RemoveDirectoryW(e.path.c_str())) {
                DWORD code = GetLastError();
                // a program that started in the folder holds it, also one that is just ending: wait a little, then
                // leave the empty folder to Windows, which removes it at the next start
                for (int i = 0; i < 10 && code == ERROR_SHARING_VIOLATION; ++i) {
                    Sleep(200);
                    code = RemoveDirectoryW(e.path.c_str()) ? ERROR_SUCCESS : GetLastError();
                }
                if (code == ERROR_SUCCESS || (code == ERROR_SHARING_VIOLATION && MoveFileExW(e.path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT))) {
                    return {};
                }
                if (!gone(code) && code != ERROR_DIR_NOT_EMPTY) { // not empty: the user keeps files there
                    return io_error(e.path, code);
                }
            }
            return {};
        },
        [](const TaskEntry& e) -> Result<void> {
            const auto now = tasks::enabled(e.path);
            if (now && !now.value()) {
                return {}; // the task is gone since: nothing to restore
            }
            return tasks::set_enabled(e.path, e.enabled);
        },
        [](const NewTaskEntry& e) -> Result<void> {
            if (const auto r = tasks::remove(e.path); !r) {
                return r;
            }
            tasks::remove_folder_if_empty(std::wstring_view(e.path).substr(0, e.path.rfind(L'\\')));
            return {};
        },
        [](const DefenderEntry& e) -> Result<void> {
            if (!service_exists(L"WinDefend")) {
                // Defender was removed from Windows, its provider with it: only the registry can still hold the exclusion
                return reg_delete_value(std::wstring(LR"(HKLM\SOFTWARE\Microsoft\Windows Defender\Exclusions\)") + (e.kind == defender::Kind::path ? L"Paths" : L"Processes"), e.value);
            }
            const auto removed = defender::remove(e.kind, e.value);
            if (removed) {
                return {};
            }
            // an earlier try can have removed it; a list we may not see cannot prove that
            const auto now = defender::exclusions();
            if (now && now.value().visible && !defender::contains(e.kind == defender::Kind::path ? now.value().paths : now.value().processes, e.value)) {
                return {};
            }
            return removed;
        },
        [](const BlockEntry& e) -> Result<void> {
            const auto text = read_file(e.file);
            if (!text) {
                return text.error();
            }
            if (!text.value()) {
                return {}; // no file, no block
            }
            const std::string without = strip_block(*text.value(), to_utf8(e.begin), to_utf8(e.end));
            if (without == *text.value()) {
                return {};
            }
            return write_file_in_place(e.file, without);
        },
    }, entry);
}

Result<Journal> Journal::open(std::filesystem::path file) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (ec) {
        return io_error(file.parent_path().native(), static_cast<unsigned long>(ec.value()));
    }
    Journal journal(std::move(file));
    const auto existing = journal.entries();
    if (!existing) {
        return existing.error();
    }
    const wil::unique_hfile handle(CreateFileW(journal.file_.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!handle) {
        return io_error(journal.file_.native(), GetLastError());
    }
    return journal;
}

Result<std::vector<Entry>> Journal::entries() const {
    auto text = read_file(file_);
    if (!text) {
        return text.error();
    }
    if (!text.value()) {
        return std::vector<Entry>{};
    }
    auto parsed = parse(*text.value(), file_.native());
    if (!parsed) {
        return parsed.error();
    }
    return std::move(parsed.value().entries);
}

Result<void> Journal::record(const Entry& entry) {
    const auto line = to_line(entry);
    if (!line) {
        return Error{tf<Text::journal_cannot_store>(file_.native())};
    }
    const wil::unique_hfile handle(CreateFileW(file_.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!handle) {
        return io_error(file_.native(), GetLastError());
    }
    std::string text;
    if (const DWORD code = read_all(handle.get(), text); code != ERROR_SUCCESS) {
        return io_error(file_.native(), code);
    }
    const auto parsed = parse(text, file_.native());
    if (!parsed) {
        return parsed.error();
    }
    for (const Entry& known : parsed.value().entries) {
        if (same_target(known, entry)) {
            return {}; // its original is already written down
        }
    }
    std::string add;
    if (parsed.value().valid_bytes == 0) {
        add = std::string(kMagic) + '\t' + std::to_string(kVersion) + '\n';
    }
    add += *line;
    add += '\n';
    // over a cut-off tail, if there is one
    LARGE_INTEGER at = {};
    at.QuadPart = static_cast<LONGLONG>(parsed.value().valid_bytes);
    DWORD wrote = 0;
    if (!SetFilePointerEx(handle.get(), at, nullptr, FILE_BEGIN) || !SetEndOfFile(handle.get()) ||
        !WriteFile(handle.get(), add.data(), static_cast<DWORD>(add.size()), &wrote, nullptr) || wrote != add.size() ||
        !FlushFileBuffers(handle.get())) {
        return io_error(file_.native(), GetLastError());
    }
    return {};
}

Result<void> Journal::set_reg(std::wstring_view key, std::wstring_view name, const RegValue& value) {
    auto old = reg_read(key, name);
    if (!old) {
        return old.error();
    }
    // keys that do not exist yet, deepest first
    std::vector<std::wstring> missing;
    std::wstring up(key);
    for (;;) {
        const auto exists = reg_key_exists(up);
        if (!exists) {
            return exists.error();
        }
        if (exists.value()) {
            break;
        }
        missing.push_back(up);
        const std::size_t slash = up.rfind(L'\\');
        if (slash == std::wstring::npos) {
            break;
        }
        up.resize(slash);
    }
    for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
        if (const auto r = record(KeyEntry{*it}); !r) {
            return r;
        }
    }
    if (const auto r = record(RegEntry{std::wstring(key), std::wstring(name), std::move(old.value())}); !r) {
        return r;
    }
    return reg_write(key, name, value);
}

Result<void> Journal::set_service(std::wstring_view name, StartMode mode) {
    const auto old = service_start_mode(name);
    if (!old) {
        return old.error();
    }
    if (!old.value()) {
        return Error{tf<Text::svc_failed>(name, static_cast<unsigned long>(ERROR_SERVICE_DOES_NOT_EXIST))};
    }
    if (const auto r = record(SvcEntry{std::wstring(name), *old.value()}); !r) {
        return r;
    }
    return set_service_start_mode(name, mode);
}

Result<void> Journal::make_dir(const std::filesystem::path& dir) {
    // folders that do not exist yet, deepest first
    std::vector<std::filesystem::path> missing;
    for (std::filesystem::path up = dir; !up.empty();) {
        std::error_code ec;
        if (std::filesystem::exists(up, ec)) {
            break;
        }
        missing.push_back(up);
        std::filesystem::path parent = up.parent_path();
        if (parent == up) {
            break;
        }
        up = std::move(parent);
    }
    for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
        if (const auto r = record(DirEntry{it->native()}); !r) {
            return r;
        }
        if (!CreateDirectoryW(it->c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
            return io_error(it->native(), GetLastError());
        }
    }
    return {};
}

Result<void> Journal::put_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    if (const auto r = record(FileEntry{to.native()}); !r) {
        return r;
    }
    if (!CopyFileW(from.c_str(), to.c_str(), FALSE)) {
        return io_error(to.native(), GetLastError());
    }
    return {};
}

Result<void> Journal::set_task_enabled(std::wstring_view path, bool on) {
    const auto old = tasks::enabled(path);
    if (!old) {
        return old.error();
    }
    if (!old.value()) {
        return io_error(path, ERROR_FILE_NOT_FOUND);
    }
    if (const auto r = record(TaskEntry{std::wstring(path), *old.value()}); !r) {
        return r;
    }
    return tasks::set_enabled(path, on);
}

Result<void> Journal::add_weekly_task(const tasks::Weekly& task) {
    if (const auto r = record(NewTaskEntry{task.path}); !r) {
        return r;
    }
    return tasks::create_weekly(task);
}

Result<void> Journal::add_system_task(const tasks::AtLogon& task) {
    if (const auto r = record(NewTaskEntry{task.path}); !r) {
        return r;
    }
    return tasks::create_system_logon(task);
}

Result<void> Journal::add_user_logon_task(const tasks::AtLogon& task) {
    if (const auto r = record(NewTaskEntry{task.path}); !r) {
        return r;
    }
    return tasks::create_user_logon(task);
}

Result<void> Journal::add_defender_exclusion(defender::Kind kind, std::wstring_view value) {
    if (const auto r = record(DefenderEntry{kind, std::wstring(value)}); !r) {
        return r;
    }
    return defender::add(kind, value);
}

Result<void> Journal::add_text_block(const std::filesystem::path& file, std::string_view begin, std::string_view body, std::string_view end) {
    auto text = read_file(file);
    if (!text) {
        return text.error();
    }
    const std::string old = text.value() ? std::move(*text.value()) : std::string();
    if (has_block(old, begin)) {
        return {};
    }
    if (const auto r = record(BlockEntry{file.native(), to_wide(begin), to_wide(end)}); !r) {
        return r;
    }
    return write_file_in_place(file, with_block(old, begin, body, end));
}

void Journal::discard_if_empty() {
    const auto all = entries();
    if (all && all.value().empty()) {
        DeleteFileW(file_.c_str());
        RemoveDirectoryW(file_.parent_path().c_str()); // only when empty
    }
}

Result<void> Journal::undo() {
    const auto all = entries();
    if (!all) {
        return all.error();
    }
    std::wstring errors;
    for (auto it = all.value().rbegin(); it != all.value().rend(); ++it) {
        if (const auto r = restore(*it); !r) {
            if (!errors.empty()) {
                errors += L"; ";
            }
            errors += r.error().message;
        }
    }
    if (!errors.empty()) {
        return Error{std::move(errors)};
    }
    DeleteFileW(file_.c_str());
    RemoveDirectoryW(file_.parent_path().c_str()); // only when empty
    return {};
}

} // namespace wincpp::journal
