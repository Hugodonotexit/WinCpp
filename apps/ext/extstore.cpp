#include "extstore.h"

#include <algorithm>
#include <utility>

#include <windows.h>

#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/ui/style.h>
#include <wincpp/utf16.h>

#include "update.h"
#include "zipfile.h"

namespace fs = std::filesystem;

namespace wincpp::ext {

namespace {

constexpr std::size_t kMaxZip = 64U << 20;
constexpr std::uint64_t kMaxUnpacked = 512ULL << 20;

Error file_error(const fs::path& path, const std::error_code& ec) {
    return io_error(path.native(), static_cast<unsigned long>(ec.value()));
}

/// A new empty folder to work in. Beside the extensions, so that moving a finished one into place is one rename.
Result<fs::path> new_staging(const fs::path& root) {
    static unsigned count = 0;
    const fs::path made = root / L".new" / (std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++count));
    std::error_code ec;
    fs::create_directories(made, ec);
    if (ec) {
        return file_error(made, ec);
    }
    return made;
}

Result<Extension> read_manifest(const fs::path& folder) {
    const fs::path path = folder / kManifestName;
    const auto text = read_file(path);
    if (!text) {
        return text.error();
    }
    if (!text.value()) {
        return Error{tf<Text::ext_no_manifest>(kManifestName)};
    }
    return parse(*text.value(), kManifestName);
}

/// Unpacks a downloaded ZIP and gives the folder that holds the manifest: the top, or the one folder there, which is
/// how GitHub packs a repository.
Result<fs::path> unpacked(const fs::path& staging, const wchar_t* name, const std::string& bytes) {
    const fs::path zip = staging / (std::wstring(name) + L".zip"), into = staging / name;
    if (const auto written = write_file_atomic(zip, bytes); !written) {
        return written.error();
    }
    std::error_code ec;
    fs::create_directory(into, ec);
    files::zip::Progress progress;
    progress.most = kMaxUnpacked;
    if (const DWORD code = files::zip::unpack(zip.native(), into.native(), &progress); code != 0) {
        return io_error(name, code == ERROR_CANCELLED ? ERROR_FILE_TOO_LARGE : code);
    }
    fs::remove(zip, ec);
    if (!fs::exists(into / kManifestName, ec)) {
        std::vector<fs::path> inside;
        for (fs::directory_iterator it(into, ec), end; !ec && it != end; it.increment(ec)) {
            inside.push_back(it->path());
        }
        if (inside.size() == 1 && fs::is_directory(inside.front(), ec)) {
            return inside.front();
        }
    }
    return into;
}

/// Works, and the programs it starts are there.
Result<void> usable(const Extension& extension, const fs::path& folder) {
    const auto own = update::parse_version("v" + extension.needs);
    if (!extension.needs.empty() && (!own || *own > update::parse_version(update::own_version()).value_or(std::vector<std::uint64_t>()))) {
        return Error{tf<Text::ext_needs>(extension.name, to_wide(extension.needs))};
    }
    for (const Look& look : extension.looks) {
        if (ui::style_name(ui::parse_style(look.base)) != look.base) {
            return Error{tf<Text::ext_bad_manifest>(kManifestName, L"[look." + to_wide(look.id) + L"] base")};
        }
    }
    std::vector<const Command*> commands;
    for (const MenuCommand& one : extension.menu) {
        commands.push_back(&one.run);
    }
    for (const Widget& one : extension.widgets) {
        commands.push_back(&one.run);
        if (one.click) {
            commands.push_back(&*one.click);
        }
    }
    for (const Command* one : commands) {
        std::error_code ec;
        if (!fs::is_regular_file(folder / one->file, ec)) {
            return Error{tf<Text::ext_no_program>(one->file)};
        }
    }
    return {};
}

Result<std::string> commit_of(const Origin& origin) {
    if (is_commit(origin.ref)) {
        return origin.ref;
    }
    // asked for this kind, GitHub answers with the commit's number and nothing else
    const std::string address = "https://api.github.com/repos/" + origin.owner + "/" + origin.repository + "/commits/" + (origin.ref.empty() ? "HEAD" : origin.ref);
    auto answer = update::fetch(to_wide(address), 1024, L"application/vnd.github.sha");
    if (answer && !is_commit(answer.value())) {
        return Error{tf<Text::upd_download>(to_wide(address), 0)};
    }
    return answer;
}

Result<Prepared> from_github(const fs::path& root, const Origin& origin, const std::string& commit) {
    auto staging = new_staging(root);
    if (!staging) {
        return staging.error();
    }
    Prepared out;
    out.staging = staging.value();
    out.from = origin_text(origin);
    out.commit = commit;
    const auto bytes = update::fetch(to_wide("https://codeload.github.com/" + origin.owner + "/" + origin.repository + "/zip/" + commit), kMaxZip);
    if (!bytes) {
        return bytes.error();
    }
    auto folder = unpacked(out.staging, L"source", bytes.value());
    if (!folder) {
        return folder.error();
    }
    auto manifest = read_manifest(folder.value());
    if (!manifest) {
        return manifest.error();
    }
    if (const Extension& listed = manifest.value(); !listed.package_url.empty()) {
        // the commit names the package's bytes by their hash, so it still says exactly what is installed
        if (!package_belongs(listed.package_url, origin)) {
            return Error{tf<Text::ext_bad_manifest>(kManifestName, L"[package] zip")};
        }
        const auto package = update::fetch(to_wide(listed.package_url), kMaxZip);
        if (!package) {
            return package.error();
        }
        if (update::sha256_hex(package.value()) != listed.package_sha) {
            return Error{tf<Text::upd_hash>(to_wide(listed.package_url))};
        }
        folder = unpacked(out.staging, L"package", package.value());
        if (!folder) {
            return folder.error();
        }
        auto inner = read_manifest(folder.value());
        if (!inner) {
            return inner.error();
        }
        if (inner.value().id != listed.id) {
            return Error{tf<Text::ext_bad_manifest>(kManifestName, L"[extension] id")};
        }
        manifest = std::move(inner);
    }
    out.folder = folder.value();
    out.extension = std::move(manifest).value();
    if (const auto fine = usable(out.extension, out.folder); !fine) {
        return fine.error();
    }
    return out;
}

Result<Prepared> from_store(const fs::path& root, const std::string& id, const std::string& have = {}) {
    const std::wstring address = kStoreGet + to_wide(id);
    const auto answer = update::fetch(address, 4096);
    if (!answer) {
        return answer.error();
    }
    const auto listing = parse_listing(answer.value(), id, address);
    if (!listing) {
        return listing.error();
    }
    if (!listing.value()) {
        return Error{tf<Text::ext_not_listed>(to_wide(id))};
    }
    const auto& [origin, commit] = *listing.value();
    if (commit == have) {
        Prepared same;
        same.commit = commit;
        return same;
    }
    auto out = from_github(root, origin, commit);
    if (out && out.value().extension.id != id) {
        return Error{tf<Text::ext_bad_manifest>(kManifestName, L"[extension] id")};
    }
    if (out) {
        out.value().store = true;
    }
    return out;
}

Result<Prepared> from_folder(const fs::path& root, const fs::path& source) {
    auto manifest = read_manifest(source);
    if (!manifest) {
        return manifest.error();
    }
    if (const auto fine = usable(manifest.value(), source); !fine) {
        return fine.error();
    }
    auto staging = new_staging(root);
    if (!staging) {
        return staging.error();
    }
    Prepared out;
    out.staging = staging.value();
    out.folder = out.staging / L"source";
    out.from = to_utf8(source.native());
    out.extension = std::move(manifest).value();
    std::error_code ec;
    fs::create_directory(out.folder, ec);
    for (fs::directory_iterator it(source, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().filename() != L".git") {
            fs::copy(it->path(), out.folder / it->path().filename(), fs::copy_options::recursive, ec);
            if (ec) {
                break;
            }
        }
    }
    if (ec) {
        return file_error(source, ec);
    }
    return out;
}

std::optional<Installed> find(const fs::path& root, const std::string& id) {
    for (Installed& one : installed(root)) {
        if (one.extension.id == id) {
            return std::move(one);
        }
    }
    return std::nullopt;
}

/// Moves a folder. A widget that was just told to end may hold it for a moment longer.
std::error_code move_folder(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    for (int i = 0; i < 50; ++i) {
        fs::rename(from, to, ec);
        if (!ec || (ec.value() != ERROR_ACCESS_DENIED && ec.value() != ERROR_SHARING_VIOLATION)) {
            break;
        }
        Sleep(100);
    }
    return ec;
}

/// Tells the programs that show extensions to read them again.
void changed(const fs::path& where) {
    if (where == root()) {
        ui::announce_settings();
    }
}

/// The look in use when it is one of this extension's: its id.
std::string worn(const std::string& id) {
    const std::string from = ui::palette_from();
    return from.starts_with(id + "/") ? from.substr(id.size() + 1) : std::string();
}

void undress(const std::string& id) {
    if (!worn(id).empty()) {
        ui::set_style(ui::current_style());
    }
}

} // namespace

