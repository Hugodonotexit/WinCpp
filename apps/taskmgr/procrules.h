// Rules: what the task manager does by itself to a program that hogs the processor, or to keep a program at a
// priority. This file decides; the window acts. Nothing here touches a process.
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "procs.h"

namespace wincpp::taskmgr {

enum class RuleAction {
    lower,    // above the limit for long enough: priority to "below normal"
    notify,   // above the limit for long enough: tell the user
    priority, // whenever it runs: keep it at `priority`
};

/// The five priority classes a rule may keep, as Windows numbers them (IDLE_PRIORITY_CLASS ... HIGH_PRIORITY_CLASS).
/// Realtime is left out on purpose: a program kept there can freeze the machine.
inline constexpr std::uint32_t kPriorityClasses[] = {0x40, 0x4000, 0x20, 0x8000, 0x80};
inline constexpr std::uint32_t kBelowNormal = 0x4000;
bool is_rule_priority(std::uint32_t priority_class) noexcept;

struct Rule {
    std::wstring process; // an exe name in lower case, or "*" for every program
    float cpu = 0;        // the limit, percent of all cores (lower, notify)
    std::uint32_t seconds = 0; // how long above the limit (lower, notify)
    RuleAction action = RuleAction::notify;
    std::uint32_t priority = 0; // priority: the class to keep
    std::uint32_t hits = 0;     // how often it has acted
    bool enabled = true;
    bool operator==(const Rule&) const = default;
};

/// Whether the rule is about this process name.
bool rule_matches(const Rule& rule, std::wstring_view process_name);
/// A name a rule can hold: an exe name without path characters or control characters, or "*". Lowered and
/// trimmed; nothing when it cannot be used. "*" is only for rules with a limit (`wildcard`).
std::optional<std::wstring> rule_process(std::wstring_view typed, bool wildcard);
/// "25 60" (percent, seconds) as the user types a limit: 1..100 percent, 1..86400 seconds.
std::optional<std::pair<float, std::uint32_t>> parse_limit(std::wstring_view typed);

/// One "keep this priority" rule per program: a second one for the same name replaces the class.
/// False when the name or the class cannot be used.
bool keep_priority(std::vector<Rule>& rules, std::wstring_view process_name, std::uint32_t priority_class);

// ---- the rules file: a header line with the format's version, then a rule a line, fields split by tabs ----

inline constexpr std::string_view kRulesHeader = "wincpp-taskmgr-rules 1\n";
inline constexpr std::size_t kMaxRules = 200;

std::string write_rules(std::span<const Rule> rules);
/// Lines that do not parse are skipped. No value when the file is of a version this program does not know.
std::optional<std::vector<Rule>> read_rules(std::string_view bytes);

// ---- deciding ----

/// Something the window is to do now.
struct Deed {
    enum class Kind { lower, notify, keep } kind = Kind::notify;
    std::size_t rule = 0; // index into the rules
    std::uint32_t pid = 0;
    std::wstring name;
    std::uint32_t priority = 0; // lower, keep: the class to set
    bool operator==(const Deed&) const = default;
};

/// Remembers how long each process has been above each rule's limit.
class RuleEngine {
public:
    /// Call once a second with the processes of that second. Processes Windows needs are never in the answer.
    /// A program with a "keep priority" rule is left alone by "lower" rules.
    std::vector<Deed> step(std::span<const Rule> rules, std::span<const Proc> procs);
    /// After the rules were edited: the counts belong to the old list.
    void reset() noexcept { above_.clear(); }

private:
    std::map<std::pair<std::size_t, std::uint32_t>, std::uint32_t> above_; // (rule, pid) -> seconds
};

/// Rules: one row per rule. `words` are, in this order: "CPU above {0}% for {1} s" with the two places, lower
/// priority, notify, keep priority "{0}", every program, off.
struct RuleWords {
    std::wstring limit, lower, notify, keep, every, off;
    std::wstring priorities[5]; // the names of kPriorityClasses
};
std::vector<Row> rule_rows(std::span<const Rule> rules, const RuleWords& words);

} // namespace wincpp::taskmgr
