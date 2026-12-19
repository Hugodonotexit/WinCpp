#include <catch2/catch_test_macros.hpp>

#include "procrules.h"

using namespace wincpp::taskmgr;

namespace {

Proc proc(std::uint32_t pid, const wchar_t* name, float cpu) {
    Proc p;
    p.pid = pid;
    p.name = name;
    p.cpu = cpu;
    return p;
}

Rule limit_rule(const wchar_t* name, float cpu, std::uint32_t seconds, RuleAction action) {
    Rule r;
    r.process = name;
    r.cpu = cpu;
    r.seconds = seconds;
    r.action = action;
    return r;
}

} // namespace

TEST_CASE("a rule takes only a plain program name", "[taskmgr]") {
    CHECK(rule_process(L"  Chrome.EXE ", true) == L"chrome.exe");
    CHECK(rule_process(L"*", true) == L"*");
    CHECK_FALSE(rule_process(L"*", false)); // every program cannot be kept at a priority
    CHECK_FALSE(rule_process(L"", true));
    CHECK_FALSE(rule_process(L"   ", true));
    CHECK_FALSE(rule_process(L"C:\\x\\a.exe", true));
    CHECK_FALSE(rule_process(L"a*.exe", true));
    CHECK_FALSE(rule_process(L"a\tb", true));
    CHECK_FALSE(rule_process(std::wstring(300, L'a'), true));
}

TEST_CASE("a limit is a percent and a number of seconds", "[taskmgr]") {
    CHECK(parse_limit(L"25 60") == std::pair(25.0F, 60U));
    CHECK(parse_limit(L" 25%, 60 ") == std::pair(25.0F, 60U));
    CHECK(parse_limit(L"100 86400") == std::pair(100.0F, 86400U));
    CHECK_FALSE(parse_limit(L"25"));
    CHECK_FALSE(parse_limit(L"25 60 3"));
    CHECK_FALSE(parse_limit(L"0 60"));
    CHECK_FALSE(parse_limit(L"101 60"));
    CHECK_FALSE(parse_limit(L"25 0"));
    CHECK_FALSE(parse_limit(L"25 86401"));
    CHECK_FALSE(parse_limit(L"25 99999999999999999999"));
    CHECK_FALSE(parse_limit(L"a b"));
    CHECK_FALSE(parse_limit(L"-5 60"));
    CHECK_FALSE(parse_limit(L""));
}

TEST_CASE("one keep-priority rule per program", "[taskmgr]") {
    std::vector<Rule> rules;
    CHECK(keep_priority(rules, L"Game.exe", 0x80));
    REQUIRE(rules.size() == 1);
    CHECK(rules[0].process == L"game.exe");
    CHECK(rules[0].action == RuleAction::priority);
    rules[0].hits = 7;
    rules[0].enabled = false;
    CHECK(keep_priority(rules, L"GAME.EXE", 0x4000)); // the same program: the class changes
    REQUIRE(rules.size() == 1);
    CHECK(rules[0].priority == 0x4000);
    CHECK(rules[0].enabled);
    CHECK(rules[0].hits == 0);
    CHECK_FALSE(keep_priority(rules, L"game.exe", 0x100)); // realtime is not offered
    CHECK_FALSE(keep_priority(rules, L"game.exe", 0));
    CHECK_FALSE(keep_priority(rules, L"*", 0x80));
    CHECK_FALSE(keep_priority(rules, L"csrss.exe", 0x80)); // Windows needs it as it is
    CHECK(rules.size() == 1);
}

TEST_CASE("the rules file reads back what was written", "[taskmgr]") {
    std::vector<Rule> rules = {limit_rule(L"chrome.exe", 25, 60, RuleAction::lower), limit_rule(L"*", 50, 10, RuleAction::notify)};
    rules[1].hits = 3;
    rules[1].enabled = false;
    REQUIRE(keep_priority(rules, L"\x0438\x0433\x0440\x0430.exe", 0x80));
    const std::string file = write_rules(rules);
    CHECK(file.starts_with(kRulesHeader));
    const auto back = read_rules(file);
    REQUIRE(back);
    CHECK(*back == rules);
}

TEST_CASE("a damaged or foreign rules file does no harm", "[taskmgr]") {
    CHECK(read_rules("")->empty());
    CHECK_FALSE(read_rules("wincpp-taskmgr-rules 2\n"));
    CHECK_FALSE(read_rules("rule=chrome|25|60|lower|3\n"));

    std::string file(kRulesHeader);
    file += "good.exe\t25\t60\tlower\t0\t2\t1\n";
    file += "bad.exe\t25\t60\tkill\t0\t0\t1\n";          // no such action
    file += "bad.exe\t0\t60\tlower\t0\t0\t1\n";           // a limit of nothing
    file += "bad.exe\t25\t0\tnotify\t0\t0\t1\n";          // no time
    file += "bad.exe\t250\t60\tlower\t0\t0\t1\n";
    file += "bad.exe\t0\t0\tpriority\t256\t0\t1\n";       // realtime
    file += "*\t0\t0\tpriority\t128\t0\t1\n";             // every program at one priority
    file += "..\\bad.exe\t25\t60\tlower\t0\t0\t1\n";
    file += "bad.exe\t25\t60\tlower\t0\t0\tyes\n";
    file += "bad.exe\t25\t60\tlower\t0\t0\n";             // a field short
    file += "keep.exe\t0\t0\tpriority\t16384\t5\t0\n";
    file += "cut.exe\t25\t60\tlower\t0\t0\t1";            // the write was interrupted
    const auto rules = read_rules(file);
    REQUIRE(rules);
    REQUIRE(rules->size() == 2);
    CHECK((*rules)[0].process == L"good.exe");
    CHECK((*rules)[0].hits == 2);
    CHECK((*rules)[1].process == L"keep.exe");
    CHECK((*rules)[1].priority == 0x4000);
    CHECK_FALSE((*rules)[1].enabled);

    // never more rules than the limit, however long the file
    std::string many(kRulesHeader);
    for (int i = 0; i < 500; ++i) {
        many += "p" + std::to_string(i) + ".exe\t25\t60\tlower\t0\t0\t1\n";
    }
    CHECK(read_rules(many)->size() == kMaxRules);
}