Prepared::Prepared(Prepared&& other) noexcept
    : extension(std::move(other.extension)), from(std::move(other.from)), commit(std::move(other.commit)), store(other.store), staging(std::exchange(other.staging, {})), folder(std::move(other.folder)) {}

Prepared& Prepared::operator=(Prepared&& other) noexcept {
    std::swap(extension, other.extension);
    std::swap(from, other.from);
    std::swap(commit, other.commit);
    std::swap(store, other.store);
    std::swap(staging, other.staging);
    std::swap(folder, other.folder);
    return *this;
}

Prepared::~Prepared() {
    if (!staging.empty()) {
        std::error_code ec;
        fs::remove_all(staging, ec);
        fs::remove(staging.parent_path(), ec); // when no other one is being prepared
    }
}

Result<Prepared> prepare(const fs::path& root, std::wstring_view typed) {
    const fs::path folder(typed);
    std::error_code ec;
    if (folder.is_absolute() && fs::is_directory(folder, ec)) {
        return from_folder(root, folder);
    }
    const std::string text = to_utf8(typed);
    if (good_id(text)) {
        return from_store(root, text);
    }
    const auto origin = parse_origin(text);
    if (!origin) {
        return Error{tf<Text::ext_bad_origin>(typed)};
    }
    const auto commit = commit_of(*origin);
    if (!commit) {
        return commit.error();
    }
    return from_github(root, *origin, commit.value());
}

