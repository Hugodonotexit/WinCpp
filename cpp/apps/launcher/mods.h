// A mod: one Lua file that adds commands, search rows, shortcuts and timers to the search card.
//
// What a mod can reach is what is registered here and nothing else. Its Lua has the base, string, table, math and
// utf8 libraries, without load, dofile, loadfile and string.dump; there is no io, os, package, debug or coroutine
// library, and compiled chunks are refused. Each mod has a state of its own with a memory limit, and every call
// into it has a time limit. Everything that touches the outside goes through Host.
#pragma once
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "modcore.h"

namespace wincpp::launcher::mods {

inline constexpr std::size_t kMaxSource = 256U << 10, kMaxMemory = 32U << 20;
inline constexpr std::size_t kMaxCommands = 50, kMaxSearches = 4, kMaxHotkeys = 20, kMaxTimers = 20, kMaxRows = 5;
inline constexpr std::chrono::milliseconds kCallTime{2000}, kSearchTime{250};

/// A row a mod puts into the card.
struct Row {
    enum class Action { none, copy, open, command };
    std::string title, subtitle;
    Action action = Action::none;
    std::string value;       // what to copy or open
    std::size_t command = 0; // which command to run
    bool operator==(const Row&) const = default;
};

/// What a mod reaches outside itself. The tests give their own.
struct Host {
    std::function<void(const std::string& title, const std::string& text)> say;
    std::function<bool(const std::string& target)> open; // only called for what open_kind() lets through
    std::function<std::optional<std::string>()> clipboard;
    std::function<void(const std::string& text)> copy;
    std::function<void(const std::string& line)> log;
    std::function<void(const std::string& bytes)> save_store; // the mod's memory, whole, after each save()
};

class Mod {
  public:
    /// Runs the file's top level, which registers its blocks. Nothing, with the reason in `error`, for a file that
    /// asks for an unknown permission, does not compile, or fails while it registers.
    static std::unique_ptr<Mod> load(std::string_view source, Host host, Store stored, std::map<std::string, std::string> settings, std::string& error);
    ~Mod();
    Mod(const Mod&) = delete;
    Mod& operator=(const Mod&) = delete;

    const Head& head() const noexcept;
    const std::vector<std::string>& commands() const noexcept;
    const std::vector<Hotkey>& hotkeys() const noexcept;
    const std::vector<double>& timers() const noexcept; // seconds between runs

    /// The commands whose name holds every typed word, then what the search blocks return for the text.
    std::vector<Row> rows(std::string_view typed);
    void run_command(std::size_t i);
    void run_hotkey(std::size_t i);
    void run_timer(std::size_t i);

    struct Impl;
    Mod(); // use load()

  private:
    std::unique_ptr<Impl> impl_;
};

} // namespace wincpp::launcher::mods
