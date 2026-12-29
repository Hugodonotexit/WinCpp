#include "update.h"

#include <algorithm>
#include <charconv>
#include <chrono>

#include <windows.h>

#include <winhttp.h>

#include <sodium.h>

#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

#ifndef WINCPP_UPDATE_URL
#define WINCPP_UPDATE_URL ""
#endif
#ifndef WINCPP_UPDATE_KEY
#define WINCPP_UPDATE_KEY ""
#endif
#ifndef WINCPP_VERSION_TEXT
#define WINCPP_VERSION_TEXT "v0.0.0"
#endif

namespace wincpp::update {

namespace {

namespace fs = std::filesystem;

constexpr wchar_t kMarker[] = L"version.txt"; // in the install folder

Error failed(Text what) {
    return Error{std::wstring(t(what))};
}

bool ready() {
    static const bool good = sodium_init() >= 0;
    return good;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

fs::path with_end(const fs::path& path, std::wstring_view end) {
    return fs::path(path.native() + std::wstring(end));
}

/// A free name for the old file: an earlier ".old" may still belong to a running program.
fs::path aside(const fs::path& target) {
    const fs::path old = with_end(target, L".old");
    std::error_code ec;
    fs::remove(old, ec);
    if (!fs::exists(old, ec)) {
        return old;
    }
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return with_end(target, L".old" + std::to_wstring(seconds));
}

using Internet = wil::unique_any<HINTERNET, decltype(&::WinHttpCloseHandle), ::WinHttpCloseHandle>;

} // namespace

std::string hex(std::span<const std::uint8_t> bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    for (const std::uint8_t b : bytes) {
        out += kDigits[b >> 4];
        out += kDigits[b & 15];
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> unhex(std::string_view text) {
    if (text.size() % 2 != 0) {
        return std::nullopt;
    }
    const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const int high = digit(text[i]), low = digit(text[i + 1]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        out.push_back(static_cast<std::uint8_t>(high * 16 + low));
    }
    return out;
}

std::string sha256_hex(std::string_view bytes) {
    std::uint8_t hash[crypto_hash_sha256_BYTES] = {};
    crypto_hash_sha256(hash, reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size());
    return hex(hash);
}

std::optional<std::vector<std::uint64_t>> parse_version(std::string_view text) {
    text = trim(text);
    if (text.empty() || text.front() != 'v') {
        return std::nullopt;
    }
    text.remove_prefix(1);
    std::vector<std::uint64_t> out;
    while (true) {
        const std::size_t dot = text.find('.');
        const std::string_view part = text.substr(0, dot);
        std::uint64_t number = 0;
        const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), number);
        if (part.empty() || error != std::errc() || end != part.data() + part.size() || out.size() >= 8) {
            return std::nullopt;
        }
        out.push_back(number);
        if (dot == std::string_view::npos) {
            return out;
        }
        text.remove_prefix(dot + 1);
    }
}

Action version_action(std::span<const std::uint64_t> offered, const std::optional<std::vector<std::uint64_t>>& recorded, const std::optional<std::vector<std::uint64_t>>& own) {
    const auto less = [](std::span<const std::uint64_t> a, const std::vector<std::uint64_t>& b) { return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end()); };
    const auto same = [](std::span<const std::uint64_t> a, const std::vector<std::uint64_t>& b) { return std::equal(a.begin(), a.end(), b.begin(), b.end()); };
    // the floor is the highest version known here: neither a fresh install nor a newer installer is taken down
    if ((recorded && less(offered, *recorded)) || (own && less(offered, *own))) {
        return Action::rollback;
    }
    const std::optional<std::vector<std::uint64_t>>& done = recorded ? recorded : own;
    if (done && same(offered, *done)) {
        return Action::up_to_date;
    }
    return Action::proceed;
}

bool safe_name(std::string_view name) {
    if (name.size() < 5 || name.size() > 100 || name.front() == ' ' || name.front() == '.' || name.find("..") != std::string_view::npos) {
        return false;
    }
    const std::string_view end = name.substr(name.size() - 4);
    const bool exe = end[0] == '.' && (end[1] | 32) == 'e' && (end[2] | 32) == 'x' && (end[3] | 32) == 'e';
    return exe && std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' || c == '_' || c == '-';
    });
}

bool signed_by(std::string_view text, std::string_view signature_hex, std::string_view key_hex) {
    const auto key = unhex(trim(key_hex));
    const auto signature = unhex(trim(signature_hex));
    return ready() && key && key->size() == crypto_sign_PUBLICKEYBYTES && signature && signature->size() == crypto_sign_BYTES &&
           crypto_sign_verify_detached(signature->data(), reinterpret_cast<const unsigned char*>(text.data()), text.size(), key->data()) == 0;
}

