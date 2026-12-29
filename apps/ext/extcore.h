// Extensions: what other people add to WinCpp. One is a folder with wincpp-extension.txt in it, usually a GitHub
// repository, and adds looks, commands of the file manager's right-click menu and texts on the taskbar:
//
//   version=1
//   [extension]
//   id=image-tools            its folder's name: a-z, 0-9 and -
//   name=Image tools
//   release=1.2.0
//   [menu.half]
//   name=Make half as big
//   run=tools\half.exe --by 2
//   files=.png .jpg
//
// Its programs run as programs of their own with the user's rights; none of its code is loaded into ours. The whole
// format is in docs/extensions.md.
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp::ext {

inline constexpr const wchar_t* kManifestName = L"wincpp-extension.txt";
inline constexpr std::size_t kMaxManifest = 64U << 10, kMaxParts = 32;

/// A program of the extension: a path inside its folder, .exe or .ps1, and what stands after it.
struct Command {
    std::wstring file, arguments;
    bool operator==(const Command&) const = default;
};

struct Look {
    std::string id;
    std::wstring name;
    std::string base, palette; // a style's name (ui::style_name), and the text of ui::parse_palette
};
struct MenuCommand {
    std::string id;
    std::wstring name;
    Command run;
    std::vector<std::wstring> kinds; // in lower case: ".png", "folder", or "*" for every file
};
struct Widget {
    std::string id;
    std::wstring name;
    Command run;
    std::optional<Command> click;
    unsigned every = 0; // seconds between two runs; 0: the program stays and writes a line whenever there is news
    bool operator==(const Widget&) const = default;
};

struct Extension {
    std::string id;
    std::wstring name, release, about, author;
    std::string needs; // the oldest WinCpp it works with, "0.3.0"; empty: any
    std::vector<Look> looks;
    std::vector<MenuCommand> menu;
    std::vector<Widget> widgets;
    std::string package_url, package_sha; // a ZIP in the repository's releases that holds the files instead
    bool runs_programs() const noexcept { return !menu.empty() || !widgets.empty(); }
};

/// The manifest. `where` names it in the message, which says the section and the key that are wrong. What a newer
/// WinCpp may add, sections and keys not known here, is passed over.
Result<Extension> parse(std::string_view text, std::wstring_view where);
/// A name for a folder and a section: 2 to 40 of a-z, 0-9 and -, a letter first, and no device name of Windows.
bool good_id(std::string_view id) noexcept;
/// "tools\half.exe --by 2". Nothing for a path that could leave the extension's folder, and for other kinds of file.
std::optional<Command> parse_command(std::string_view text);
/// Whether a command is for this file or folder.
bool is_for(const MenuCommand& command, std::wstring_view name, bool folder);
/// What a widget shows of a line its program wrote: one line without control characters, at most 32 characters.
std::wstring widget_line(std::string_view utf8);

/// Where an extension comes from: a repository on GitHub and, when one was named, a tag, a branch or a commit of it.
struct Origin {
    std::string owner, repository, ref;
    bool operator==(const Origin&) const = default;
};
/// "owner/name", "owner/name@v1.2" or an address on github.com.
std::optional<Origin> parse_origin(std::string_view typed);
std::string origin_text(const Origin& origin);
/// Forty hex digits, as git names a commit.
bool is_commit(std::string_view text) noexcept;
/// The store on the web: a list of names, each with a repository and the one commit of it that was looked at. It holds no
/// files. What it is asked for an id answers like our settings file, without `repository` when it does not know the id.
inline constexpr const wchar_t* kStorePage = L"https://wincpp.zetalon.com/extensions/";
inline constexpr const wchar_t* kStoreGet = L"https://wincpp.zetalon.com/extensions/get/";
struct Listing {
    Origin origin; // without a ref
    std::string commit;
};
/// The store's answer about `id`: nothing for an extension it does not have.
Result<std::optional<Listing>> parse_listing(std::string_view text, std::string_view id, std::wstring_view where);
/// The id in the arguments a link of the store starts Settings with: --link "wincpp:extension/<id>". Any page on the
/// web can make such a link, so it says no more than which extension of the store to ask about.
std::optional<std::string> parse_link(std::wstring_view arguments);
/// The package must lie in a release of the repository the manifest came from.
bool package_belongs(std::string_view url, const Origin& origin) noexcept;

// ---- what is installed ----

struct Installed {
    Extension extension;
    std::filesystem::path folder;
    std::string from, commit; // origin_text, or the folder it was copied from and no commit
    bool on = true, store = false; // store: newer versions are the ones the store lists
    std::wstring trouble;     // why it cannot be used; `extension` then holds its id alone
};
/// %LOCALAPPDATA%\WinCpp\extensions. Each extension has its folder there, and beside it <id>.ini, our note of where
/// it came from and whether it is on.
std::filesystem::path root();
/// By name.
std::vector<Installed> installed(const std::filesystem::path& root);
/// The ones to use: on and without trouble. None in a process with administrator rights: anyone may write into that folder.
std::vector<Installed> in_use();
Result<void> write_note(const std::filesystem::path& root, const Installed& one);

/// The command line that starts a program of the extension, `last` as its last arguments. PowerShell runs a .ps1.
std::wstring command_line(const std::filesystem::path& folder, const Command& command, const std::vector<std::wstring>& last = {});

} // namespace wincpp::ext
