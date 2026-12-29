// The one settings file (%APPDATA%\WinCpp\config.ini), shared by every program:
//   version=1
//   [general]
//   language=ru
// A file with another version is refused, never guessed at. Keys a program does not know are kept when it saves.
// shortcut: comments in the file are dropped on save.
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp {

inline constexpr int kConfigVersion = 1;

class Config {
public:
    /// `where` names the file in error messages.
    static Result<Config> parse(std::string_view text, std::wstring_view where);
    std::string serialize() const;

    std::optional<std::string> get(std::string_view section, std::string_view key) const;
    void set(std::string_view section, std::string_view key, std::string_view value);
    /// The sections that hold a key, in the order of the file.
    std::vector<std::string> sections() const;

private:
    struct Item {
        std::string section, key, value;
    };
    std::vector<Item> items_;
};

/// A missing file is an empty config.
Result<Config> load_config(const std::filesystem::path& path);
Result<void> save_config(const std::filesystem::path& path, const Config& config);

/// Reads the settings file and switches the texts to its [general] language. Without one the Windows language stays.
void apply_configured_language();

} // namespace wincpp