TEST_CASE("a rule acts after its time above the limit, and again after as long", "[taskmgr]") {
    const std::vector<Rule> rules = {limit_rule(L"busy.exe", 25, 3, RuleAction::lower)};
    RuleEngine engine;
    const std::vector<Proc> hot = {proc(10, L"Busy.exe", 40), proc(11, L"other.exe", 90)};
    const std::vector<Proc> cool = {proc(10, L"Busy.exe", 25), proc(11, L"other.exe", 90)}; // at the limit is not above it
    CHECK(engine.step(rules, hot).empty());
    CHECK(engine.step(rules, hot).empty());
    const auto deeds = engine.step(rules, hot);
    REQUIRE(deeds.size() == 1);
    CHECK(deeds[0] == Deed{Deed::Kind::lower, 0, 10, L"Busy.exe", kBelowNormal});
    CHECK(engine.step(rules, hot).empty()); // counts anew
    CHECK(engine.step(rules, hot).empty());
    CHECK(engine.step(rules, hot).size() == 1);

    // a second below the limit starts the count again
    CHECK(engine.step(rules, hot).empty());
    CHECK(engine.step(rules, hot).empty());
    CHECK(engine.step(rules, cool).empty());
    CHECK(engine.step(rules, hot).empty());
    CHECK(engine.step(rules, hot).empty());
    CHECK(engine.step(rules, hot).size() == 1);
}

TEST_CASE("rules leave alone what they must", "[taskmgr]") {
    std::vector<Rule> rules = {limit_rule(L"*", 10, 1, RuleAction::lower), limit_rule(L"*", 10, 1, RuleAction::notify)};
    REQUIRE(keep_priority(rules, L"game.exe", 0x80));
    RuleEngine engine;
    const std::vector<Proc> procs = {proc(4, L"System", 50), proc(700, L"csrss.exe", 50), proc(800, L"lsass.exe", 50), proc(20, L"game.exe", 50), proc(21, L"tool.exe", 50),
        proc(22, L"idle.exe", 1)};
    const auto deeds = engine.step(rules, procs);
    // tool.exe: lowered and told about; game.exe: told about and kept, but not lowered; nothing for Windows' own
    REQUIRE(deeds.size() == 4);
    CHECK(deeds[0] == Deed{Deed::Kind::lower, 0, 21, L"tool.exe", kBelowNormal});
    CHECK(deeds[1] == Deed{Deed::Kind::notify, 1, 20, L"game.exe", 0});
    CHECK(deeds[2] == Deed{Deed::Kind::notify, 1, 21, L"tool.exe", 0});
    CHECK(deeds[3] == Deed{Deed::Kind::keep, 2, 20, L"game.exe", 0x80});

    // a rule that is off does nothing, and neither does a broken one
    for (Rule& r : rules) {
        r.enabled = false;
    }
    CHECK(engine.step(rules, procs).empty());
    std::vector<Rule> broken = {limit_rule(L"*", 0, 1, RuleAction::lower), limit_rule(L"*", 10, 0, RuleAction::notify)};
    Rule realtime;
    realtime.process = L"tool.exe";
    realtime.action = RuleAction::priority;
    realtime.priority = 0x100;
    broken.push_back(realtime);
    CHECK(engine.step(broken, procs).empty());
    CHECK(engine.step({}, procs).empty());
}

TEST_CASE("rule rows say what a rule does", "[taskmgr]") {
    std::vector<Rule> rules = {limit_rule(L"chrome.exe", 25, 60, RuleAction::lower), limit_rule(L"*", 50, 10, RuleAction::notify)};
    rules[1].enabled = false;
    rules[1].hits = 4;
    REQUIRE(keep_priority(rules, L"game.exe", 0x80));
    const RuleWords words = {L"CPU above {0}% for {1} s", L"Lower", L"Tell", L"Keep: {0}", L"Every program", L"off", {L"low", L"below", L"normal", L"above", L"high"}};
    const auto rows = rule_rows(rules, words);
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].cells == std::vector<std::wstring>{L"chrome.exe", L"CPU above 25% for 60 s", L"Lower", L"0"});
    CHECK(rows[1].cells == std::vector<std::wstring>{L"Every program", L"CPU above 50% for 10 s", L"Tell (off)", L"4"});
    CHECK(rows[2].cells == std::vector<std::wstring>{L"game.exe", L"", L"Keep: high", L"0"});
    CHECK(rows[2].key == L"2");
    CHECK(rows[0].cells.size() == columns(Page::rules).size());
}
