// "wincpp-launcher --mods": the mods of the folder with their state, the user's "allow", and the reviewed catalogue.
#include <algorithm>
#include <string>
#include <vector>

#include <windows.h>

#include <shellapi.h>

#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include "modhost.h"
#include "modreview.h"

namespace wincpp::launcher::modhost {

namespace {

using namespace wincpp::ui;

enum : UINT { kList = 100, kAllow = 200, kWithdraw, kInstall, kFolder, kRefresh };

struct Row {
    std::string file, sha; // sha empty: in the catalogue only
    mods::Head head;
    mods::Review review = mods::Review::unreviewed;
    bool allowed = false;
};

struct {
    HWND list = nullptr;
    std::vector<Row> rows;
    modreview::State state;
} w;

std::wstring joined(const std::vector<std::string>& parts) {
    std::string out;
    for (const std::string& part : parts) {
        out += (out.empty() ? "" : ", ") + part;
    }
    return to_wide(out);
}

Text state_of(const Row& row) {
    return row.sha.empty() ? Text::mods_s_available
        : row.review == mods::Review::reviewed ? Text::mods_s_reviewed
        : row.head.permissions.empty() ? (row.review == mods::Review::changed ? Text::mods_s_changed : Text::mods_s_plain)
        : row.allowed ? Text::mods_s_allowed
        : Text::mods_s_blocked;
}

void reload() {
    const std::filesystem::path folder = mods_folder();
    w.state = modreview::load(folder);
    w.rows.clear();
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string file = to_utf8(it->path().filename().native());
        if (!it->is_regular_file(ec) || !mods::mod_name(file)) {
            continue;
        }
        const auto source = read_file(it->path());
        if (!source || !source.value()) {
            continue;
        }
        Row row{file, modreview::sha_of(*source.value()), mods::parse_head(*source.value())};
        row.review = mods::review_of(w.state.reviewed, file, row.sha);
        row.allowed = modreview::is_allowed(w.state, file, row.sha);
        w.rows.push_back(std::move(row));
    }
    for (const auto& [file, sha] : w.state.reviewed) {
        if (std::none_of(w.rows.begin(), w.rows.end(), [&file = file](const Row& row) { return mods::review_of({{file, std::string()}}, row.file, {}) != mods::Review::unreviewed; })) {
            w.rows.push_back({file, {}, {}});
        }
    }
    std::sort(w.rows.begin(), w.rows.end(), [](const Row& a, const Row& b) { return a.sha.empty() != b.sha.empty() ? !a.sha.empty() : a.file < b.file; });
    clear_list(w.list);
    for (const Row& row : w.rows) {
        const std::wstring cells[] = {to_wide(row.head.name.empty() ? row.file : row.head.name + " (" + row.file + ")"), std::wstring(t(state_of(row))), joined(row.head.permissions),
            to_wide(row.head.description)};
        add_row(w.list, cells);
    }
}

void report(HWND h, const Result<void>& done) {
    if (!done) {
        info(h, done.error().message);
        return;
    }
    reload();
    info(h, t(Text::mods_done));
}

void command(HWND h, UINT id) {
    if (id == kFolder) {
        std::error_code ec;
        std::filesystem::create_directories(mods_folder(), ec);
        ShellExecuteW(h, L"open", mods_folder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (id == kRefresh) {
        report(h, modreview::refresh(mods_folder()));
        return;
    }
    const auto at = selected_row(w.list);
    if (!at || *at >= w.rows.size()) {
        info(h, t(Text::mods_pick));
        return;
    }
    const Row row = w.rows[*at];
    if (id == kAllow) {
        if (row.sha.empty() || row.head.permissions.empty() || row.review == mods::Review::reviewed) {
            info(h, t(Text::mods_nothing_to_allow));
        } else if (confirm(h, tf<Text::mods_allow_ask>(to_wide(row.file), joined(row.head.permissions)))) {
            report(h, modreview::allow(mods_folder(), row.file, row.sha));
        }
    } else if (id == kWithdraw) {
        report(h, modreview::withdraw(mods_folder(), row.file));
    } else if (id == kInstall) {
        if (w.state.reviewed.find(row.file) == w.state.reviewed.end()) {
            info(h, t(Text::mods_not_listed));
        } else {
            report(h, modreview::install(mods_folder(), w.state, row.file));
        }
    }
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE: {
        const SIZE c = client(h);
        place(w.list, 0, 0, c.cx, c.cy);
        return 0;
    }
    case WM_COMMAND:
        command(h, LOWORD(wp));
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int show_mods_window() {
    const HWND main = window(L"WinCppMods", t(Text::mods_title), 900, 420, proc);
    if (main == nullptr) {
        return 1;
    }
    hook_theme(main);
    const Menu menus[] = {{std::wstring(t(Text::mods_m_mod)),
        {{kAllow, std::wstring(t(Text::mods_m_allow))}, {kWithdraw, std::wstring(t(Text::mods_m_withdraw))}, {0, {}}, {kInstall, std::wstring(t(Text::mods_m_install))},
            {kRefresh, std::wstring(t(Text::mods_m_refresh))}, {0, {}}, {kFolder, std::wstring(t(Text::mods_m_folder))}}}};
    set_menu(main, menus);
    const Column columns[] = {{std::wstring(t(Text::mods_c_name)), 250}, {std::wstring(t(Text::mods_c_state)), 230}, {std::wstring(t(Text::mods_c_asks)), 110}, {std::wstring(t(Text::mods_c_about)), 280}};
    w.list = list(main, kList, columns);
    attach_theme(main);
    reload();
    const SIZE c = client(main);
    place(w.list, 0, 0, c.cx, c.cy);
    ShowWindow(main, SW_SHOW);
    return ui::run(main);
}

} // namespace wincpp::launcher::modhost
