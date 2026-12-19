#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <string>
#include <vector>

#include "modcore.h"
#include "mods.h"

using namespace wincpp::launcher;
using mods::Hotkey, mods::OpenAs, mods::Row;

namespace {

/// A host that writes down what the mod did.
struct Seen {
    std::vector<std::string> said, opened, copied, log, stored;
    std::optional<std::string> clipboard = "from the clipboard";
    mods::Host host() {
        mods::Host h;
        h.say = [this](const std::string& title, const std::string& text) { said.push_back(title + "|" + text); };
        h.open = [this](const std::string& target) {
            opened.push_back(target);
            return true;
        };
        h.clipboard = [this] { return clipboard; };
        h.copy = [this](const std::string& text) { copied.push_back(text); };
        h.log = [this](const std::string& line) { log.push_back(line); };
        h.save_store = [this](const std::string& bytes) { stored.push_back(bytes); };
        return h;
    }
};

std::unique_ptr<mods::Mod> load(Seen& seen, std::string_view source, mods::Store stored = {}, std::map<std::string, std::string> settings = {}) {
    std::string error;
    auto mod = mods::Mod::load(source, seen.host(), std::move(stored), std::move(settings), error);
    INFO(error);
    REQUIRE(mod);
    return mod;
}

std::string refused(std::string_view source) {
    Seen seen;
    std::string error;
    CHECK(!mods::Mod::load(source, seen.host(), {}, {}, error));
    return error;
}

} // namespace

TEST_CASE("a mod's head names it and its permissions", "[mods]") {
    const mods::Head head = mods::parse_head("\xEF\xBB\xBF-- name: Copy date\n--author:me\n-- Description:  puts the date on the clipboard \r\n-- permissions: Clipboard, system\n-- just a note\n\nlocal x = 1\n-- name: too late\n");
    CHECK(head == mods::Head{"Copy date", "me", "puts the date on the clipboard", {"clipboard", "system"}});
    CHECK(mods::unknown_permissions(head) == std::vector<std::string>{"system"});
    CHECK(mods::allowed(head, "clipboard"));
    CHECK(mods::parse_head("print(1)\n-- name: x") == mods::Head{});
    CHECK(mods::parse_head("") == mods::Head{});
}

TEST_CASE("a mod's shortcut needs a modifier and must not be one of Windows' own", "[mods]") {
    using mods::parse_hotkey;
    CHECK(parse_hotkey("Win+Shift+D") == Hotkey{8 | 4, 'D'});
    CHECK(parse_hotkey(" ctrl + alt + f5 ") == Hotkey{3, 0x74});
    CHECK(parse_hotkey("Alt+1") == Hotkey{1, '1'});
    CHECK(parse_hotkey("Ctrl+Space") == Hotkey{2, 0x20});
    CHECK(!parse_hotkey("D"));          // plain typing
    CHECK(!parse_hotkey("Shift+D"));    // a capital letter
    CHECK(!parse_hotkey("Alt+Space"));  // the search card
    CHECK(!parse_hotkey("Win+L"));
    CHECK(!parse_hotkey("Ctrl+Alt+Delete"));
    CHECK(!parse_hotkey("Ctrl+"));
    CHECK(!parse_hotkey("Ctrl+D+E"));
    CHECK(!parse_hotkey("Ctrl+F25"));
    CHECK(!parse_hotkey("Ctrl+F1x"));
    CHECK(!parse_hotkey("Ctrl+Hyper"));
    CHECK(!parse_hotkey(""));
}

