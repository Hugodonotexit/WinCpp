#include "procrules.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <set>

#include <wincpp/utf16.h>

namespace wincpp::taskmgr {

namespace {

const double kNoNumber = std::numeric_limits<double>::quiet_NaN();

std::optional<double> number(std::string_view field, double low, double high) {
    double value = 0;
    const auto [end, error] = std::from_chars(field.data(), field.data() + field.size(), value);
    if (field.empty() || error != std::errc() || end != field.data() + field.size() || !std::isfinite(value) || value < low || value > high) {
        return std::nullopt;
    }
    return value;
}

std::wstring replace_places(std::wstring text, std::wstring_view first, std::wstring_view second) {
    for (const auto& [mark, value] : {std::pair<std::wstring_view, std::wstring_view>{L"{0}", first}, {L"{1}", second}}) {
        if (const std::size_t at = text.find(mark); at != std::wstring::npos) {
            text.replace(at, mark.size(), value);
        }
    }
    return text;
}

std::optional<Rule> parse_line(std::string_view line) {
    std::string_view fields[7];
    for (std::size_t i = 0; i < 7; ++i) {
        const std::size_t tab = line.find('\t');
        if ((tab == std::string_view::npos) != (i == 6)) {
            return std::nullopt; // exactly seven fields
        }
        fields[i] = line.substr(0, tab);
        line = i == 6 ? std::string_view() : line.substr(tab + 1);
    }
    Rule r;
    if (fields[3] == "lower") {
        r.action = RuleAction::lower;
    } else if (fields[3] == "notify") {
        r.action = RuleAction::notify;
    } else if (fields[3] == "priority") {
        r.action = RuleAction::priority;
    } else {
        return std::nullopt;
    }
    const bool keeps = r.action == RuleAction::priority;
    const auto name = rule_process(to_wide(fields[0]), !keeps);
    const auto cpu = number(fields[1], 0, 100), seconds = number(fields[2], 0, 86400), priority = number(fields[4], 0, 0xFFFF), hits = number(fields[5], 0, 4e9);
    if (!name || !cpu || !seconds || !priority || !hits || (fields[6] != "0" && fields[6] != "1")) {
        return std::nullopt;
    }
    r.process = *name;
    r.cpu = static_cast<float>(*cpu);
    r.seconds = static_cast<std::uint32_t>(*seconds);
    r.priority = static_cast<std::uint32_t>(*priority);
    r.hits = static_cast<std::uint32_t>(*hits);
    r.enabled = fields[6] == "1";
    if (keeps ? !is_rule_priority(r.priority) : (r.cpu < 1 || r.seconds < 1)) {
        return std::nullopt; // a limit of nothing would act on everything at once
    }
    return r;
}

} // namespace

bool is_rule_priority(std::uint32_t priority_class) noexcept {
    return std::find(std::begin(kPriorityClasses), std::end(kPriorityClasses), priority_class) != std::end(kPriorityClasses);
}

bool rule_matches(const Rule& rule, std::wstring_view process_name) {
    return rule.enabled && (rule.process == L"*" || rule.process == lower(process_name));
}

std::optional<std::wstring> rule_process(std::wstring_view typed, bool wildcard) {
    const auto first = typed.find_first_not_of(L" \t");
    if (first == std::wstring_view::npos) {
        return std::nullopt;
    }
    typed = typed.substr(first, typed.find_last_not_of(L" \t") - first + 1);
    if (typed == L"*") {
        return wildcard ? std::optional<std::wstring>(L"*") : std::nullopt;
    }
    if (typed.size() > 120) {
        return std::nullopt;
    }
    for (const wchar_t c : typed) {
        if (c < L' ' || c == 0x7F || std::wstring_view(L"\\/:*?\"<>|").find(c) != std::wstring_view::npos) {
            return std::nullopt;
        }
    }
    return lower(typed);
}

std::optional<std::pair<float, std::uint32_t>> parse_limit(std::wstring_view typed) {
    std::uint32_t values[2] = {};
    std::size_t count = 0;
    for (std::size_t i = 0; i < typed.size();) {
        if (typed[i] == L' ' || typed[i] == L'\t' || typed[i] == L'%' || typed[i] == L',' || typed[i] == L';') {
            ++i;
            continue;
        }
        if (typed[i] < L'0' || typed[i] > L'9' || count == 2) {
            return std::nullopt;
        }
        std::uint32_t value = 0;
        for (; i < typed.size() && typed[i] >= L'0' && typed[i] <= L'9'; ++i) {
            if (value > 100000) {
                return std::nullopt;
            }
            value = value * 10 + static_cast<std::uint32_t>(typed[i] - L'0');
        }
        values[count++] = value;
    }
    if (count != 2 || values[0] < 1 || values[0] > 100 || values[1] < 1 || values[1] > 86400) {
        return std::nullopt;
    }
    return std::pair(static_cast<float>(values[0]), values[1]);
}

bool keep_priority(std::vector<Rule>& rules, std::wstring_view process_name, std::uint32_t priority_class) {
    const auto name = rule_process(process_name, false);
    if (!name || !is_rule_priority(priority_class) || is_critical(*name, 1)) {
        return false;
    }
    for (Rule& r : rules) {
        if (r.action == RuleAction::priority && r.process == *name) {
            r.priority = priority_class;
            r.enabled = true;
            r.hits = 0;
            return true;
        }
    }
    if (rules.size() >= kMaxRules) {
        return false;
    }
    Rule r;
    r.process = *name;
    r.action = RuleAction::priority;
    r.priority = priority_class;
    rules.push_back(std::move(r));
    return true;
}

std::string write_rules(std::span<const Rule> rules) {
    std::string out(kRulesHeader);
    for (const Rule& r : rules) {
        const char* action = r.action == RuleAction::lower ? "lower" : r.action == RuleAction::notify ? "notify" : "priority";
        out += to_utf8(r.process) + '\t' + std::to_string(static_cast<int>(std::lround(std::clamp(r.cpu, 0.0F, 100.0F)))) + '\t' + std::to_string(r.seconds) + '\t' + action +
               '\t' + std::to_string(r.priority) + '\t' + std::to_string(r.hits) + '\t' + (r.enabled ? '1' : '0') + '\n';
    }
    return out;
}

std::optional<std::vector<Rule>> read_rules(std::string_view bytes) {
    std::vector<Rule> out;
    if (bytes.empty()) {
        return out;
    }
    if (!bytes.starts_with(kRulesHeader)) {
        return std::nullopt;
    }
    bytes.remove_prefix(kRulesHeader.size());
    while (!bytes.empty() && out.size() < kMaxRules) {
        const std::size_t end = bytes.find('\n');
        if (end == std::string_view::npos) {
            break; // a line cut off while it was written
        }
        if (auto rule = parse_line(bytes.substr(0, end))) {
            out.push_back(std::move(*rule));
        }
        bytes.remove_prefix(end + 1);
    }
    return out;
}

std::vector<Deed> RuleEngine::step(std::span<const Rule> rules, std::span<const Proc> procs) {
    std::vector<Deed> deeds;
    std::set<std::pair<std::size_t, std::uint32_t>> still; // the counts that go on
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const Rule& rule = rules[i];
        if (!rule.enabled) {
            continue;
        }
        for (const Proc& p : procs) {
            if (!rule_matches(rule, p.name) || is_critical(p.name, p.pid)) {
                continue;
            }
            if (rule.action == RuleAction::priority) {
                if (is_rule_priority(rule.priority)) {
                    deeds.push_back({Deed::Kind::keep, i, p.pid, p.name, rule.priority});
                }
                continue;
            }
            if (rule.action == RuleAction::lower &&
                std::any_of(rules.begin(), rules.end(), [&](const Rule& other) { return other.action == RuleAction::priority && rule_matches(other, p.name); })) {
                continue; // the priority the user asked to keep wins
            }
            if (rule.seconds == 0 || !(rule.cpu >= 1) || !(p.cpu > rule.cpu)) {
                continue; // below the limit: its count is dropped
            }
            const auto key = std::pair(i, p.pid);
            std::uint32_t& seconds = above_[key];
            if (++seconds >= rule.seconds) {
                seconds = 0; // and counts anew: the next deed comes after as long again
                deeds.push_back({rule.action == RuleAction::lower ? Deed::Kind::lower : Deed::Kind::notify, i, p.pid, p.name,
                    rule.action == RuleAction::lower ? kBelowNormal : 0U});
            }
            still.insert(key);
        }
    }
    std::erase_if(above_, [&](const auto& entry) { return !still.contains(entry.first); });
    return deeds;
}

std::vector<Row> rule_rows(std::span<const Rule> rules, const RuleWords& words) {
    std::vector<Row> rows;
    rows.reserve(rules.size());
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const Rule& r = rules[i];
        Row row;
        row.key = std::to_wstring(i);
        std::wstring action;
        std::wstring limit;
        if (r.action == RuleAction::priority) {
            const auto found = std::find(std::begin(kPriorityClasses), std::end(kPriorityClasses), r.priority);
            action = replace_places(words.keep, found == std::end(kPriorityClasses) ? std::wstring() : words.priorities[found - std::begin(kPriorityClasses)], L"");
        } else {
            limit = replace_places(words.limit, std::to_wstring(static_cast<int>(std::lround(r.cpu))), std::to_wstring(r.seconds));
            action = r.action == RuleAction::lower ? words.lower : words.notify;
        }
        if (!r.enabled) {
            action += L" (" + words.off + L")";
        }
        row.cells = {r.process == L"*" ? words.every : r.process, std::move(limit), std::move(action), std::to_wstring(r.hits)};
        row.sort = {kNoNumber, kNoNumber, kNoNumber, static_cast<double>(r.hits)};
        rows.push_back(std::move(row));
    }
    return rows;
}

} // namespace wincpp::taskmgr