Result<void> install(const fs::path& root, Prepared& ready) {
    const std::string id = ready.extension.id;
    const auto old = find(root, id);
    if (old) {
        const auto before = parse_origin(old->from), now = parse_origin(ready.from);
        // the store knows a repository by its number and follows it when it gets another name
        const bool same = old->from == ready.from || (old->store && ready.store) || (before && now && CompareStringOrdinal(to_wide(before->owner + "/" + before->repository).c_str(), -1, to_wide(now->owner + "/" + now->repository).c_str(), -1, TRUE) == CSTR_EQUAL);
        if (!same) {
            return Error{tf<Text::ext_other>(to_wide(id), to_wide(old->from))}; // nobody takes the place of another one's by its name
        }
        if (old->on) {
            if (const auto off = switch_on(root, id, false); !off) {
                return off.error();
            }
        }
    }
    const fs::path place = root / to_wide(id), aside = ready.staging / L"old";
    std::error_code ec;
    const bool there = fs::exists(place, ec);
    ec = there ? move_folder(place, aside) : std::error_code();
    if (!ec) {
        ec = move_folder(ready.folder, place);
        if (ec && there) {
            (void)move_folder(aside, place);
        }
    }
    if (ec) {
        if (old && old->on) {
            (void)switch_on(root, id, true);
        }
        return file_error(place, ec);
    }
    Installed note;
    note.extension.id = id;
    note.from = ready.from;
    note.commit = ready.commit;
    note.store = ready.store;
    note.on = !old || old->on;
    if (const auto written = write_note(root, note); !written) {
        return written.error();
    }
    if (const std::string look = worn(id); !look.empty()) {
        const auto same = std::ranges::find(ready.extension.looks, look, &Look::id);
        if (same != ready.extension.looks.end()) {
            wear(ready.extension, *same); // its colours may be others now
        } else {
            undress(id);
        }
    }
    changed(root);
    return {};
}