Result<Manifest> verify(std::string_view text, std::string_view signature_hex, std::string_view key_hex) {
    const auto key = unhex(trim(key_hex));
    if (!ready() || !key || key->size() != crypto_sign_PUBLICKEYBYTES) {
        return failed(Text::upd_bad_key);
    }
    const auto signature = unhex(trim(signature_hex));
    if (!signature || signature->size() != crypto_sign_BYTES ||
        crypto_sign_verify_detached(signature->data(), reinterpret_cast<const unsigned char*>(text.data()), text.size(), key->data()) != 0) {
        return failed(Text::upd_bad_signature);
    }
    return parse_manifest(text); // signed by the owner from here on; a malformed one is still refused whole
}

Result<Manifest> parse_manifest(std::string_view text) {
    Manifest out;
    int line_number = 0;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.remove_suffix(1);
        }
        if (line.empty()) {
            continue;
        }
        ++line_number;
        if (line_number == 1) {
            if (line != kManifestHead) {
                return failed(Text::upd_bad_manifest);
            }
        } else if (line_number == 2) {
            constexpr std::string_view kVersion = "version ";
            if (!line.starts_with(kVersion) || !parse_version(line.substr(kVersion.size()))) {
                return failed(Text::upd_bad_manifest);
            }
            out.version = line.substr(kVersion.size());
        } else {
            if (line.size() < 66 || line[64] != ' ' || !unhex(line.substr(0, 64)) || !safe_name(line.substr(65)) || out.files.size() >= 200) {
                return failed(Text::upd_bad_manifest);
            }
            std::string sha(line.substr(0, 64));
            std::transform(sha.begin(), sha.end(), sha.begin(), [](char c) { return c >= 'A' && c <= 'F' ? static_cast<char>(c + 32) : c; });
            out.files.emplace_back(std::move(sha), std::string(line.substr(65)));
        }
    }
    if (line_number < 2) {
        return failed(Text::upd_bad_manifest);
    }
    return out;
}

Result<void> swap_all(const fs::path& fresh, std::span<const fs::path> targets) {
    std::error_code ec;
    const auto drop_staged = [&targets] {
        std::error_code ignored;
        for (const fs::path& target : targets) {
            fs::remove(with_end(target, L".new"), ignored);
        }
    };
    for (const fs::path& target : targets) {
        fs::copy_file(fresh, with_end(target, L".new"), fs::copy_options::overwrite_existing, ec);
        if (ec) {
            drop_staged();
            return Error{target.native() + L": " + to_wide(ec.message())};
        }
    }
    std::vector<std::pair<fs::path, fs::path>> done; // target, where its old file went
    for (const fs::path& target : targets) {
        const fs::path old = aside(target);
        fs::rename(target, old, ec);
        if (!ec) {
            fs::rename(with_end(target, L".new"), target, ec);
            if (ec) {
                std::error_code back;
                fs::rename(old, target, back);
            }
        }
        if (ec) {
            std::error_code back;
            for (auto it = done.rbegin(); it != done.rend(); ++it) {
                fs::remove(it->first, back);
                fs::rename(it->second, it->first, back); // the old files return: all or none
            }
            drop_staged();
            return Error{target.native() + L": " + to_wide(ec.message())};
        }
        done.emplace_back(target, old);
    }
    return {};
}

void sweep(const fs::path& folder) {
    std::error_code ec;
    std::vector<fs::path> gone;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::wstring name = it->path().filename().native();
        if (name.find(L".exe.old") != std::wstring::npos || name.ends_with(L".exe.new")) {
            gone.push_back(it->path());
        }
    }
    for (const fs::path& path : gone) {
        fs::remove(path, ec); // fails for one that still runs: the next run takes it
    }
}

KeyPair make_key() {
    unsigned char public_key[crypto_sign_PUBLICKEYBYTES] = {}, secret_key[crypto_sign_SECRETKEYBYTES] = {};
    if (ready()) {
        crypto_sign_keypair(public_key, secret_key);
    }
    KeyPair out{hex(secret_key), hex(public_key)};
    sodium_memzero(secret_key, sizeof(secret_key));
    return out;
}

Result<std::string> sign(std::string_view text, std::string_view secret_hex) {
    auto secret = unhex(trim(secret_hex));
    if (!ready() || !secret || secret->size() != crypto_sign_SECRETKEYBYTES) {
        return failed(Text::upd_bad_key);
    }
    unsigned char signature[crypto_sign_BYTES] = {};
    crypto_sign_detached(signature, nullptr, reinterpret_cast<const unsigned char*>(text.data()), text.size(), secret->data());
    sodium_memzero(secret->data(), secret->size());
    return hex(signature);
}

