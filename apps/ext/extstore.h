// Getting extensions: from GitHub, always one exact commit of a repository, which the store may have named, or from a
// folder of the PC for people who write one. Nothing here asks questions; the caller shows what `prepare` found before it calls `install`.
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "extcore.h"

namespace wincpp::ext {

/// An extension that was fetched and checked, waiting to be installed. Its folder goes away with this object.
class Prepared {
public:
    Prepared() = default;
    Prepared(Prepared&& other) noexcept;
    Prepared& operator=(Prepared&& other) noexcept;
    ~Prepared();

    Extension extension;
    std::string from, commit;
    bool store = false; // the store named the repository and the commit
    std::filesystem::path staging, folder; // a folder of its own under the extensions, and the files inside it
};

/// `typed`: an extension's id in the store, what parse_origin reads, or a folder with a manifest.
Result<Prepared> prepare(const std::filesystem::path& root, std::wstring_view typed);
/// Puts it in place, over an older one from the same origin. A widget that runs is told to end first.
Result<void> install(const std::filesystem::path& root, Prepared& ready);
/// The newer one there is of an installed extension, or nothing when it is the newest. An extension from a folder is
/// copied from there again.
Result<std::optional<Prepared>> newer(const std::filesystem::path& root, const Installed& one);

Result<void> switch_on(const std::filesystem::path& root, const std::string& id, bool on);
Result<void> remove(const std::filesystem::path& root, const std::string& id);

/// Dresses every WinCpp window in one of its looks.
void wear(const Extension& extension, const Look& look);

/// The question to ask before installing: what it is, where from, and whether it runs programs.
std::wstring question(const Prepared& ready);
/// What it adds, in a few words: "2 looks, 1 menu command".
std::wstring parts_text(const Extension& extension);

} // namespace wincpp::ext