TEST_CASE("open() takes pages, folders and documents, never a program", "[mods]") {
    using mods::open_kind;
    CHECK(open_kind("https://example.com/a?b=c") == OpenAs::address);
    CHECK(open_kind("HTTP://example.com") == OpenAs::address);
    CHECK(open_kind("ms-settings:display") == OpenAs::address);
    CHECK(open_kind("shell:Downloads") == OpenAs::address);
    CHECK(open_kind(R"(C:\Users\me\Documents)") == OpenAs::path);
    CHECK(open_kind(R"(C:\Users\me\Report.PDF)") == OpenAs::path);
    CHECK(open_kind(R"(D:\music\a.b\song.mp3)") == OpenAs::path);
    for (const char* bad : {R"(C:\Windows\System32\cmd.exe)", R"(C:\x\run.bat)", R"(C:\x\a.lnk)", R"(C:\x\a.ps1)", R"(C:\x\a.js)", R"(C:\x\a.msi)", R"(C:\x\a.url)",
             R"(C:\x\a.pdf.exe)", R"(C:\x\a.exe.)", R"(C:\x\a.exe )", R"(C:\x\a.txt:stream.exe)", "cmd.exe", "notepad", R"(\\server\share\a.txt)", R"(..\a.txt)",
             "file:///C:/x/a.exe", "javascript:alert(1)", "ms-settings:", "https://", "search-ms:query=x", "", R"(C:\x\"a".txt)", "C:\\x\\a\nb.txt", R"(C:/x/a.txt)"}) {
        INFO(bad);
        CHECK(open_kind(bad) == OpenAs::refused);
    }
}

TEST_CASE("a mod's memory survives the trip to disk, and a damaged file is refused", "[mods]") {
    const mods::Store store = {{"count", 3.5}, {"on", true}, {"off", false}, {"text", std::string("two\nlines\tand a \\ slash")}, {"key\twith tab", std::string()}};
    const std::string bytes = mods::format_store(store);
    CHECK(bytes.starts_with("wincpp-mod-store 1\n"));
    CHECK(mods::parse_store(bytes) == store);
    CHECK(mods::parse_store("wincpp-mod-store 1\n") == mods::Store{});
    CHECK(!mods::parse_store(""));
    CHECK(!mods::parse_store("wincpp-mod-store 2\ncount\tn\t1\n")); // a newer version: not guessed at
    CHECK(!mods::parse_store("wincpp-mod-store 1\ncount\tn\tabc\n"));
    CHECK(!mods::parse_store("wincpp-mod-store 1\ncount\tx\t1\n"));
    CHECK(!mods::parse_store("wincpp-mod-store 1\nno tabs\n"));
    CHECK(!mods::parse_store("wincpp-mod-store 1\nk\ts\tbad \\q escape\n"));
    CHECK(!mods::parse_store("wincpp-mod-store 1\nk\tb\t2\n"));
    for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
        (void)mods::parse_store(bytes.substr(0, cut));
    }
    CHECK(mods::parse_settings("# a comment\ncity = Perth \r\n\nlimit=15\nno equals\n = no key\n") == std::map<std::string, std::string>{{"city", "Perth"}, {"limit", "15"}});
}

TEST_CASE("only tidy .lua names are mods", "[mods]") {
    CHECK(mods::mod_name("copy-date.lua") == std::string("copy-date"));
    CHECK(mods::mod_name("My Mod 2.LUA") == std::string("My Mod 2"));
    CHECK(!mods::mod_name("copy-date.txt"));
    CHECK(!mods::mod_name(".lua"));
    CHECK(!mods::mod_name("..lua"));
    CHECK(!mods::mod_name("a\\b.lua"));
    CHECK(!mods::mod_name("a:b.lua"));
    CHECK(!mods::mod_name(" a.lua"));
}

TEST_CASE("a mod registers commands, shortcuts and timers, and they run", "[mods][lua]") {
    Seen seen;
    const auto mod = load(seen, R"(-- name: Greeter
command("Say hello", function() say("hello") end)
command("Say two", function() say("Title", "text") end)
hotkey("Win+Shift+G", function() print("hotkey", 1, true, nil) end)
every(60, function() print("tick") end)
)");
    CHECK(mod->head().name == "Greeter");
    CHECK(mod->commands() == std::vector<std::string>{"Say hello", "Say two"});
    CHECK(mod->hotkeys() == std::vector<Hotkey>{{12, 'G'}});
    CHECK(mod->timers() == std::vector<double>{60});
    CHECK(seen.said.empty()); // nothing ran yet

    const auto rows = mod->rows("SAY he");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0] == Row{"Say hello", "Greeter", Row::Action::command, {}, 0});
    CHECK(mod->rows("say").size() == 2);
    CHECK(mod->rows("nothing").empty());
    CHECK(mod->rows("").empty());

    mod->run_command(0);
    mod->run_command(1);
    mod->run_command(99); // not there: nothing
    CHECK(seen.said == std::vector<std::string>{"Greeter|hello", "Title|text"});
    mod->run_hotkey(0);
    mod->run_timer(0);
    CHECK(seen.log == std::vector<std::string>{"hotkey\t1\ttrue\tnil", "tick"});
}

