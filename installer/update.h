// Updates: a release carries manifest.txt and manifest.sig, the hex ed25519 signature of the manifest's exact bytes,
// made by the owner with wincpp-sign. This program holds only the public key, so a swapped release file fails the
// signature and nothing is installed. Only files that are already installed are replaced.
//
//   wincpp-manifest 1
//   version v0.5.4
//   <sha256 hex> <file name>      one line per released exe
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <wincpp/result.h>

namespace wincpp::update {

inline constexpr std::string_view kManifestHead = "wincpp-manifest 1";
inline constexpr std::size_t kMaxManifest = 64U << 10, kMaxFile = 256U << 20;

struct Manifest {
    std::string version;                                    // "v0.5.4"
    std::vector<std::pair<std::string, std::string>> files; // sha256 hex in lower case, file name
    bool operator==(const Manifest&) const = default;
};

std::string hex(std::span<const std::uint8_t> bytes);
std::optional<std::vector<std::uint8_t>> unhex(std::string_view text);
std::string sha256_hex(std::string_view bytes);

/// "v0.5.4" as {0, 5, 4}; vectors compare the way versions do.
std::optional<std::vector<std::uint64_t>> parse_version(std::string_view text);

enum class Action { rollback, up_to_date, proceed };
/// `recorded` is version.txt, written only after every file of a release was replaced; `own` is the version of the
/// running installer. A manifest older than either is a rollback and is refused: an attacker who replays an old,
/// validly signed release must not bring back its bugs. "Up to date" trusts `recorded` when there is one, so an
/// update that stopped half way is taken up again.
Action version_action(std::span<const std::uint64_t> offered, const std::optional<std::vector<std::uint64_t>>& recorded, const std::optional<std::vector<std::uint64_t>>& own);

/// A name ends up in a path and in an address: plain .exe file names only.
bool safe_name(std::string_view name);
/// Whether `signature_hex` is the key's ed25519 signature of exactly these bytes. For every list the owner signs.
bool signed_by(std::string_view text, std::string_view signature_hex, std::string_view key_hex);
/// The contents alone, for the fuzzer and for verify: never call it on bytes whose signature was not checked.
Result<Manifest> parse_manifest(std::string_view text);
/// The signature first, then the contents: nothing of an unsigned file is looked at.
Result<Manifest> verify(std::string_view text, std::string_view signature_hex, std::string_view key_hex);

/// Replaces every target with `fresh`, all or none. A running exe cannot be written over but can be renamed: the old
/// one becomes "<name>.old" and the new one is staged as "<name>.new" and moved in with one rename, so a power cut
/// never leaves half an exe.
Result<void> swap_all(const std::filesystem::path& fresh, std::span<const std::filesystem::path> targets);
/// Deletes what earlier updates left behind in `folder`: "*.old" files that are no longer running, and "*.new".
void sweep(const std::filesystem::path& folder);

// ---- for wincpp-sign, the owner's tool ----
struct KeyPair {
    std::string secret_hex, public_hex;
};
KeyPair make_key();
/// The hex signature of `text`'s exact bytes.
Result<std::string> sign(std::string_view text, std::string_view secret_hex);
/// The manifest of a release folder: every .exe in it with its hash.
Result<std::string> make_manifest(const std::filesystem::path& folder, std::string_view version);

// ---- the update itself ----
struct Source {
    std::wstring base_url; // "https://.../releases/latest/download"
    std::string key_hex;
};
/// What this build was given (WINCPP_UPDATE_URL, WINCPP_UPDATE_KEY). Both empty: this build does not update itself.
Source built_in();
std::string own_version();
/// The whole file at an https address, at most `max` bytes.
/// `accept`: the kind of answer to ask for, where an address has more than one.
Result<std::string> fetch(const std::wstring& url, std::size_t max, const wchar_t* accept = nullptr);

struct Outcome {
    std::string version;
    std::vector<std::wstring> changed; // the files replaced, or with `check_only` the ones that would be
    bool up_to_date = false;
};
/// The bytes of a file that was downloaded before, when their hash still is `sha`.
std::optional<std::string> kept_file(const std::filesystem::path& path, std::string_view sha);
/// Deletes the folders in `cache` that are named after another version than `version`.
void drop_other_versions(const std::filesystem::path& cache, std::string_view version);
/// Downloads what `run` would replace into `cache`\<version> and installs nothing: needs no administrator rights.
/// `on_found` is called before the first download when there is a newer version.
Result<Outcome> download(const Source& source, const std::filesystem::path& install_dir, const std::filesystem::path& cache, const std::function<void(const Outcome&)>& on_found);
/// `kept`: a folder of `download`; what is missing or changed in it is downloaded again.
Result<Outcome> run(const Source& source, const std::filesystem::path& install_dir, bool check_only, const std::filesystem::path& kept = {});

} // namespace wincpp::update
