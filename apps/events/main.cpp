// wincpp-events: the newest events of any channel, filtered by level and text; the message of the selected one
// below. A channel can be exported to .evtx, and is cleared only once its copy is saved.
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include <winevt.h>

#include "eventxml.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace ev = wincpp::events;

namespace {

constexpr std::size_t kCount = 1000; // shortcut: the newest 1000 of a log; add paging when someone needs older ones
constexpr std::wstring_view kFirst[] = {L"System", L"Application", L"Security", L"Setup"}; // then every other channel

constexpr UINT kChannelId = 1, kListId = 2, kMessageId = 3, kLevelId = 4, kSearchId = 5;
enum Command : UINT { kRefresh = 1001, kExport, kClear, kElevate };

using EvtHandle = wil::unique_any<EVT_HANDLE, decltype(&::EvtClose), ::EvtClose>;

struct Event {
    EvtHandle handle;
    std::wstring provider, xml, lowered;
};

struct State {
    HWND main = nullptr, channel = nullptr, list = nullptr, message = nullptr, level = nullptr, search = nullptr;
    std::vector<Event> events;
    std::vector<std::size_t> rows; // list row -> event
};
State g;

std::vector<std::wstring> channels() {
    std::vector<std::wstring> all(std::begin(kFirst), std::end(kFirst));
    const EvtHandle list(EvtOpenChannelEnum(nullptr, 0));
    if (!list) {
        return all;
    }
    std::vector<std::wstring> more;
    wchar_t name[512];
    DWORD used = 0;
    while (EvtNextChannelPath(list.get(), static_cast<DWORD>(std::size(name)), name, &used)) {
        if (std::none_of(std::begin(kFirst), std::end(kFirst), [&](std::wstring_view first) { return first == name; })) {
            more.emplace_back(name);
        }
    }
    std::sort(more.begin(), more.end(), [](const std::wstring& a, const std::wstring& b) { return lstrcmpiW(a.c_str(), b.c_str()) < 0; });
    all.insert(all.end(), more.begin(), more.end());
    return all;
}

std::wstring_view query() {
    const LRESULT at = SendMessageW(g.level, CB_GETCURSEL, 0, 0);
    return ev::kLevelQueries[at < 0 || static_cast<std::size_t>(at) >= ev::kLevelQueries.size() ? 0 : static_cast<std::size_t>(at)];
}

std::wstring_view level_text(std::wstring_view number) {
    switch (ev::level_of(number)) {
    case ev::Level::critical: return t(Text::ev_critical);
    case ev::Level::error: return t(Text::ev_error);
    case ev::Level::warning: return t(Text::ev_warning);
    case ev::Level::verbose: return t(Text::ev_verbose);
    default: return t(Text::ev_information);
    }
}

/// "2026-12-14T10:11:12.5Z" (UTC) -> local "2026-12-14 13:11:12"; text that is not a time stays as it is.
std::wstring local_time(std::wstring_view s) {
    const auto utc = ev::parse_time(s);
    if (!utc) {
        return std::wstring(s);
    }
    const SYSTEMTIME in{utc->year, utc->month, 0, utc->day, utc->hour, utc->minute, utc->second, 0};
    SYSTEMTIME l{};
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &in, &l)) {
        return std::wstring(s);
    }
    wchar_t out[32];
    swprintf_s(out, L"%04u-%02u-%02u %02u:%02u:%02u", l.wYear, l.wMonth, l.wDay, l.wHour, l.wMinute, l.wSecond);
    return out;
}

/// Fills the list with the loaded events whose source, id or data contain the search text.
void show() {
    const std::wstring needle = ev::lower(text(g.search));
    clear_list(g.list);
    set_text(g.message, L"");
    g.rows.clear();
    SendMessageW(g.list, WM_SETREDRAW, FALSE, 0);
    for (std::size_t i = 0; i < g.events.size(); ++i) {
        const Event& e = g.events[i];
        if (!ev::matches(e.lowered, needle)) {
            continue;
        }
        const auto part = [&](std::wstring_view tag, std::optional<std::wstring_view> attr = std::nullopt) { return ev::field(e.xml, tag, attr).value_or(L""); };
        const std::wstring cells[] = {std::wstring(level_text(part(L"Level"))), local_time(part(L"TimeCreated", L"SystemTime")), e.provider, std::wstring(part(L"EventID"))};
        add_row(g.list, cells);
        g.rows.push_back(i);
    }
    SendMessageW(g.list, WM_SETREDRAW, TRUE, 0);
    if (!g.rows.empty()) {
        ListView_SetItemState(g.list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED); // the newest: its text shows below
    }
}