TEST_CASE("a search block's answer becomes rows", "[mods][lua]") {
    Seen seen;
    const auto mod = load(seen, R"(-- name: Rows
search(function(q)
    if q == "one" then return "just text" end
    if q == "map" then return {title = "T", subtitle = "S", copy = "C"} end
    if q == "list" then
        return {"a", {title = "page", open = "https://example.com"}, {title = "bad", open = "C:\\Windows\\System32\\cmd.exe"}, 42, {subtitle = "no title"}, "f", "g", "h"}
    end
    if q == "boom" then error("it broke") end
    if q == "meta" then return setmetatable({}, {__index = function() error("trap") end}) end
    return nil
end)
)");
    CHECK(mod->rows("one") == std::vector<Row>{{"just text", "Rows", Row::Action::none, {}, 0}});
    CHECK(mod->rows("  one \t").size() == 1); // typed with spaces around it
    CHECK(mod->rows("map") == std::vector<Row>{{"T", "S", Row::Action::copy, "C", 0}});
    const auto list = mod->rows("list");
    REQUIRE(list.size() == 3); // five entries are looked at; the number and the one without a title are dropped
    CHECK(list[0].title == "a");
    CHECK(list[1] == Row{"page", "Rows", Row::Action::open, "https://example.com", 0});
    CHECK(list[2] == Row{"bad", "Rows", Row::Action::none, {}, 0}); // a program: shown, but Enter opens nothing
    CHECK(mod->rows("other").empty());
    CHECK(mod->rows("boom").empty());
    REQUIRE(seen.log.size() == 1);
    CHECK(seen.log[0].find("it broke") != std::string::npos);
    CHECK(mod->rows("meta").empty()); // a table with traps is read without springing them
    CHECK(mod->rows("one").size() == 1); // and the mod still works after its errors
}

