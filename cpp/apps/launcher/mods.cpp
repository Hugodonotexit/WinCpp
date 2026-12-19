#include "mods.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <ctime>
#include <random>

#include <lua.hpp>

#include <wincpp/index.h>

// Lua reports an error by jumping out of the function that met it. So in the functions below no C++ object with a
// destructor is alive across a call that can raise (lua_error, luaL_check*, luaL_tolstring, anything that
// allocates): text a function builds lives in Impl::scratch, which the mod owns.

namespace wincpp::launcher::mods {

struct Mod::Impl {
    lua_State* L = nullptr;
    Head head;
    Host host;
    Store store;
    std::map<std::string, std::string> settings;
    std::vector<std::string> commands;
    std::vector<Hotkey> hotkeys;
    std::vector<double> timers;
    std::vector<int> command_refs, search_refs, hotkey_refs, timer_refs;
    std::array<std::vector<int>, kEvents> event_refs;
    std::vector<std::string> abbreviations;
    std::vector<double> widgets;
    std::vector<int> expand_refs, widget_refs; // an expansion's is a text or a function
    bool took = false;                         // l_take_text found a text
    std::size_t take_limit = 0;
    const Happened* happening = nullptr; // what l_fire tells, and to which block
    int happening_ref = 0;
    std::size_t used = 0; // bytes the state holds
    std::chrono::steady_clock::time_point deadline;
    bool tripped = false;
    std::string scratch;
    std::vector<Row> found;