std::wstring render_xml(EVT_HANDLE event) {
    DWORD used = 0, props = 0;
    EvtRender(nullptr, event, EvtRenderEventXml, 0, nullptr, &used, &props);
    std::wstring out(used / sizeof(wchar_t) + 1, L'\0');
    if (!EvtRender(nullptr, event, EvtRenderEventXml, static_cast<DWORD>(out.size() * sizeof(wchar_t)), out.data(), &used, &props)) {
        return {};
    }
    out.resize(wcslen(out.c_str()));
    return out;
}

/// The publisher's text for the event, then the XML; only the XML when the publisher has no text.
std::wstring message(const Event& e) {
    const EvtHandle meta(EvtOpenPublisherMetadata(nullptr, e.provider.c_str(), nullptr, 0, 0));
    if (meta) {
        DWORD used = 0;
        EvtFormatMessage(meta.get(), e.handle.get(), 0, 0, nullptr, EvtFormatMessageEvent, 0, nullptr, &used);
        std::wstring out(static_cast<std::size_t>(used) + 1, L'\0');
        if (used > 0 && EvtFormatMessage(meta.get(), e.handle.get(), 0, 0, nullptr, EvtFormatMessageEvent, static_cast<DWORD>(out.size()), out.data(), &used)) {
            out.resize(wcslen(out.c_str()));
            return out + L"\n\n" + e.xml;
        }
    }
    return e.xml;
}

/// Line ends as a multi-line edit control wants them.
std::wstring crlf(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (const wchar_t c : s) {
        if (c == L'\r') {
            continue;
        }
        if (c == L'\n') {
            out += L'\r';
        }
        out += c;
    }
    return out;
}

void load() {
    const std::wstring log = text(g.channel);
    clear_list(g.list);
    set_text(g.message, L"");
    g.events.clear();
    g.rows.clear();
    const EvtHandle found(EvtQuery(nullptr, log.c_str(), std::wstring(query()).c_str(), EvtQueryChannelPath | EvtQueryReverseDirection));
    if (!found) {
        os_error(g.main, log, GetLastError()); // Security needs administrator
        return;
    }
    EVT_HANDLE batch[64];
    DWORD count = 0;
    while (g.events.size() < kCount && EvtNext(found.get(), static_cast<DWORD>(std::size(batch)), batch, 2000, 0, &count)) {
        for (DWORD i = 0; i < count; ++i) {
            Event e{EvtHandle(batch[i]), {}, render_xml(batch[i]), {}};
            e.provider = ev::field(e.xml, L"Provider", L"Name").value_or(L"");
            e.lowered = ev::lower(e.xml);
            g.events.push_back(std::move(e));
        }
    }
    show();
}

/// Asks where to, then writes the channel (with the given filter) as .evtx. True = the file is written.
bool export_log(std::wstring_view filter) {
    auto to = save_file(g.main, {}, L"*.evtx|*.evtx|");
    if (!to) {
        return false;
    }
    if (!to->has_extension()) {
        to->replace_extension(L".evtx");
    }
    // written beside the target first: a failed export must not cost an older file
    std::filesystem::path tmp = *to;
    tmp += L"." + std::to_wstring(GetCurrentProcessId()) + L".evtx";
    const std::wstring log = text(g.channel);
    if (!EvtExportLog(nullptr, log.c_str(), std::wstring(filter).c_str(), tmp.c_str(), EvtExportLogChannelPath) ||
        !MoveFileExW(tmp.c_str(), to->c_str(), MOVEFILE_REPLACE_EXISTING)) {
        const DWORD code = GetLastError();
        DeleteFileW(tmp.c_str());
        os_error(g.main, log, code);
        return false;
    }
    return true;
}