TEST_CASE("the functions a mod has do what they say", "[mods][lua]") {
    Seen seen;
    const auto mod = load(seen, R"(-- name: Tools
-- permissions: clipboard
command("run", function()
    print(open("https://example.com"), open("C:\\Windows\\System32\\cmd.exe"), open("calc"))
    print(#now(), #today(), #time())
    print(load("count", 7), load("missing"), load("name", "x"))
    save("count", load("count", 0) + 1)
    save("flag", true)
    save("gone", nil)
    print(load("count"), load("flag"))
    print(setting("city", "none"), setting("limit", 5) + 1, setting("limit2", 5), setting("loud", false), setting("absent", "dflt"))
    print(clipboard())
    copy("copied text")
end)
)", mods::Store{{"count", 41.0}, {"name", std::string("stored")}, {"gone", 1.0}}, {{"city", "Perth"}, {"limit", "15"}, {"limit2", "many"}, {"loud", "yes"}});
    mod->run_command(0);
    REQUIRE(seen.log.size() == 6);
    CHECK(seen.log[0] == "true\tfalse\tfalse");
    CHECK(seen.opened == std::vector<std::string>{"https://example.com"}); // the host never saw the program
    CHECK(seen.log[1] == "19\t10\t5");
    CHECK(seen.log[2] == "41.0\tnil\tstored");
    CHECK(seen.log[3] == "42.0\ttrue");
    CHECK(seen.log[4] == "Perth\t16.0\t5\ttrue\tdflt");
    CHECK(seen.log[5] == "from the clipboard");
    CHECK(seen.copied == std::vector<std::string>{"copied text"});
    REQUIRE(seen.stored.size() == 3);
    CHECK(mods::parse_store(seen.stored.back()) == mods::Store{{"count", 42.0}, {"flag", true}, {"name", std::string("stored")}});
}

TEST_CASE("a mod without the permission cannot touch the clipboard", "[mods][lua]") {
    Seen seen;
    const auto mod = load(seen, "command('c', function() copy('x') end)\ncommand('r', function() print(clipboard()) end)\n");
    mod->run_command(0);
    mod->run_command(1);
    CHECK(seen.copied.empty());
    REQUIRE(seen.log.size() == 2);
    CHECK(seen.log[0].find("permissions: clipboard") != std::string::npos);
    CHECK(seen.log[1].find("permissions: clipboard") != std::string::npos);
}

TEST_CASE("a mod hears of the clipboard, the front window and the battery", "[mods][lua]") {
    Seen seen;
    const auto mod = load(seen, "-- permissions: clipboard, windows\n"
                                "on('clipboard', function(text) print('copied ' .. text) end)\n"
                                "on('window', function(title, program) print(program .. ': ' .. title) end)\n"
                                "on('battery', function(percent, charging) print(percent, charging) end)\n"
                                "on('battery', function(percent) if percent < 20 then say('Battery', 'low') end end)\n");
    CHECK(mod->listens(mods::Event::clipboard));
    CHECK(mod->listens(mods::Event::window));
    CHECK(mod->listens(mods::Event::battery));
    mod->run_event({mods::Event::clipboard, "some text", {}, 0, false});
    mod->run_event({mods::Event::window, "notes.txt", "notepad.exe", 0, false});
    mod->run_event({mods::Event::battery, {}, {}, 15, true});
    CHECK(seen.log == std::vector<std::string>{"copied some text", "notepad.exe: notes.txt", "15\ttrue"});
    CHECK(seen.said == std::vector<std::string>{"Battery|low"}); // both blocks ran, in their order

    Seen quiet;
    const auto plain = load(quiet, "command('c', function() end)\n");
    CHECK(!plain->listens(mods::Event::battery));
    plain->run_event({mods::Event::battery, {}, {}, 50, false}); // nobody listens: nothing happens
    CHECK(quiet.log.empty());
}

TEST_CASE("what a mod may hear of follows its permissions", "[mods][lua]") {
    CHECK(refused("on('clipboard', function() end)\n").find("permissions: clipboard") != std::string::npos);
    CHECK(refused("-- permissions: clipboard\non('window', function() end)\n").find("permissions: windows") != std::string::npos);
    CHECK(refused("on('keyboard', function() end)\n").find("keyboard") != std::string::npos);
    CHECK(refused("on('battery')\n").find("function") != std::string::npos);
    std::string many;
    for (std::size_t i = 0; i <= mods::kMaxListeners; ++i) {
        many += "on('battery', function() end)\n";
    }
    CHECK(refused(many).find("too many") != std::string::npos);
    // the battery tells nothing about the user: no permission
    Seen seen;
    CHECK(load(seen, "on('battery', function() end)\n")->listens(mods::Event::battery));
    CHECK(mods::unknown_permissions(mods::parse_head("-- permissions: windows, clipboard, keyboard\n")) == std::vector<std::string>{"keyboard"});
    CHECK(mods::parse_event("window") == mods::Event::window);
    CHECK(!mods::parse_event("Window"));
    CHECK(!mods::parse_event(""));
}

TEST_CASE("a block that fails or hangs on news does not stop the next one", "[mods][lua]") {
    Seen seen;
    const auto mod = load(seen, "on('battery', function() error('broken') end)\n"
                                "on('battery', function(percent) print('second ' .. percent) end)\n");
    mod->run_event({mods::Event::battery, {}, {}, 7, false});
    REQUIRE(seen.log.size() == 2);
    CHECK(seen.log[0].find("broken") != std::string::npos);
    CHECK(seen.log[1] == "second 7");
    // a clipboard as big as the mod's whole memory is the mod's error, not the program's end
    Seen big;
    const auto greedy = load(big, "-- permissions: clipboard\nkeep = {}\non('clipboard', function(text) keep[#keep + 1] = text .. #keep end)\n");
    const std::string megabyte(1U << 20, 'x');
    for (int i = 0; i < 40; ++i) {
        greedy->run_event({mods::Event::clipboard, megabyte, {}, 0, false});
    }
    CHECK(!big.log.empty());
    CHECK(big.log.back().find("memory") != std::string::npos);
}

TEST_CASE("mods hear of changes, not of every report", "[mods]") {
    const mods::Happened half{mods::Event::battery, {}, {}, 50, false};
    CHECK(mods::is_news(std::nullopt, half));
    CHECK(!mods::is_news(half, half));
    CHECK(mods::is_news(half, {mods::Event::battery, {}, {}, 50, true}));
    CHECK(mods::is_news(half, {mods::Event::battery, {}, {}, 49, false}));
    const mods::Happened front{mods::Event::window, "a", "x.exe", 0, false};
    CHECK(!mods::is_news(front, front));
    CHECK(mods::is_news(front, {mods::Event::window, "b", "x.exe", 0, false}));
}

TEST_CASE("an abbreviation stands for a text or for what a block gives", "[mods][lua]") {
    Seen seen;
    const auto mod = load(seen, "-- permissions: typing\n"
                                "expand(':sig', 'Best regards,\\nAda')\n"
                                "expand(';now', function() return 'at ' .. 7 end)\n"
                                "expand(';n', function() return 42 end)\n"
                                "expand(';bad', function() error('broken') end)\n"
                                "expand(';none', function() end)\n"
                                "expand(';long', function() return string.rep('x', 9000) end)\n");
    CHECK(mod->abbreviations() == std::vector<std::string>{":sig", ";now", ";n", ";bad", ";none", ";long"});
    CHECK(mod->run_expand(0) == "Best regards,\nAda");
    CHECK(mod->run_expand(1) == "at 7");
    CHECK(mod->run_expand(2) == "42");
    CHECK(!mod->run_expand(3));
    CHECK(!mod->run_expand(4));
    CHECK(mod->run_expand(5).value().size() == mods::kMaxExpansion);
    CHECK(!mod->run_expand(99));
    CHECK(mod->run_expand(0) == "Best regards,\nAda"); // a failed block before it changes nothing

    CHECK(refused("expand(':sig', 'x')\n").find("permissions: typing") != std::string::npos);
    CHECK(refused("-- permissions: typing\nexpand('a', 'x')\n").find("2 to 32") != std::string::npos);
    CHECK(refused("-- permissions: typing\nexpand('a b', 'x')\n").find("2 to 32") != std::string::npos);
    CHECK(refused("-- permissions: typing\nexpand(':sig', {})\n").find("a text, or a function") != std::string::npos);
    CHECK(mods::unknown_permissions(mods::parse_head("-- permissions: typing\n")).empty());
}

TEST_CASE("a widget gives the bar one short line", "[mods][lua]") {
    Seen seen;
    const auto mod = load(seen, "local n = 0\n"
                                "widget(5, function() n = n + 1 return 'count ' .. n end)\n"
                                "widget(60, function() return '  two\\nlines\\tand   gaps  ' end)\n"
                                "widget(60, function() return string.rep('\xC3\xA9', 100) end)\n"
                                "widget(60, function() return {} end)\n");
    CHECK(mod->widgets() == std::vector<double>{5, 60, 60, 60});
    CHECK(mod->run_widget(0) == "count 1");
    CHECK(mod->run_widget(0) == "count 2");
    CHECK(mod->run_widget(1) == "two lines and gaps");
    CHECK(mod->run_widget(2).value().size() == 60); // 30 whole characters of two bytes
    CHECK(!mod->run_widget(3));
    CHECK(!mod->run_widget(9));
    CHECK(refused("widget(0, function() end)\n").find("1 to 3600") != std::string::npos);
    CHECK(refused("widget(5, function() end)\nwidget(5, function() end)\nwidget(5, function() end)\nwidget(5, function() end)\nwidget(5, function() end)\n").find("too many") != std::string::npos);

    CHECK(mods::one_line("\xC3\xA9\xC3\xA9", 3) == "\xC3\xA9"); // never half a character
    CHECK(mods::one_line(" \n ", 10).empty());
    CHECK(mods::one_line("a b", 2) == "a");
}

TEST_CASE("typed text ends in an abbreviation, or not", "[mods]") {
    const std::vector<std::wstring> known{L":sig", L";date", L"g:sig"};
    mods::Typed typed;
    CHECK(!typed.match(known));
    for (const wchar_t c : std::wstring_view(L"hello :si")) {
        typed.type(c);
    }
    CHECK(!typed.match(known));
    typed.type(L'g');
    CHECK(typed.match(known) == 0U);
    typed.erase();
    CHECK(!typed.match(known));
    typed.type(L'g');
    typed.type(L'!');
    CHECK(!typed.match(known)); // only at the very end
    typed.clear();
    for (const wchar_t c : std::wstring_view(L"g:sig")) {
        typed.type(c);
    }
    CHECK(typed.match(known) == 2U); // the longest wins
    typed.clear();
    for (const wchar_t c : std::wstring_view(L":sig")) {
        typed.type(c);
    }
    typed.clear(); // the caret moved: what was typed before it is not known any more
    CHECK(!typed.match(known));
    // a long text keeps only its end, and Backspace takes a whole character
    for (int i = 0; i < 1000; ++i) {
        typed.type(L'x');
    }
    for (const wchar_t c : std::wstring_view(L";date")) {
        typed.type(c);
    }
    CHECK(typed.match(known) == 1U);
    typed.clear();
    typed.type(L'a');
    typed.type(0xD83D);
    typed.type(0xDE00);
    typed.erase();
    typed.type(L'b');
    CHECK(typed.match({L"ab"}) == 0U);
    typed.clear();
    typed.erase(); // nothing to take: no harm
    CHECK(!typed.match({L""}));

    CHECK(mods::valid_abbreviation(":sig"));
    CHECK(mods::valid_abbreviation("\xC3\xA9\xC3\xA9"));
    CHECK(!mods::valid_abbreviation("a"));
    CHECK(!mods::valid_abbreviation("a\tb"));
    CHECK(!mods::valid_abbreviation(std::string(33, 'a')));
}

TEST_CASE("an abbreviation is rubbed out and its text typed", "[mods]") {
    using mods::Stroke;
    CHECK(mods::strokes(L":s", L"Hi\r\n\tyou") == std::vector<Stroke>{{false, 8}, {false, 8}, {true, 'H'}, {true, 'i'}, {false, 13}, {false, 9}, {true, 'y'}, {true, 'o'}, {true, 'u'}});
    // a character of two halves is one Backspace, and is typed as its two halves
    CHECK(mods::strokes(L"\xD83D\xDE00;", L"\xD83D\xDE00") == std::vector<Stroke>{{false, 8}, {false, 8}, {true, 0xD83D}, {true, 0xDE00}});
    CHECK(mods::strokes(L"", L"\x01\x7F").empty());
}

TEST_CASE("a mod has nothing that reaches past it", "[mods][lua]") {
    Seen seen;
    const auto mod = load(seen, R"(command("probe", function()
    print(io, os, package, debug, coroutine, require, dofile, loadfile, load("return 1"), string.dump, collectgarbage) -- load() is the mod's memory, not Lua's compiler
    print(type(string.rep), type(table.concat), type(math.floor), type(utf8.char), type(pcall))
end)
)");
    mod->run_command(0);
    REQUIRE(seen.log.size() == 2);
    CHECK(seen.log[0] == "nil\tnil\tnil\tnil\tnil\tnil\tnil\tnil\tnil\tnil\tnil");
    CHECK(seen.log[1] == "function\tfunction\tfunction\tfunction\tfunction");
}