Result<std::string> make_manifest(const fs::path& folder, std::string_view version) {
    if (!parse_version(version)) {
        return failed(Text::upd_bad_manifest);
    }
    std::vector<std::pair<std::string, std::string>> files; // name, sha
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = to_utf8(it->path().filename().native());
        if (!it->is_regular_file(ec) || !safe_name(name)) {
            continue;
        }
        const auto bytes = read_file(it->path());
        if (!bytes || !bytes.value()) {
            return Error{it->path().native()};
        }
        files.emplace_back(name, sha256_hex(*bytes.value()));
    }
    if (ec || files.empty()) {
        return Error{folder.native()};
    }
    std::sort(files.begin(), files.end());
    std::string out = std::string(kManifestHead) + "\nversion " + std::string(version) + "\n";
    for (const auto& [name, sha] : files) {
        out += sha + " " + name + "\n";
    }
    return out;
}

Source built_in() {
    return {to_wide(WINCPP_UPDATE_URL), WINCPP_UPDATE_KEY};
}

std::string own_version() {
    return WINCPP_VERSION_TEXT;
}

Result<std::string> fetch(const std::wstring& url, std::size_t max, const wchar_t* accept) {
    const auto bad = [&url](DWORD code) { return Error{tf<Text::upd_download>(url, code)}; };
    URL_COMPONENTS parts = {};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[256] = {}, path[2048] = {};
    parts.lpszHostName = host;
    parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) {
        return bad(GetLastError());
    }
    if (parts.nScheme != INTERNET_SCHEME_HTTPS) {
        return bad(ERROR_WINHTTP_UNRECOGNIZED_SCHEME); // never over plain http, also not after a redirect (WinHTTP's default)
    }
    const Internet session(WinHttpOpen(L"wincpp-update", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    const Internet connection(session ? WinHttpConnect(session.get(), host, parts.nPort, 0) : nullptr);
    const wchar_t* kinds[] = {accept, nullptr};
    const Internet request(connection ? WinHttpOpenRequest(connection.get(), L"GET", path, nullptr, WINHTTP_NO_REFERER, accept != nullptr ? kinds : WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr);
    if (!request) {
        return bad(GetLastError());
    }
    WinHttpSetTimeouts(request.get(), 15000, 15000, 30000, 30000);
    if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request.get(), nullptr)) {
        return bad(GetLastError());
    }
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) || status != 200) {
        return bad(status);
    }
    std::string out;
    std::vector<char> buffer(1 << 16);
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &got)) {
            return bad(GetLastError());
        }
        if (got == 0) {
            return out;
        }
        if (out.size() + got > max) {
            return bad(ERROR_FILE_TOO_LARGE);
        }
        out.append(buffer.data(), got);
    }
}

namespace {

struct Wanted {
    std::string sha, name;
    std::vector<fs::path> targets;
};

struct Found {
    Outcome out;
    std::vector<fs::path> folders; // the install folder and each component's own under it
    std::vector<Wanted> wanted;
};

/// Reads the signed list and compares it with what is installed.
Result<Found> look(const Source& source, const fs::path& install_dir) {
    if (source.base_url.empty() || source.key_hex.empty()) {
        return failed(Text::upd_no_source);
    }
    const auto text = fetch(source.base_url + L"/manifest.txt", kMaxManifest);
    if (!text) {
        return text.error();
    }
    const auto signature = fetch(source.base_url + L"/manifest.sig", 1024);
    if (!signature) {
        return signature.error();
    }
    const auto manifest = verify(text.value(), signature.value(), source.key_hex);
    if (!manifest) {
        return manifest.error();
    }
    Found found;
    Outcome& out = found.out;
    out.version = manifest.value().version;
    std::optional<std::vector<std::uint64_t>> recorded;
    if (const auto bytes = read_file(install_dir / kMarker); bytes && bytes.value()) {
        recorded = parse_version(*bytes.value());
    }
    const Action action = version_action(*parse_version(out.version), recorded, parse_version(own_version()));
    if (action == Action::rollback) {
        return Error{tf<Text::upd_rollback>(to_wide(out.version))};
    }
    if (action == Action::up_to_date) {
        out.up_to_date = true;
        return found;
    }
    found.folders.push_back(install_dir);
    std::error_code ec;
    for (fs::directory_iterator it(install_dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_directory(ec) && !it->is_symlink(ec)) {
            found.folders.push_back(it->path());
        }
    }
    // only what is installed is replaced: an update never adds a program
    for (const auto& [sha, name] : manifest.value().files) {
        Wanted one{sha, name, {}};
        for (const fs::path& folder : found.folders) {
            const auto installed = read_file(folder / to_wide(name));
            if (installed && installed.value() && sha256_hex(*installed.value()) != sha) {
                one.targets.push_back(folder / to_wide(name));
            }
        }
        if (!one.targets.empty()) {
            out.changed.push_back(to_wide(name));
            found.wanted.push_back(std::move(one));
        }
    }
    return found;
}

/// The file's bytes from the release, checked against the signed list.
Result<std::string> fetch_checked(const Source& source, const Wanted& one) {
    std::wstring address = source.base_url + L"/";
    for (const char c : one.name) {
        address += c == ' ' ? std::wstring(L"%20") : std::wstring(1, static_cast<wchar_t>(c));
    }
    auto bytes = fetch(address, kMaxFile);
    if (bytes && sha256_hex(bytes.value()) != one.sha) {
        return Error{tf<Text::upd_hash>(to_wide(one.name))};
    }
    return bytes;
}

} // namespace