Result<std::optional<Prepared>> newer(const fs::path& root, const Installed& one) {
    if (one.commit.empty()) {
        auto again = prepare(root, to_wide(one.from));
        if (!again) {
            return again.error();
        }
        return std::optional<Prepared>(std::move(again).value());
    }
    if (one.store) {
        auto listed = from_store(root, one.extension.id, one.trouble.empty() ? one.commit : std::string());
        if (!listed) {
            return listed.error();
        }
        return listed.value().staging.empty() ? std::optional<Prepared>() : std::optional<Prepared>(std::move(listed).value());
    }
    const auto origin = parse_origin(one.from);
    if (!origin) {
        return Error{tf<Text::ext_bad_origin>(to_wide(one.from))};
    }
    const auto commit = commit_of(*origin);
    if (!commit) {
        return commit.error();
    }
    if (commit.value() == one.commit && one.trouble.empty()) {
        return std::optional<Prepared>();
    }
    auto ready = from_github(root, *origin, commit.value());
    if (!ready) {
        return ready.error();
    }
    if (ready.value().extension.id != one.extension.id) {
        return Error{tf<Text::ext_bad_manifest>(kManifestName, L"[extension] id")};
    }
    return std::optional<Prepared>(std::move(ready).value());
}

Result<void> switch_on(const fs::path& root, const std::string& id, bool on) {
    auto one = find(root, id);
    if (!one) {
        return Error{tf<Text::ext_unknown>(to_wide(id))};
    }
    one->on = on;
    if (const auto written = write_note(root, *one); !written) {
        return written.error();
    }
    changed(root);
    return {};
}

Result<void> remove(const fs::path& root, const std::string& id) {
    if (const auto off = switch_on(root, id, false); !off) {
        return off.error();
    }
    undress(id);
    auto staging = new_staging(root);
    if (!staging) {
        return staging.error();
    }
    Prepared bin; // what was moved there goes away with it
    bin.staging = staging.value();
    const fs::path place = root / to_wide(id);
    std::error_code ec;
    if (fs::exists(place, ec)) {
        if (const std::error_code moved = move_folder(place, bin.staging / L"old")) {
            return file_error(place, moved);
        }
    }
    const fs::path note = root / to_wide(id + ".ini");
    fs::remove(note, ec);
    if (ec) {
        return file_error(note, ec);
    }
    return {};
}

void wear(const Extension& extension, const Look& look) {
    if (const auto colours = ui::parse_palette(look.palette)) {
        ui::set_palette(ui::parse_style(look.base), *colours, extension.id + "/" + look.id);
    }
}

std::wstring parts_text(const Extension& extension) {
    std::wstring out;
    const auto add = [&out](std::wstring text) { out += (out.empty() ? L"" : L", ") + std::move(text); };
    if (!extension.looks.empty()) {
        add(tf<Text::ext_looks>(extension.looks.size()));
    }
    if (!extension.menu.empty()) {
        add(tf<Text::ext_menu>(extension.menu.size()));
    }
    if (!extension.widgets.empty()) {
        add(tf<Text::ext_widgets>(extension.widgets.size()));
    }
    return out;
}

std::wstring question(const Prepared& ready) {
    const Extension& one = ready.extension;
    std::wstring out = tf<Text::ext_ask>(one.name, one.release, to_wide(ready.from)) + L"\n";
    if (!one.about.empty()) {
        out += one.about + L"\n";
    }
    return out + parts_text(one) + L"\n\n" + std::wstring(t(one.runs_programs() ? Text::ext_ask_programs : Text::ext_ask_data));
}

} // namespace wincpp::ext