TEST_CASE("files that are not sound mods are refused with the reason", "[mods][lua]") {
    CHECK(refused("-- permissions: system\nprint(1)").find("'system'") != std::string::npos);
    CHECK(refused("this is not lua").find("mod:1") != std::string::npos);
    CHECK(refused("error('at the top')").find("at the top") != std::string::npos);
    CHECK(refused("hotkey('Alt+Space', function() end)").find("not a shortcut") != std::string::npos);
    CHECK(refused("hotkey('Ctrl+K', 5)").size() > 0);
    CHECK(refused("every(0.1, function() end)").find("1 to 86400") != std::string::npos);
    CHECK(refused("command('', function() end)").size() > 0);
    CHECK(refused(std::string("\x1bLua") + std::string(40, '\0')).size() > 0); // a compiled chunk
    CHECK(refused(std::string(mods::kMaxSource + 1, ' ')).find("256 KB") != std::string::npos);
    CHECK(refused("for i = 1, 100 do command('c' .. i, function() end) end").find("too many") != std::string::npos);
}

TEST_CASE("a mod that never ends is stopped, even when it catches errors", "[mods][lua]") {
    using clock = std::chrono::steady_clock;
    const auto start = clock::now();
    CHECK(refused("while true do end").find("too long") != std::string::npos);
    CHECK(refused("while true do pcall(function() while true do end end) end").find("too long") != std::string::npos);
    CHECK(clock::now() - start < std::chrono::seconds(20));

    Seen seen;
    const auto mod = load(seen, "search(function(q) while true do end end)\ncommand('ok', function() print('fine') end)\n");
    const auto before = clock::now();
    CHECK(mod->rows("x").empty());
    CHECK(clock::now() - before < std::chrono::seconds(5));
    seen.log.clear();
    mod->run_command(0); // the same mod runs again afterwards
    CHECK(seen.log == std::vector<std::string>{"fine"});
}