void clear_log() {
    const std::wstring log = text(g.channel);
    // the copy holds everything, whatever the level filter says
    if (!confirm(g.main, tf<Text::ev_clear_ask>(log)) || !export_log(L"*")) {
        return;
    }
    if (!EvtClearLog(nullptr, log.c_str(), nullptr, 0)) {
        os_error(g.main, log, GetLastError());
        return;
    }
    load();
}

void create(HWND h) {
    g.main = h;
    g.channel = ctl(h, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, kChannelId);
    for (const std::wstring& name : channels()) {
        SendMessageW(g.channel, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
    }
    SendMessageW(g.channel, CB_SETCURSEL, 0, 0);
    g.level = ctl(h, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, 0, kLevelId);
    for (const Text label : {Text::ev_all_levels, Text::ev_errors, Text::ev_warnings, Text::ev_information, Text::ev_verbose}) {
        SendMessageW(g.level, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(std::wstring(t(label)).c_str()));
    }
    SendMessageW(g.level, CB_SETCURSEL, 0, 0);
    g.search = ctl(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kSearchId);
    SendMessageW(g.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(std::wstring(t(Text::ev_search)).c_str()));
    const Column columns[] = {{std::wstring(t(Text::ev_col_level)), 130}, {std::wstring(t(Text::ev_col_time)), 150}, {std::wstring(t(Text::ev_col_source)), 340},
        {std::wstring(t(Text::ev_col_id)), 70}};
    g.list = list(h, kListId, columns);
    g.message = ctl(h, L"EDIT", L"", WS_VSCROLL | ES_MULTILINE | ES_READONLY, WS_EX_CLIENTEDGE, kMessageId);
    const Menu menus[] = {{std::wstring(t(Text::ev_action)), {{kRefresh, std::wstring(t(Text::ev_refresh)) + L"\tF5"}, {kExport, std::wstring(t(Text::ev_export))},
        {kClear, std::wstring(t(Text::ev_clear))}, {kElevate, std::wstring(t(Text::ev_elevate))}}}};
    set_menu(h, menus);
}

void selection_changed(const NMLISTVIEW& change) {
    if ((change.uChanged & LVIF_STATE) == 0 || (change.uNewState & LVIS_SELECTED) == 0 || (change.uOldState & LVIS_SELECTED) != 0) {
        return;
    }
    const auto row = selected_row(g.list);
    if (row && *row < g.rows.size() && g.rows[*row] < g.events.size()) {
        set_text(g.message, crlf(message(g.events[g.rows[*row]])));
    }
}

void command(HWND h, UINT id, UINT code, bool from_control) {
    if (from_control) {
        if ((id == kChannelId || id == kLevelId) && code == CBN_SELCHANGE) {
            load();
        } else if (id == kSearchId && code == EN_CHANGE) {
            show();
        }
        return;
    }
    switch (id) {
    case kRefresh: load(); break;
    case kExport: (void)export_log(query()); break;
    case kClear: clear_log(); break;
    case kElevate:
        if (relaunch_elevated(L"")) {
            DestroyWindow(h);
        }
        break;
    default: break;
    }
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        const int width = static_cast<int>(c.cx), height = static_cast<int>(c.cy);
        const int top = px(40), low = height / 3;
        place(g.channel, px(8), px(6), px(380), px(400));
        place(g.level, px(394), px(6), px(190), px(200));
        place(g.search, px(590), px(6), std::max(width - px(598), px(40)), px(26));
        place(g.list, 0, top, width, height - top - low);
        place(g.message, 0, height - low, width, low);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.list);
        return 0;
    case WM_NOTIFY: {
        const auto* n = reinterpret_cast<const NMHDR*>(lp);
        if (n->idFrom == kListId && n->code == LVN_ITEMCHANGED) {
            selection_changed(*reinterpret_cast<const NMLISTVIEW*>(lp));
        }
        return 0;
    }
    case WM_COMMAND:
        command(h, LOWORD(wp), HIWORD(wp), lp != 0);
        return 0;
    case WM_DESTROY:
        g.events.clear();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    apply_configured_language();
    const HWND main = window(L"WinCppEvents", t(Text::ev_title), 900, 620, window_proc);
    load();
    const Key keys[] = {{false, VK_F5, kRefresh}};
    return run(main, keys);
}
