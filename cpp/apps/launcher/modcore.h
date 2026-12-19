// Mods without Lua and without Windows: a mod file's head, the shortcut it may ask for, what open() may open, and
// the mod's own memory as it lies on disk.
#pragma once
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace wincpp::launcher::mods {

/// The comment lines a mod file starts with: "-- name: Copy date".
struct Head {
    std::string name, author, description;
    std::vector<std::string> permissions; // lower case
    bool operator==(const Head&) const = default;
};
Head parse_head(std::string_view source);

/// What a mod may be allowed beyond the harmless functions.
inline constexpr std::string_view kClipboard = "clipboard";
/// The permissions of `head` this version does not know. A mod that asks for one is not loaded: it was written for
/// a version that can do more, and half of it would fail later.
std::vector<std::string> unknown_permissions(const Head& head);
bool allowed(const Head& head, std::string_view permission);

/// A global shortcut: Win32 modifier bits (MOD_ALT 1, MOD_CONTROL 2, MOD_SHIFT 4, MOD_WIN 8) and a virtual key.
struct Hotkey {
    unsigned modifiers = 0, key = 0;
    bool operator==(const Hotkey&) const = default;
};
/// "Win+Shift+D", "Ctrl+Alt+F5". Nothing without a modifier other than Shift (a mod must not take plain letters
/// away from typing), for an unknown key, and for the shortcuts Windows and the search card need themselves.
std::optional<Hotkey> parse_hotkey(std::string_view text);

enum class OpenAs { refused, address, path };
/// What open() does with a target: a web page (http, https), a Settings page (ms-settings:) and a shell folder
/// (shell:) are addresses; a full path on a drive is a path when it names a document, picture, sound or film by
/// its extension, or has none (a folder). Never a program, a script or a shortcut, and no other address kind.
OpenAs open_kind(std::string_view target);

/// A value a mod keeps between starts.
using Value = std::variant<bool, double, std::string>;
using Store = std::map<std::string, Value>;
inline constexpr std::string_view kStoreHead = "wincpp-mod-store 1";
inline constexpr std::size_t kMaxStoreBytes = 1U << 20, kMaxKey = 100;
std::string format_store(const Store& store);
/// Nothing for a file of another version or a damaged one.
std::optional<Store> parse_store(std::string_view text);
/// A mod's settings file, which the user edits: "key = value" lines, '#' starts a comment.
std::map<std::string, std::string> parse_settings(std::string_view text);

/// A list of mod files with the SHA-256 of each, as it lies on disk: the head line, then "<64 hex> <file name>" lines.
/// Two lists have this shape: the one the owner signs after reading each mod, and the user's own "I allow this file".
using Listed = std::map<std::string, std::string>; // file name → sha256 in lower case
inline constexpr std::string_view kReviewedHead = "wincpp-mods 1", kAllowedHead = "wincpp-mods-allowed 1";
/// Nothing for another head (another version, another list) or a malformed line: half a list is no list.
std::optional<Listed> parse_listed(std::string_view text, std::string_view head);
std::string format_listed(const Listed& list, std::string_view head);

enum class Review { reviewed, changed, unreviewed };
/// `reviewed`: the list names this file with this hash. `changed`: it names the file with another hash, so this is
/// not the text that was read. `unreviewed`: the list does not know it.
Review review_of(const Listed& reviewed, std::string_view file_name, std::string_view sha) noexcept;
/// A mod that asks for nothing beyond the harmless functions always runs. One that asks for a permission runs when
/// the owner reviewed exactly this file, or the user allowed exactly this file: a later edit asks again.
bool may_run(const Head& head, Review review, bool allowed_by_user) noexcept;

/// A file name is a mod's name when it ends in ".lua" and the rest is letters, digits, '-', '_', '.' or spaces.
std::optional<std::string> mod_name(std::string_view file_name);

} // namespace wincpp::launcher::mods