std::optional<std::string> kept_file(const fs::path& path, std::string_view sha) {
    std::error_code ec;
    if (const auto size = fs::file_size(path, ec); ec || size > kMaxFile) {
        return std::nullopt;
    }
    auto bytes = read_file(path);
    if (!bytes || !bytes.value() || sha256_hex(*bytes.value()) != sha) {
        return std::nullopt;
    }
    return std::move(*bytes.value());
}

void drop_other_versions(const fs::path& cache, std::string_view version) {
    std::vector<fs::path> old;
    std::error_code ec;
    for (fs::directory_iterator it(cache, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = to_utf8(it->path().filename().wstring());
        if (name != version && parse_version(name)) {
            old.push_back(it->path());
        }
    }
    for (const fs::path& folder : old) {
        fs::remove_all(folder, ec);
    }
}

Result<Outcome> download(const Source& source, const fs::path& install_dir, const fs::path& cache, const std::function<void(const Outcome&)>& on_found) {
    auto found = look(source, install_dir);
    if (!found) {
        return found.error();
    }
    Outcome& out = found.value().out;
    if (out.changed.empty() && parse_version(out.version) == parse_version(own_version())) {
        out.up_to_date = true; // put in place by hand: the recorded version is an older one
    }
    drop_other_versions(cache, out.up_to_date ? std::string_view() : std::string_view(out.version));
    if (out.up_to_date) {
        return out;
    }
    on_found(out);
    const fs::path folder = cache / to_wide(out.version);
    std::error_code ec;
    fs::create_directories(folder, ec);
    for (const Wanted& one : found.value().wanted) {
        const fs::path file = folder / to_wide(one.name);
        if (kept_file(file, one.sha)) {
            continue; // from an earlier look
        }
        const auto bytes = fetch_checked(source, one);
        if (!bytes) {
            return bytes.error();
        }
        if (const auto written = write_file_atomic(file, bytes.value()); !written) {
            return written.error();
        }
    }
    return out;
}

Result<Outcome> run(const Source& source, const fs::path& install_dir, bool check_only, const fs::path& kept) {
    auto found = look(source, install_dir);
    if (!found) {
        return found.error();
    }
    const auto& [out, folders, wanted] = found.value();
    if (check_only || out.up_to_date) {
        return out;
    }
    // every download is checked before the first file is touched
    for (const fs::path& folder : folders) {
        sweep(folder);
    }
    const fs::path staging = install_dir / L"update-tmp"; // inside the install folder: only administrators write there
    std::error_code ec;
    fs::remove_all(staging, ec);
    fs::create_directories(staging, ec);
    const auto clean = wil::scope_exit([&staging] {
        std::error_code ignored;
        fs::remove_all(staging, ignored);
    });
    for (const Wanted& one : wanted) {
        // anyone may write into `kept`: the bytes that were checked are the ones that are written, the file is not read again
        std::optional<std::string> bytes = kept.empty() ? std::nullopt : kept_file(kept / to_wide(one.name), one.sha);
        if (!bytes) {
            auto fetched = fetch_checked(source, one);
            if (!fetched) {
                return fetched.error();
            }
            bytes = std::move(fetched.value());
        }
        if (const auto written = write_file_atomic(staging / to_wide(one.name), *bytes); !written) {
            return written.error();
        }
    }
    for (const Wanted& one : wanted) {
        if (const auto swapped = swap_all(staging / to_wide(one.name), one.targets); !swapped) {
            return swapped.error();
        }
    }
    // last: a run that stopped before this line is taken up again
    if (const auto written = write_file_atomic(install_dir / kMarker, out.version + "\n"); !written) {
        return written.error();
    }
    return out;
}

} // namespace wincpp::update
