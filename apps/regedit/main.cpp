// wincpp-regedit: keys on the left, values on the right.
// Every change asks or takes explicit input; every delete and rename is backed up to a .reg file first, and without
// the backup nothing is removed. HKLM needs administrator rights (the File menu restarts elevated).
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/history.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include "reg.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace re = wincpp::regedit;

namespace {

// control ids
constexpr UINT kPathId = 1, kTreeId = 2, kListId = 3, kBackId = 4, kForwardId = 5;
// commands
enum Command : UINT {
    kElevate = 1001, kRefresh, kImport, kExport, kModify, kDelete, kRename, kPermissions, kFind, kFindNext, kStop,
    kNewKey, kNewString, kNewDword, kNewQword, kNewMulti, kNewExpand, kNewBinary, kBack, kForward,
};
constexpr UINT kFound = WM_APP + 1; // the search thread is done; lParam owns a Found

struct Found {
    re::Search search;
    std::optional<re::Hit> hit;
};

struct State {
    HWND main = nullptr, tree = nullptr, list = nullptr, path = nullptr, back = nullptr, forward = nullptr;
    History<std::wstring> history; // the keys that were selected
    bool stepping = false;         // on the way to one of them: not a new place
    std::vector<re::Value> shown; // the rows of the list
    std::optional<re::Search> search;
    std::wstring needle;
    bool busy = false;
};
State g; // one window, one thread; the search thread touches none of it
std::atomic<bool> g_stop{false};

/// The full path of a tree node; the labels are the key names, so no side table is kept.
std::wstring path_of(HTREEITEM item) {
    std::wstring out;
    for (; item != nullptr; item = tree_next(g.tree, TVGN_PARENT, item)) {
        out = out.empty() ? node_text(g.tree, item) : node_text(g.tree, item) + L"\\" + out;
    }
    return out;
}

HTREEITEM current_item() {
    return tree_next(g.tree, TVGN_CARET, nullptr);
}

void fill_children(HTREEITEM item) {
    if (tree_next(g.tree, TVGN_CHILD, item) != nullptr) {
        return;
    }
    for (const std::wstring& name : re::subkeys(path_of(item))) {
        add_node(g.tree, item, name, 0, true); // shortcut: every key shows [+]; asking each one for subkeys is slow
    }
}

void show_values() {
    const HTREEITEM item = current_item();
    const std::wstring path = path_of(item);
    set_text(g.path, path);
    clear_list(g.list);
    g.shown = item == nullptr ? std::vector<re::Value>() : re::values(path);
    SendMessageW(g.list, WM_SETREDRAW, FALSE, 0);
    for (const re::Value& value : g.shown) {
        std::wstring data = re::show(value.type, value.data).substr(0, 300);
        if (value.type == REG_MULTI_SZ) {
            for (wchar_t& c : data) {
                if (c == L'|') {
                    c = L' ';
                }
            }
        }
        const std::wstring cells[] = {value.name.empty() ? std::wstring(t(Text::re_default)) : value.name, std::wstring(re::type_name(value.type)), data};
        add_row(g.list, cells);
    }
    SendMessageW(g.list, WM_SETREDRAW, TRUE, 0);
}

const re::Value* selected_value() {
    const auto row = selected_row(g.list);
    return row && *row < g.shown.size() ? &g.shown[*row] : nullptr;
}

bool value_exists(std::wstring_view name) {
    for (const re::Value& value : g.shown) {
        if (iequals(value.name, name)) {
            return true;
        }
    }
    return false;
}

/// The keys after and below the selected one, in the order the search visits them (next one last).
std::vector<std::wstring> rest_of_registry() {
    std::vector<std::wstring> ahead;
    HTREEITEM item = current_item();
    if (item == nullptr) {
        for (auto root = re::roots().rbegin(); root != re::roots().rend(); ++root) {
            ahead.emplace_back(*root);
        }
        return ahead;
    }
    ahead.push_back(path_of(item));
    for (;;) {
        const HTREEITEM parent = tree_next(g.tree, TVGN_PARENT, item);
        for (HTREEITEM c = tree_next(g.tree, TVGN_NEXT, item); c != nullptr; c = tree_next(g.tree, TVGN_NEXT, c)) {
            ahead.push_back(path_of(c));
        }
        if (parent == nullptr) {
            break;
        }
        item = parent;
    }
    std::reverse(ahead.begin(), ahead.end());
    return ahead;
}

void find(bool ask) {
    if (g.busy) {
        return;
    }
    if (ask || !g.search) {
        auto needle = prompt(g.main, t(Text::re_find_title), g.needle);
        if (!needle || needle->empty()) {
            return;
        }
        g.needle = *needle;
        g.search.emplace(g.needle, rest_of_registry());
    }
    auto job = std::make_unique<Found>(Found{std::move(*g.search), std::nullopt});
    g.search.reset();
    g.busy = true;
    g_stop = false;
    set_text(g.path, t(Text::re_searching));
    const HWND window = g.main;
    std::thread([window, job = std::move(job)]() mutable {
        const auto shown_values = [](const std::wstring& path) {
            std::vector<std::pair<std::wstring, std::wstring>> out;
            for (re::Value& value : re::values(path)) {
                out.emplace_back(std::move(value.name), re::show(value.type, value.data));
            }
            return out;
        };
        job->hit = job->search.step([](const std::wstring& path) { return re::subkeys(path); }, shown_values, g_stop);
        Found* raw = job.release();
        if (!PostMessageW(window, kFound, 0, reinterpret_cast<LPARAM>(raw))) {
            delete raw; // the window is gone; nobody else will free it  NOLINT(cppcoreguidelines-owning-memory)
        }
    }).detach();
}

void show_steps() {
    EnableWindow(g.back, g.history.can_back());
    EnableWindow(g.forward, g.history.can_forward());
}

/// Opens the tree down to `path` and selects the value in the list.
void go_to(std::wstring_view path, const std::optional<std::wstring>& value) {
    HTREEITEM item = nullptr;
    while (!path.empty()) {
        const std::size_t slash = path.find(L'\\');
        const std::wstring_view part = path.substr(0, slash);
        path = slash == std::wstring_view::npos ? std::wstring_view() : path.substr(slash + 1);
        if (item != nullptr) {
            fill_children(item);
            expand_node(g.tree, item);
        }
        HTREEITEM c = tree_next(g.tree, item == nullptr ? TVGN_ROOT : TVGN_CHILD, item);
        while (c != nullptr && !iequals(node_text(g.tree, c), part)) {
            c = tree_next(g.tree, TVGN_NEXT, c);
        }
        if (c == nullptr) {
            break;
        }
        item = c;
    }
    SendMessageW(g.tree, TVM_SELECTITEM, TVGN_CARET, reinterpret_cast<LPARAM>(item));
    show_values();
    if (value) {
        for (std::size_t i = 0; i < g.shown.size(); ++i) {
            if (g.shown[i].name == *value) {
                select_row(g.list, i);
                SetFocus(g.list);
                return;
            }
        }
    }
    SetFocus(g.tree);
}

/// To the key selected before, or after. A key deleted meanwhile leads to the nearest one above it.
void step(bool forward) {
    if (forward ? g.history.forward() : g.history.back()) {
        g.stepping = true;
        go_to(g.history.current(), std::nullopt);
        g.stepping = false;
        show_steps();
    }
}

void search_done(Found* raw) {
    const std::unique_ptr<Found> found(raw);
    g.busy = false;
    if (found->hit) {
        g.search = std::move(found->search);
        go_to(found->hit->first, found->hit->second);
        return;
    }
    // stopped: keep the place for "find next"; finished: forget it
    const bool stopped = g_stop;
    if (stopped) {
        g.search = std::move(found->search);
    }
    show_values();
    if (!stopped) {
        info(g.main, t(Text::re_search_done));
    }
}

/// The copy that every delete and rename needs first. False = say so and change nothing.
bool backed_up(std::wstring_view path) {
    if (re::backup(path)) {
        return true;
    }
    info(g.main, t(Text::re_backup_failed));
    return false;
}

void done(LSTATUS e, std::wstring_view path) {
    if (e == ERROR_SUCCESS) {
        show_values();
    } else {
        os_error(g.main, path, static_cast<unsigned long>(e));
    }
}

void export_key() {
    const HTREEITEM item = current_item();
    if (item == nullptr) {
        return;
    }
    auto file = save_file(g.main, {}, L"*.reg|*.reg|");
    if (!file) {
        return;
    }
    if (!file->has_extension()) {
        file->replace_extension(L".reg");
    }
    if (!re::export_key(path_of(item), *file)) {
        info(g.main, t(Text::re_export_failed));
    }
}

void import_file() {
    const auto file = open_file(g.main, L"*.reg|*.reg|");
    if (!file || !confirm(g.main, tf<Text::re_import_ask>(file->native()))) {
        return;
    }
    if (re::import_file(*file)) {
        info(g.main, t(Text::re_imported));
        show_values();
    } else {
        info(g.main, t(Text::re_import_failed));
    }
}

void rename() {
    const HTREEITEM item = current_item();
    if (item == nullptr) {
        return;
    }
    const std::wstring path = path_of(item);
    if (GetFocus() == g.list) {
        const re::Value* chosen = selected_value();
        if (chosen == nullptr) {
            return;
        }
        const re::Value old = *chosen;
        const auto name = prompt(g.main, t(Text::re_value_name), old.name);
        if (!name || iequals(*name, old.name)) {
            return;
        }
        if (value_exists(*name)) {
            info(g.main, t(Text::re_value_exists));
            return;
        }
        if (backed_up(path)) {
            done(re::rename_value(path, old, *name), path);
        }
        return;
    }
    if (!re::may_remove(path)) {
        info(g.main, t(Text::re_cannot_rename));
        return;
    }
    const std::wstring old(re::leaf(path));
    const auto name = prompt(g.main, t(Text::re_key_name), old);
    if (!name || !re::valid_key_name(*name) || *name == old || !backed_up(path)) {
        return;
    }
    const LSTATUS e = re::rename_key(path, *name);
    if (e == ERROR_SUCCESS) {
        set_node_text(g.tree, item, *name);
    }
    done(e, path);
}

void edit_value() {
    const re::Value* chosen = selected_value();
    if (chosen == nullptr) {
        return;
    }
    const re::Value value = *chosen;
    const std::wstring path = path_of(current_item());
    const std::wstring title = (value.name.empty() ? std::wstring(L"@") : value.name) + L" (" + std::wstring(re::type_name(value.type)) + L")";
    const auto typed = prompt(g.main, title, re::show(value.type, value.data));
    if (!typed) {
        return;
    }
    if (const auto data = re::parse(value.type, *typed)) {
        done(re::set_value(path, value.name, value.type, *data), path);
    } else {
        info(g.main, t(Text::re_not_of_type));
    }
}

void new_value(DWORD type) {
    const HTREEITEM item = current_item();
    if (item == nullptr) {
        return;
    }
    const auto name = prompt(g.main, t(Text::re_value_name), L"");
    if (!name) {
        return;
    }
    if (value_exists(*name)) { // never overwrite by accident
        info(g.main, t(Text::re_value_exists));
        return;
    }
    const std::wstring path = path_of(item);
    done(re::set_value(path, *name, type, re::empty_value(type)), path);
}

void remove() {
    const HTREEITEM item = current_item();
    if (item == nullptr) {
        return;
    }
    const std::wstring path = path_of(item);
    if (GetFocus() == g.list) {
        const re::Value* chosen = selected_value();
        if (chosen == nullptr) {
            return;
        }
        const std::wstring name = chosen->name;
        if (confirm(g.main, tf<Text::re_delete_value>(name.empty() ? std::wstring(t(Text::re_default)) : name)) && backed_up(path)) {
            done(re::delete_value(path, name), path);
        }
        return;
    }
    if (!re::may_remove(path)) {
        info(g.main, t(Text::re_cannot_delete));
        return;
    }
    if (confirm(g.main, tf<Text::re_delete_key>(path)) && backed_up(path)) {
        const LSTATUS e = re::delete_key(path);
        if (e == ERROR_SUCCESS) {
            SendMessageW(g.tree, TVM_DELETEITEM, 0, reinterpret_cast<LPARAM>(item));
        } else {
            os_error(g.main, path, static_cast<unsigned long>(e));
        }
    }
}

void new_key() {
    const HTREEITEM item = current_item();
    if (item == nullptr) {
        return;
    }
    const auto name = prompt(g.main, t(Text::re_key_name), L"");
    if (!name || !re::valid_key_name(*name)) {
        return;
    }
    const std::wstring path = path_of(item);
    bool created = false;
    const LSTATUS e = re::create_key(path, *name, created);
    if (e != ERROR_SUCCESS) {
        os_error(g.main, path, static_cast<unsigned long>(e));
        return;
    }
    if (!created) {
        info(g.main, t(Text::re_key_exists));
        return;
    }
    expand_node(g.tree, item); // a node that was not filled yet fills itself, the new key included
    HTREEITEM c = tree_next(g.tree, TVGN_CHILD, item);
    while (c != nullptr && !iequals(node_text(g.tree, c), *name)) {
        c = tree_next(g.tree, TVGN_NEXT, c);
    }
    if (c == nullptr) {
        add_node(g.tree, item, *name, 0, true);
        expand_node(g.tree, item);
    }
}

/// Shows who may do what with the key, then offers to grant or remove one account.
void permissions() {
    const HTREEITEM item = current_item();
    if (item == nullptr) {
        return;
    }
    const std::wstring path = path_of(item);
    std::wstring list_text;
    if (const LSTATUS e = re::list_permissions(path, list_text); e != ERROR_SUCCESS) {
        os_error(g.main, path, static_cast<unsigned long>(e));
        return;
    }
    if (!confirm(g.main, tf<Text::re_perm_change>(path, list_text))) {
        return;
    }
    const auto account = prompt(g.main, t(Text::re_perm_account), L"");
    if (!account || account->empty()) {
        return;
    }
    const auto choice = prompt(g.main, t(Text::re_perm_rights), L"r");
    if (!choice) {
        return;
    }
    const std::optional<re::Grant> grant = *choice == L"r" ? std::optional(re::Grant::read) : *choice == L"f" ? std::optional(re::Grant::full) :
                                           *choice == L"-" ? std::optional(re::Grant::remove) : std::nullopt;
    if (!grant || !confirm(g.main, tf<Text::re_perm_ask>(*account, path))) {
        return;
    }
    if (const LSTATUS e = re::change_permissions(path, *account, *grant); e != ERROR_SUCCESS) {
        os_error(g.main, path, static_cast<unsigned long>(e));
        return;
    }
    std::wstring after;
    if (re::list_permissions(path, after) == ERROR_SUCCESS) {
        info(g.main, after);
    }
}

void refresh() {
    const HTREEITEM item = current_item();
    if (item != nullptr && tree_next(g.tree, TVGN_CHILD, item) != nullptr) {
        for (HTREEITEM c = tree_next(g.tree, TVGN_CHILD, item); c != nullptr; c = tree_next(g.tree, TVGN_CHILD, item)) {
            SendMessageW(g.tree, TVM_DELETEITEM, 0, reinterpret_cast<LPARAM>(c));
        }
        fill_children(item);
    }
    show_values();
}

void command(UINT id) {
    if (g.busy && id != kStop) {
        return; // the tree must not change under a running search's feet
    }
    switch (id) {
    case kElevate:
        if (relaunch_elevated(L"")) {
            DestroyWindow(g.main);
        }
        break;
    case kRefresh: refresh(); break;
    case kImport: import_file(); break;
    case kExport: export_key(); break;
    case kModify: edit_value(); break;
    case kDelete: remove(); break;
    case kRename: rename(); break;
    case kPermissions: permissions(); break;
    case kFind: find(true); break;
    case kFindNext: find(false); break;
    case kStop: g_stop = true; break;
    case kNewKey: new_key(); break;
    case kNewString: new_value(REG_SZ); break;
    case kNewDword: new_value(REG_DWORD); break;
    case kNewQword: new_value(REG_QWORD); break;
    case kNewMulti: new_value(REG_MULTI_SZ); break;
    case kNewExpand: new_value(REG_EXPAND_SZ); break;
    case kNewBinary: new_value(REG_BINARY); break;
    case kBack: step(false); break;
    case kForward: step(true); break;
    default: break;
    }
}

void create(HWND h) {
    g.main = h;
    g.path = ctl(h, L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kPathId);
    g.back = ctl(h, L"BUTTON", L"\x2190", WS_TABSTOP, 0, kBackId);
    g.forward = ctl(h, L"BUTTON", L"\x2192", WS_TABSTOP, 0, kForwardId);
    set_kind(g.back, Kind::flat);
    set_kind(g.forward, Kind::flat);
    set_tip(g.back, t(Text::fm_m_back));
    set_tip(g.forward, t(Text::fm_m_forward));
    show_steps();
    g.tree = tree(h, kTreeId);
    const Column columns[] = {{std::wstring(t(Text::re_col_name)), 200}, {std::wstring(t(Text::re_col_type)), 130}, {std::wstring(t(Text::re_col_data)), 420}};
    g.list = list(h, kListId, columns);
    for (const std::wstring_view root : re::roots()) {
        add_node(g.tree, nullptr, root, 0, true);
    }
    const auto item = [](UINT id, Text name, const wchar_t* key = L"") { return MenuItem{id, std::wstring(t(name)) + key}; };
    const Menu menus[] = {
        {std::wstring(t(Text::re_file)), {item(kElevate, Text::re_elevate), item(kRefresh, Text::re_refresh, L"\tF5"), {0, L""}, item(kImport, Text::re_import),
            item(kExport, Text::re_export)}},
        {std::wstring(t(Text::re_edit)), {item(kModify, Text::re_modify, L"\tEnter"), item(kDelete, Text::re_delete, L"\tDel"), item(kRename, Text::re_rename, L"\tF2"),
            item(kPermissions, Text::re_permissions), {0, L""}, item(kFind, Text::re_find, L"\tCtrl+F"), item(kFindNext, Text::re_find_next, L"\tF3"), {0, L""},
            item(kBack, Text::fm_m_back, L"\tAlt+Left"), item(kForward, Text::fm_m_forward, L"\tAlt+Right")}},
        {std::wstring(t(Text::re_new)), {item(kNewKey, Text::re_new_key), {0, L""}, item(kNewString, Text::re_new_string), item(kNewDword, Text::re_new_dword),
            item(kNewQword, Text::re_new_qword), item(kNewMulti, Text::re_new_multi), item(kNewExpand, Text::re_new_expand), item(kNewBinary, Text::re_new_binary)}},
    };
    set_menu(h, menus);
}

LRESULT notify(const NMHDR* n, LPARAM lp) {
    if (g.busy) {
        return 0;
    }
    if (n->idFrom == kTreeId && n->code == TVN_SELCHANGEDW) {
        show_values();
        if (!g.stepping && current_item() != nullptr) {
            if (g.history.current().empty()) {
                g.history = History<std::wstring>(path_of(current_item())); // the first key: nothing lies before it
            }
            g.history.go(path_of(current_item()));
            show_steps();
        }
    } else if (n->idFrom == kTreeId && n->code == TVN_ITEMEXPANDINGW) {
        const auto* change = reinterpret_cast<const NMTREEVIEWW*>(lp);
        if (change->action == TVE_EXPAND) {
            fill_children(change->itemNew.hItem);
        }
    } else if (n->idFrom == kListId && n->code == NM_DBLCLK) {
        edit_value();
    } else if (n->idFrom == kListId && n->code == LVN_KEYDOWN) {
        const WORD key = reinterpret_cast<const NMLVKEYDOWN*>(lp)->wVKey;
        if (key == VK_DELETE) {
            remove();
        } else if (key == VK_RETURN) {
            edit_value();
        }
    } else if (n->idFrom == kTreeId && n->code == TVN_KEYDOWN && reinterpret_cast<const NMTVKEYDOWN*>(lp)->wVKey == VK_DELETE) {
        remove();
    }
    return 0;
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        const int top = px(32), left = c.cx / 3, button = px(36);
        place(g.back, px(2), px(2), button, top - px(4));
        place(g.forward, px(2) + button, px(2), button, top - px(4));
        place(g.path, px(8) + 2 * button, px(3), std::max(static_cast<int>(c.cx) - px(12) - 2 * button, px(40)), top - px(6));
        place(g.tree, 0, top, left, c.cy - top);
        place(g.list, left, top, c.cx - left, c.cy - top);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.tree);
        return 0;
    case WM_NOTIFY:
        return notify(reinterpret_cast<const NMHDR*>(lp), lp);
    case WM_COMMAND:
        // menu and keys, and the two arrows: the path field sends WM_COMMAND too
        if (lp == 0) {
            command(LOWORD(wp));
        } else if ((LOWORD(wp) == kBackId || LOWORD(wp) == kForwardId) && HIWORD(wp) == BN_CLICKED) {
            command(LOWORD(wp) == kBackId ? kBack : kForward);
        }
        return 0;
    case WM_APPCOMMAND: // a mouse's thumb buttons and a keyboard's browser keys
        if (const UINT asked = GET_APPCOMMAND_LPARAM(lp); asked == APPCOMMAND_BROWSER_BACKWARD || asked == APPCOMMAND_BROWSER_FORWARD) {
            command(asked == APPCOMMAND_BROWSER_BACKWARD ? kBack : kForward);
            return TRUE;
        }
        return DefWindowProcW(h, msg, wp, lp);
    case kFound:
        search_done(reinterpret_cast<Found*>(lp));
        return 0;
    case WM_DESTROY:
        g_stop = true; // a search still running ends at its next key; its result finds no window and frees itself
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    apply_configured_language();
    const HWND main = window(L"WinCppRegedit", t(Text::re_title), 960, 600, window_proc);
    const Key keys[] = {{false, VK_F5, kRefresh}, {true, 'F', kFind}, {false, VK_F3, kFindNext}, {false, VK_ESCAPE, kStop}, {false, VK_F2, kRename},
        {false, VK_LEFT, kBack, true}, {false, VK_RIGHT, kForward, true}};
    return run(main, keys);
}