    ~Impl() {
        if (L != nullptr) {
            lua_close(L);
        }
    }
};

namespace {

using Impl = Mod::Impl;

Impl& self(lua_State* L) {
    return **static_cast<Impl**>(lua_getextraspace(L));
}

void* allocate(void* ud, void* ptr, std::size_t old_size, std::size_t new_size) {
    Impl& m = *static_cast<Impl*>(ud);
    const std::size_t had = ptr != nullptr ? old_size : 0;
    if (new_size == 0) {
        m.used -= std::min(had, m.used);
        std::free(ptr);
        return nullptr;
    }
    if (new_size > had && m.used + (new_size - had) > kMaxMemory) {
        return nullptr; // Lua raises "not enough memory" in the mod
    }
    void* now = std::realloc(ptr, new_size);
    if (now != nullptr) {
        m.used = m.used - std::min(had, m.used) + new_size;
    }
    return now;
}

/// Every few thousand instructions: a mod past its time is stopped. Once tripped, every further instruction raises
/// again, so a mod cannot catch the error with pcall and go on.
void watch(lua_State* L, lua_Debug*) {
    Impl& m = self(L);
    if (m.tripped || std::chrono::steady_clock::now() > m.deadline) {
        if (!m.tripped) {
            m.tripped = true;
            lua_sethook(L, watch, LUA_MASKCOUNT, 1);
        }
        luaL_error(L, "the mod ran too long and was stopped");
    }
}

/// Calls the function under `nargs` arguments. False, with a line in the mod's log, when it failed.
bool call(Impl& m, int nargs, int nresults, std::chrono::milliseconds budget) {
    m.tripped = false;
    m.deadline = std::chrono::steady_clock::now() + budget;
    lua_sethook(m.L, watch, LUA_MASKCOUNT, 5000);
    const int status = lua_pcall(m.L, nargs, nresults, 0);
    lua_sethook(m.L, nullptr, 0, 0);
    if (status == LUA_OK) {
        return true;
    }
    std::size_t size = 0;
    const char* message = lua_tolstring(m.L, -1, &size); // no conversion that could raise: only strings and numbers answer
    if (m.host.log) {
        m.host.log("error: " + (message != nullptr ? std::string(message, std::min<std::size_t>(size, 500)) : std::string("(no message)")));
    }
    lua_pop(m.L, 1);
    return false;
}

void call_ref(Impl& m, int ref) {
    lua_rawgeti(m.L, LUA_REGISTRYINDEX, ref);
    call(m, 0, 0, kCallTime);
}

// ---- what a mod can call ----

/// Keeps the function at stack index 2 and gives its reference.
int keep_function(lua_State* L) {
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

int l_command(lua_State* L) {
    Impl& m = self(L);
    std::size_t size = 0;
    const char* name = luaL_checklstring(L, 1, &size);
    if (size == 0 || size > 80) {
        return luaL_error(L, "a command's name is 1 to 80 bytes long");
    }
    if (m.commands.size() >= kMaxCommands) {
        return luaL_error(L, "too many commands");
    }
    const int ref = keep_function(L);
    m.commands.emplace_back(name, size);
    m.command_refs.push_back(ref);
    return 0;
}

int l_search(lua_State* L) {
    Impl& m = self(L);
    if (m.search_refs.size() >= kMaxSearches) {
        return luaL_error(L, "too many search blocks");
    }
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_pushvalue(L, 1);
    m.search_refs.push_back(luaL_ref(L, LUA_REGISTRYINDEX));
    return 0;
}

int l_hotkey(lua_State* L) {
    Impl& m = self(L);
    std::size_t size = 0;
    const char* keys = luaL_checklstring(L, 1, &size);
    const std::optional<Hotkey> hotkey = parse_hotkey(std::string_view(keys, size)); // no destructor to skip
    if (!hotkey) {
        return luaL_error(L, "'%s' is not a shortcut a mod can take (it needs Ctrl, Alt or Win, and must not be one of Windows' own)", keys);
    }
    if (m.hotkeys.size() >= kMaxHotkeys) {
        return luaL_error(L, "too many shortcuts");
    }
    const int ref = keep_function(L);
    m.hotkeys.push_back(*hotkey);
    m.hotkey_refs.push_back(ref);
    return 0;
}

int l_on(lua_State* L) {
    Impl& m = self(L);
    std::size_t size = 0;
    const char* name = luaL_checklstring(L, 1, &size);
    const std::optional<Event> event = parse_event(std::string_view(name, size)); // no destructor to skip
    if (!event) {
        return luaL_error(L, "on() knows \"clipboard\", \"window\" and \"battery\", not '%s'", name);
    }
    if (*event == Event::clipboard && !allowed(m.head, kClipboard)) {
        return luaL_error(L, "on(\"clipboard\") needs '-- permissions: clipboard' in the mod's head");
    }
    if (*event == Event::window && !allowed(m.head, kWindows)) {
        return luaL_error(L, "on(\"window\") needs '-- permissions: windows' in the mod's head");
    }
    std::vector<int>& refs = m.event_refs[static_cast<std::size_t>(*event)];
    if (refs.size() >= kMaxListeners) {
        return luaL_error(L, "too many on() blocks for one event");
    }
    const int ref = keep_function(L);
    refs.push_back(ref);
    return 0;
}

/// Runs protected: one on() block with the news as its arguments. Pushing a long clipboard text may fail for lack of
/// the mod's memory; in here that is the mod's error, not the program's end.
int l_fire(lua_State* L) {
    Impl& m = self(L);
    if (m.happening == nullptr) {
        return 0;
    }
    const Happened& happened = *m.happening; // strings of the caller: they outlive the call, and no destructor is skipped
    lua_rawgeti(L, LUA_REGISTRYINDEX, m.happening_ref);
    int arguments = 2;
    switch (happened.event) {
    case Event::clipboard:
        lua_pushlstring(L, happened.text.data(), std::min<std::size_t>(happened.text.size(), 1U << 20));
        arguments = 1;
        break;
    case Event::window:
        lua_pushlstring(L, happened.text.data(), std::min<std::size_t>(happened.text.size(), 1024));
        lua_pushlstring(L, happened.program.data(), std::min<std::size_t>(happened.program.size(), 260));
        break;
    case Event::battery:
        lua_pushinteger(L, happened.percent);
        lua_pushboolean(L, happened.charging ? 1 : 0);
        break;
    }
    lua_call(L, arguments, 0);
    return 0;
}

int l_expand(lua_State* L) {
    Impl& m = self(L);
    if (!allowed(m.head, kTyping)) {
        return luaL_error(L, "expand() needs '-- permissions: typing' in the mod's head");
    }
    std::size_t size = 0;
    const char* abbreviation = luaL_checklstring(L, 1, &size);
    if (!valid_abbreviation(std::string_view(abbreviation, size))) {
        return luaL_error(L, "an abbreviation is 2 to 32 characters without spaces");
    }
    if (lua_type(L, 2) != LUA_TSTRING && lua_type(L, 2) != LUA_TFUNCTION) {
        return luaL_error(L, "expand() takes the abbreviation and a text, or a function that gives the text");
    }
    if (m.abbreviations.size() >= kMaxExpansions) {
        return luaL_error(L, "too many abbreviations");
    }
    lua_pushvalue(L, 2);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    m.abbreviations.emplace_back(abbreviation, size);
    m.expand_refs.push_back(ref);
    return 0;
}

int l_widget(lua_State* L) {
    Impl& m = self(L);
    const lua_Number seconds = luaL_checknumber(L, 1);
    if (!(seconds >= 1 && seconds <= 3600)) {
        return luaL_error(L, "widget() takes 1 to 3600 seconds");
    }
    if (m.widgets.size() >= kMaxWidgets) {
        return luaL_error(L, "too many widgets");
    }
    const int ref = keep_function(L);
    m.widgets.push_back(seconds);
    m.widget_refs.push_back(ref);
    return 0;
}

/// Runs protected, with a block's answer as its one argument: a text or a number is kept, anything else is none.
int l_take_text(lua_State* L) {
    Impl& m = self(L);
    m.took = false;
    if (lua_type(L, 1) == LUA_TSTRING || lua_type(L, 1) == LUA_TNUMBER) {
        std::size_t size = 0;
        const char* text = lua_tolstring(L, 1, &size);
        m.scratch.assign(text, std::min(size, m.take_limit));
        m.took = true;
    }
    return 0;
}

/// The text the value behind `ref` stands for: itself, or what it returns when it is a function.
std::optional<std::string> text_of(Impl& m, int ref, std::size_t limit) {
    m.took = false;
    m.take_limit = limit;
    lua_pushcfunction(m.L, l_take_text);
    lua_rawgeti(m.L, LUA_REGISTRYINDEX, ref);
    if (lua_type(m.L, -1) == LUA_TFUNCTION && !call(m, 0, 1, kCallTime)) {
        lua_pop(m.L, 1); // l_take_text
        return std::nullopt;
    }
    if (!call(m, 1, 0, kCallTime) || !m.took) {
        return std::nullopt;
    }
    return m.scratch;
}

int l_every(lua_State* L) {
    Impl& m = self(L);
    const lua_Number seconds = luaL_checknumber(L, 1);
    if (!(seconds >= 1 && seconds <= 86400)) {
        return luaL_error(L, "every() takes 1 to 86400 seconds");
    }
    if (m.timers.size() >= kMaxTimers) {
        return luaL_error(L, "too many timers");
    }
    const int ref = keep_function(L);
    m.timers.push_back(seconds);
    m.timer_refs.push_back(ref);
    return 0;
}

int l_say(lua_State* L) {
    Impl& m = self(L);
    std::size_t first_size = 0, second_size = 0;
    const char* first = luaL_checklstring(L, 1, &first_size);
    const char* second = lua_isnoneornil(L, 2) ? nullptr : luaL_checklstring(L, 2, &second_size);
    if (m.host.say) {
        const auto before = std::chrono::steady_clock::now();
        {
            const std::string title = second != nullptr ? std::string(first, std::min<std::size_t>(first_size, 200)) : m.head.name;
            const std::string text = second != nullptr ? std::string(second, std::min<std::size_t>(second_size, 4000)) : std::string(first, std::min<std::size_t>(first_size, 4000));
            m.host.say(title, text);
        }
        m.deadline += std::chrono::steady_clock::now() - before; // the time the person took to read it is not the mod's
    }
    return 0;
}

int l_open(lua_State* L) {
    Impl& m = self(L);
    std::size_t size = 0;
    const char* target = luaL_checklstring(L, 1, &size);
    bool opened = false;
    if (open_kind(std::string_view(target, size)) != OpenAs::refused && m.host.open) {
        const std::string copy(target, size);
        opened = m.host.open(copy);
    }
    lua_pushboolean(L, opened);
    return 1;
}

int push_time(lua_State* L, const char* format) {
    const std::time_t now = std::time(nullptr);
    std::tm local = {};
    char text[32] = {};
    if (localtime_s(&local, &now) == 0) {
        std::strftime(text, sizeof(text), format, &local);
    }
    lua_pushstring(L, text);
    return 1;
}

int l_now(lua_State* L) {
    return push_time(L, "%Y-%m-%d %H:%M:%S");
}

int l_today(lua_State* L) {
    return push_time(L, "%Y-%m-%d");
}

int l_time(lua_State* L) {
    return push_time(L, "%H:%M");
}

int l_save(lua_State* L) {
    Impl& m = self(L);
    std::size_t key_size = 0, value_size = 0;
    const char* key = luaL_checklstring(L, 1, &key_size);
    const int type = lua_type(L, 2);
    luaL_argcheck(L, key_size > 0 && key_size <= kMaxKey, 1, "a key is 1 to 100 bytes long");
    luaL_argcheck(L, type == LUA_TBOOLEAN || type == LUA_TNUMBER || type == LUA_TSTRING || type == LUA_TNIL, 2, "save() keeps true/false, numbers and text");
    const char* value = type == LUA_TSTRING ? lua_tolstring(L, 2, &value_size) : nullptr;
    bool too_big = false;
    {
        const std::string name(key, key_size);
        Store next = m.store;
        if (type == LUA_TNIL) {
            next.erase(name);
        } else if (type == LUA_TBOOLEAN) {
            next[name] = lua_toboolean(L, 2) != 0;
        } else if (type == LUA_TNUMBER) {
            next[name] = static_cast<double>(lua_tonumber(L, 2));
        } else {
            next[name] = std::string(value, value_size);
        }
        const std::string bytes = format_store(next);
        too_big = bytes.size() > kMaxStoreBytes || next.size() > 1000;
        if (!too_big) {
            m.store = std::move(next);
            if (m.host.save_store) {
                m.host.save_store(bytes);
            }
        }
    }
    if (too_big) {
        return luaL_error(L, "the mod's memory is full");
    }
    return 0;
}

int l_load(lua_State* L) {
    Impl& m = self(L);
    std::size_t size = 0;
    const char* key = luaL_checklstring(L, 1, &size);
    m.scratch.assign(key, size);
    const auto found = m.store.find(m.scratch);
    if (found == m.store.end()) {
        lua_settop(L, 2); // the default, or nil
        return 1;
    }
    if (const bool* flag = std::get_if<bool>(&found->second)) {
        lua_pushboolean(L, *flag);
    } else if (const double* number = std::get_if<double>(&found->second)) {
        lua_pushnumber(L, *number);
    } else {
        const std::string& text = std::get<std::string>(found->second);
        lua_pushlstring(L, text.data(), text.size());
    }
    return 1;
}

int l_setting(lua_State* L) {
    Impl& m = self(L);
    std::size_t size = 0;
    const char* key = luaL_checklstring(L, 1, &size);
    m.scratch.assign(key, size);
    const auto found = m.settings.find(m.scratch);
    lua_settop(L, 2);
    if (found == m.settings.end()) {
        return 1; // the default
    }
    const std::string& text = found->second; // the mod's own: stays alive
    if (lua_type(L, 2) == LUA_TNUMBER) {
        char* end = nullptr;
        const double number = std::strtod(text.c_str(), &end);
        if (end != text.c_str() && *end == '\0') {
            lua_pushnumber(L, number);
        } // else the default: what the user typed is no number
    } else if (lua_type(L, 2) == LUA_TBOOLEAN) {
        lua_pushboolean(L, text == "true" || text == "1" || text == "yes" || text == "on");
    } else {
        lua_pushlstring(L, text.data(), text.size());
    }
    return 1;
}

int l_print(lua_State* L) {
    Impl& m = self(L);
    m.scratch.clear();
    const int n = lua_gettop(L);
    for (int i = 1; i <= n && m.scratch.size() < 2000; ++i) {
        std::size_t size = 0;
        const char* text = luaL_tolstring(L, i, &size);
        if (i > 1) {
            m.scratch += '\t';
        }
        m.scratch.append(text, std::min<std::size_t>(size, 2000));
        lua_pop(L, 1);
    }
    if (m.host.log) {
        m.host.log(m.scratch);
    }
    return 0;
}

int l_clipboard(lua_State* L) {
    Impl& m = self(L);
    if (!allowed(m.head, kClipboard)) {
        return luaL_error(L, "clipboard() needs '-- permissions: clipboard' in the mod's head");
    }
    bool has = false;
    if (m.host.clipboard) {
        std::optional<std::string> text = m.host.clipboard();
        has = text.has_value();
        if (has) {
            m.scratch = std::move(*text);
        }
    }
    if (has) {
        lua_pushlstring(L, m.scratch.data(), std::min<std::size_t>(m.scratch.size(), 1U << 20));
    } else {
        lua_pushnil(L);
    }
    return 1;
}

int l_copy(lua_State* L) {
    Impl& m = self(L);
    if (!allowed(m.head, kClipboard)) {
        return luaL_error(L, "copy() needs '-- permissions: clipboard' in the mod's head");
    }
    std::size_t size = 0;
    const char* text = luaL_checklstring(L, 1, &size);
    if (m.host.copy) {
        const std::string value(text, size);
        m.host.copy(value);
    }
    return 0;
}

/// Runs protected: the libraries a mod gets, minus what reaches beyond it, plus the functions above.
int l_setup(lua_State* L) {
    luaL_openselectedlibs(L, LUA_GLIBK | LUA_MATHLIBK | LUA_STRLIBK | LUA_TABLIBK | LUA_UTF8LIBK, 0);
    for (const char* gone : {"dofile", "loadfile", "load", "require", "collectgarbage"}) {
        lua_pushnil(L);
        lua_setglobal(L, gone);
    }
    lua_getglobal(L, "string");
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
    lua_pop(L, 1);
    static constexpr luaL_Reg kFunctions[] = {{"command", l_command}, {"search", l_search}, {"hotkey", l_hotkey}, {"every", l_every}, {"on", l_on}, {"expand", l_expand}, {"widget", l_widget}, {"say", l_say}, {"open", l_open},
        {"now", l_now}, {"today", l_today}, {"time", l_time}, {"save", l_save}, {"load", l_load}, {"setting", l_setting}, {"print", l_print}, {"clipboard", l_clipboard},
        {"copy", l_copy}};
    for (const luaL_Reg& function : kFunctions) {
        lua_pushcfunction(L, function.func);
        lua_setglobal(L, function.name);
    }
    return 0;
}

/// A text field of the table at `table`, read without metamethods; empty when it is no string.
void raw_field(lua_State* L, int table, const char* name, std::string& out, std::size_t max) {
    out.clear();
    lua_pushstring(L, name);
    lua_rawget(L, table);
    if (lua_type(L, -1) == LUA_TSTRING) {
        std::size_t size = 0;
        const char* text = lua_tolstring(L, -1, &size);
        out.assign(text, std::min(size, max));
    }
    lua_pop(L, 1);
}

/// One row out of the value on top of the stack: a text, or a table with title, subtitle and copy or open.
void take_row(lua_State* L, Impl& m) {
    Row row;
    if (lua_type(L, -1) == LUA_TSTRING) {
        std::size_t size = 0;
        const char* text = lua_tolstring(L, -1, &size);
        row.title.assign(text, std::min<std::size_t>(size, 200));
    } else if (lua_type(L, -1) == LUA_TTABLE) {
        const int table = lua_gettop(L);
        raw_field(L, table, "title", row.title, 200);
        raw_field(L, table, "subtitle", row.subtitle, 300);
        raw_field(L, table, "copy", row.value, 1U << 16);
        if (!row.value.empty()) {
            row.action = Row::Action::copy;
        } else {
            raw_field(L, table, "open", row.value, 2000);
            if (open_kind(row.value) != OpenAs::refused) {
                row.action = Row::Action::open;
            } else {
                row.value.clear();
            }
        }
    }
    if (!row.title.empty() && m.found.size() < kMaxRows * kMaxSearches) {
        m.found.push_back(std::move(row));
    }
}

/// Runs protected, with a search block's answer as its one argument: a row, or a list of rows.
int l_take_rows(lua_State* L) {
    Impl& m = self(L);
    if (lua_type(L, 1) != LUA_TTABLE) {
        lua_pushvalue(L, 1);
        take_row(L, m);
        return 0;
    }
    lua_pushstring(L, "title");
    lua_rawget(L, 1);
    const bool single = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (single) {
        lua_pushvalue(L, 1);
        take_row(L, m);
        return 0;
    }
    for (lua_Integer i = 1; i <= static_cast<lua_Integer>(kMaxRows); ++i) {
        lua_rawgeti(L, 1, i);
        if (lua_isnil(L, -1)) {
            break;
        }
        take_row(L, m);
        lua_pop(L, 1);
    }
    return 0;
}

} // namespace

Mod::Mod() : impl_(std::make_unique<Impl>()) {}
Mod::~Mod() = default;

std::unique_ptr<Mod> Mod::load(std::string_view source, Host host, Store stored, std::map<std::string, std::string> settings, std::string& error) {
    if (source.size() > kMaxSource) {
        error = "the file is larger than 256 KB";
        return nullptr;
    }
    if (source.starts_with("\xEF\xBB\xBF")) {
        source.remove_prefix(3);
    }
    auto mod = std::make_unique<Mod>();
    Impl& m = *mod->impl_;
    m.head = parse_head(source);
    if (const std::vector<std::string> unknown = unknown_permissions(m.head); !unknown.empty()) {
        error = "it asks for the permission '" + unknown.front() + "', which this version does not have";
        return nullptr;
    }
    m.host = std::move(host);
    m.store = std::move(stored);
    m.settings = std::move(settings);
    m.L = lua_newstate(allocate, &m, std::random_device{}());
    if (m.L == nullptr) {
        error = "not enough memory";
        return nullptr;
    }
    *static_cast<Impl**>(lua_getextraspace(m.L)) = &m;
    std::string failure;
    const Host real = m.host;
    m.host.log = [&failure](const std::string& line) { failure = line; }; // while it loads, an error is the answer
    lua_pushcfunction(m.L, l_setup);
    bool good = call(m, 0, 0, kCallTime);
    if (good) {
        // "t": text only. A compiled chunk could hold code the checks of the compiler never saw.
        if (luaL_loadbufferx(m.L, source.data(), source.size(), "=mod", "t") != LUA_OK) {
            std::size_t size = 0;
            const char* message = lua_tolstring(m.L, -1, &size);
            failure = message != nullptr ? std::string(message, std::min<std::size_t>(size, 500)) : std::string("it does not compile");
            good = false;
        } else {
            good = call(m, 0, 0, kCallTime);
        }
    }
    if (!good) {
        error = failure.starts_with("error: ") ? failure.substr(7) : failure;
        return nullptr;
    }
    m.host.log = real.log;
    if (m.head.name.empty()) {
        m.head.name = "mod";
    }
    return mod;
}

const Head& Mod::head() const noexcept {
    return impl_->head;
}

const std::vector<std::string>& Mod::commands() const noexcept {
    return impl_->commands;
}

const std::vector<Hotkey>& Mod::hotkeys() const noexcept {
    return impl_->hotkeys;
}

const std::vector<double>& Mod::timers() const noexcept {
    return impl_->timers;
}

std::vector<Row> Mod::rows(std::string_view typed) {
    Impl& m = *impl_;
    std::vector<Row> out;
    while (!typed.empty() && (typed.front() == ' ' || typed.front() == '\t')) {
        typed.remove_prefix(1);
    }
    while (!typed.empty() && (typed.back() == ' ' || typed.back() == '\t')) {
        typed.remove_suffix(1); // a mod compares the text: "date " is "date"
    }
    const std::vector<std::string> words = index::split_words(typed);
    if (words.empty()) {
        return out;
    }
    for (std::size_t i = 0; i < m.commands.size() && out.size() < 3; ++i) {
        const bool all = std::all_of(words.begin(), words.end(), [&](const std::string& word) { return index::contains_word(m.commands[i], word); });
        if (all) {
            out.push_back(Row{m.commands[i], m.head.name, Row::Action::command, {}, i});
        }
    }
    m.found.clear();
    for (const int ref : m.search_refs) {
        lua_pushcfunction(m.L, l_take_rows);
        lua_rawgeti(m.L, LUA_REGISTRYINDEX, ref);
        lua_pushlstring(m.L, typed.data(), std::min<std::size_t>(typed.size(), 512));
        if (call(m, 1, 1, kSearchTime)) {
            call(m, 1, 0, kSearchTime); // l_take_rows with the answer
        } else {
            lua_pop(m.L, 1); // l_take_rows
        }
    }
    for (Row& row : m.found) {
        if (out.size() >= kMaxRows + 3) {
            break;
        }
        if (row.subtitle.empty()) {
            row.subtitle = m.head.name;
        }
        out.push_back(std::move(row));
    }
    m.found.clear();
    return out;
}

void Mod::run_command(std::size_t i) {
    if (i < impl_->command_refs.size()) {
        call_ref(*impl_, impl_->command_refs[i]);
    }
}

void Mod::run_hotkey(std::size_t i) {
    if (i < impl_->hotkey_refs.size()) {
        call_ref(*impl_, impl_->hotkey_refs[i]);
    }
}

const std::vector<std::string>& Mod::abbreviations() const noexcept {
    return impl_->abbreviations;
}

std::optional<std::string> Mod::run_expand(std::size_t i) {
    return i < impl_->expand_refs.size() ? text_of(*impl_, impl_->expand_refs[i], kMaxExpansion) : std::nullopt;
}

const std::vector<double>& Mod::widgets() const noexcept {
    return impl_->widgets;
}

std::optional<std::string> Mod::run_widget(std::size_t i) {
    if (i >= impl_->widget_refs.size()) {
        return std::nullopt;
    }
    auto text = text_of(*impl_, impl_->widget_refs[i], 1024);
    if (text) {
        *text = one_line(*text, kMaxWidgetText);
    }
    return text;
}

bool Mod::listens(Event event) const noexcept {
    return !impl_->event_refs[static_cast<std::size_t>(event)].empty();
}

void Mod::run_event(const Happened& happened) {
    Impl& m = *impl_;
    const std::vector<int>& refs = m.event_refs[static_cast<std::size_t>(happened.event)];
    // by index: a block that registers another on() grows this list while it is walked
    for (std::size_t i = 0; i < refs.size(); ++i) {
        m.happening = &happened;
        m.happening_ref = refs[i];
        lua_pushcfunction(m.L, l_fire);
        call(m, 0, 0, kCallTime);
    }
    m.happening = nullptr;
}

std::optional<Event> parse_event(std::string_view name) noexcept {
    if (name == "clipboard") {
        return Event::clipboard;
    }
    if (name == "window") {
        return Event::window;
    }
    if (name == "battery") {
        return Event::battery;
    }
    return std::nullopt;
}

bool is_news(const std::optional<Happened>& last, const Happened& now) noexcept {
    return !last || *last != now;
}

void Mod::run_timer(std::size_t i) {
    if (i < impl_->timer_refs.size()) {
        call_ref(*impl_, impl_->timer_refs[i]);
    }
}

} // namespace wincpp::launcher::mods