TEST_CASE("a mod that eats memory is stopped", "[mods][lua]") {
    CHECK(refused("local t = {} for i = 1, 1e9 do t[i] = string.rep('x', 1000000) end").find("memory") != std::string::npos);
    CHECK(refused("local s = string.rep('x', 1e9)").size() > 0);
}

TEST_CASE("a mod that asks for a permission needs a review of this very file, or the user's word", "[mods]") {
    using namespace wincpp::launcher::mods;
    const std::string a(64, 'a'), b(64, 'b');
    const std::string text = "wincpp-mods 1\r\n" + a + " copy-date.lua\n\n" + b + " My Mod.lua\n";
    const auto list = parse_listed(text, kReviewedHead);
    REQUIRE(list);
    CHECK(*list == Listed{{"copy-date.lua", a}, {"My Mod.lua", b}});
    CHECK(parse_listed(format_listed(*list, kReviewedHead), kReviewedHead) == list);
    CHECK(parse_listed("wincpp-mods 1\n", kReviewedHead) == Listed{});
    // another list, another version, and anything malformed: no list at all
    CHECK(!parse_listed(text, kAllowedHead));
    for (const std::string& bad : {std::string(), std::string("wincpp-mods 2\n"), "wincpp-mods 1\n" + a + " ..\\evil.lua\n", "wincpp-mods 1\n" + a + " tool.exe\n",
             "wincpp-mods 1\n" + std::string(64, 'A') + " upper.lua\n", std::string("wincpp-mods 1\nabc short.lua\n"), "wincpp-mods 1\n" + a + "  two.lua\n", a + " no-head.lua\n"}) {
        INFO(bad);
        CHECK(!parse_listed(bad, kReviewedHead));
    }
    CHECK(review_of(*list, "copy-date.lua", a) == Review::reviewed);
    CHECK(review_of(*list, "Copy-Date.LUA", a) == Review::reviewed); // one file under any case
    CHECK(review_of(*list, "copy-date.lua", b) == Review::changed);
    CHECK(review_of(*list, "other.lua", a) == Review::unreviewed);
    CHECK(review_of({}, "copy-date.lua", a) == Review::unreviewed);

    const Head plain = parse_head("-- name: Plain\n"), asks = parse_head("-- name: Asks\n-- permissions: clipboard\n");
    REQUIRE(asks.permissions.size() == 1);
    CHECK(may_run(plain, Review::unreviewed, false));
    CHECK(may_run(plain, Review::changed, false));
    CHECK(!may_run(asks, Review::unreviewed, false));
    CHECK(!may_run(asks, Review::changed, false)); // edited after its review: the review is void
    CHECK(may_run(asks, Review::reviewed, false));
    CHECK(may_run(asks, Review::unreviewed, true));
}
