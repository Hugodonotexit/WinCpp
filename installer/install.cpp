#include "install.h"

#include <windows.h>

#include <wincpp/files.h>
#include <wincpp/journal.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>

namespace wincpp::installer {

namespace {

constexpr Component kComponents[] = {
    {L"du", L"wincpp-du.exe", Text::comp_du},
    {L"diskmap", L"wincpp-diskmap.exe", Text::comp_diskmap},
    {L"purge", L"wincpp-purge.exe", Text::comp_purge},
    {L"debloat", L"wincpp-debloat.exe", Text::comp_debloat},
    {L"photo", L"wincpp-photo.exe", Text::comp_photo},
    {L"calc", L"wincpp-calc.exe", Text::comp_calc},
    {L"notepad", L"wincpp-notepad.exe", Text::comp_notepad},
    {L"regedit", L"wincpp-regedit.exe", Text::comp_regedit},
    {L"events", L"wincpp-events.exe", Text::comp_events},
    {L"files", L"wincpp-files.exe", Text::comp_files},
    {L"devices", L"wincpp-devices.exe", Text::comp_devices},
    {L"notify", L"wincpp-notify.exe", Text::comp_notify},
    {L"player", L"wincpp-player.exe", Text::comp_player},
    {L"disks", L"wincpp-disks.exe", Text::comp_disks},
    {L"taskmgr", L"wincpp-taskmgr.exe", Text::comp_taskmgr},
    {L"settings", L"wincpp-settings.exe", Text::comp_settings},
    {L"search", L"wincpp-search.exe", Text::comp_search},
    {L"launcher", L"wincpp-launcher.exe", Text::comp_launcher},
    {L"updates", L"wincpp-installer.exe", Text::comp_updates},
    {L"taskbar", L"wincpp-taskbar.exe", Text::comp_taskbar},
    {L"desktop", L"wincpp-desktop.exe", Text::comp_desktop},
    {L"dock", L"wincpp-dock.exe", Text::comp_dock},
    {L"shell", L"wincpp-shell.exe", Text::comp_shell},
};

/// The index names every file on the drives, so the server answers one user only: the one at the desktop, also
/// when the installer was elevated with another account's password.
std::wstring search_arguments() {
    std::wstring sid = desktop_user_sid();
    if (sid.empty()) {
        sid = current_user_sid();
    }
    return sid.empty() ? std::wstring(L"--serve-all") : L"--serve-all --allow " + sid;
}

Result<void> apply(journal::Journal& journal, const Component& c, const Layout& layout) {
    const std::filesystem::path target = layout.target(c);
    if (const auto r = journal.make_dir(target.parent_path()); !r) {
        return r;
    }
    if (const auto r = journal.put_file(layout.source / c.exe, target); !r) {
        return r;
    }
    // the key's default value: Win+R and `start` find the exe by its name
    if (const auto r = journal.set_reg(layout.app_path_key(c), L"", reg_sz(target.native())); !r) {
        return r;
    }
    if (c.id == L"taskmgr") {
        // Windows starts the "debugger" in place of taskmgr.exe and leaves the system file alone. The journal
        // keeps what was there, so another replacement's value (Process Explorer writes the same one) comes back
        // on uninstall. Last, after the file: with the value set and no exe, Ctrl+Shift+Esc would start nothing.
        return journal.set_reg(layout.task_manager_key(), L"Debugger", reg_sz(L"\"" + target.native() + L"\""));
    }
    if (c.id == L"launcher") {
        // Alt+Space is there from the next sign-in on, for every user
        return journal.set_reg(layout.run_key, Layout::kLauncherRun, reg_sz(L"\"" + target.native() + L"\""));
    }
    if (c.id == L"taskbar") {
        // from the next sign-in on, for every user. Not started here: the command line leaves that to the person
        // at the screen; the installer's window starts it once its installs are through (setup/gui.cpp).
        return journal.set_reg(layout.run_key, Layout::kTaskbarRun, reg_sz(L"\"" + target.native() + L"\" --replace"));
    }
    if (c.id == L"shell") {
        // Explorer is ended by wincpp-shell only once the WinCpp taskbar and desktop are up, so the value is
        // harmless without them. Nothing of Windows' own is changed: a crashed shell is still started again.
        return journal.set_reg(layout.run_key, Layout::kShellRun, reg_sz(L"\"" + target.native() + L"\""));
    }
    if (c.id == L"updates" && layout.live) {
        return journal.add_system_task(tasks::AtLogon{Layout::kUpdateTask, target.native(), L"autoupdate"});
    }
    if (c.id == L"search" && layout.live) {
        return journal.add_system_task(tasks::AtLogon{Layout::kSearchTask, target.native(), search_arguments()});
    }
    return {};
}

/// On the real system a running copy holds its file: end it first, whichever program it is. The task manager
/// stays in the tray, the search card waits for its hotkey, the desktop covers the screen, and the index server
/// runs as a task.
void stop_running(const Component& c, const Layout& layout) {
    if (!layout.live) {
        return;
    }
    if (c.id == L"search") {
        (void)tasks::stop(Layout::kSearchTask);
    }
    if (c.id == L"taskbar") {
        // the bar and its watchdog are one exe, so ending both would leave nobody to bring the Windows taskbar back:
        // the exe is asked to do it, after its other copies are gone
        const std::filesystem::path exe = layout.target(c);
        kill_processes(c.exe);
        for (int i = 0; i < 30 && process_running(c.exe); ++i) {
            Sleep(100);
        }
        std::error_code ec;
        if (std::filesystem::exists(exe, ec)) {
            (void)run_and_wait(exe.native(), L"--restore");
        }
    }
    if (c.id == L"shell") {
        // both copies go first, or one would be ended in the middle of bringing Explorer back; then the exe is
        // asked to start Explorer if no shell runs
        const std::filesystem::path exe = layout.target(c);
        kill_processes(c.exe);
        for (int i = 0; i < 30 && process_running(c.exe); ++i) {
            Sleep(100);
        }
        std::error_code ec;
        if (std::filesystem::exists(exe, ec)) {
            // as the user at the desktop: an Explorer started by this elevated process would run as administrator,
            // and so would every program opened from it
            (void)run_as_desktop_user(L"\"" + exe.native() + L"\" --restore", {}, true);
        }
    }
    if (c.id != L"taskbar" && c.id != L"shell") {
        kill_processes(c.exe); // never this process: the "updates" component is the installer's own exe
        for (int i = 0; i < 30 && process_running(c.exe); ++i) {
            Sleep(100); // the file is free only when the process is gone
        }
    }
}

/// The index server keeps its saved indexes in SYSTEM's own data folder, where no user can plant one. They are
/// not in the journal, so they go here.
void remove_saved_indexes() {
    wchar_t windows[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(windows, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return;
    }
    const std::filesystem::path folder = std::filesystem::path(windows) / L"config" / L"systemprofile" / L"AppData" / L"Local" / L"WinCpp";
    std::error_code ec;
    for (wchar_t drive = L'A'; drive <= L'Z'; ++drive) {
        std::filesystem::remove(folder / (std::wstring(L"search-index-") + drive + L".bin"), ec);
    }
    RemoveDirectoryW(folder.c_str()); // only when empty
}


/// Plays back every journal a program wrote by itself: wincpp-debloat's tweaks-<group>.journal (apps/debloat/rules.h)
/// and the boost-<switch>.journal files of the task manager's Boost page (apps/taskmgr/boostsys.h).
Result<void> undo_own_journals(const Layout& layout, std::wstring_view prefix) {
    std::error_code ec;
    std::vector<std::filesystem::path> found;
    for (const auto& entry : std::filesystem::directory_iterator(layout.root / L"journal", ec)) {
        const std::wstring name = entry.path().filename().native();
        if (name.starts_with(prefix) && name.ends_with(L".journal")) {
            found.push_back(entry.path());
        }
    }
    for (const std::filesystem::path& file : found) {
        auto journal = journal::Journal::open(file);
        if (!journal) {
            return journal.error();
        }
        if (const auto r = journal.value().undo(); !r) {
            return r;
        }
    }
    return {};
}

} // namespace

std::span<const Component> components() noexcept {
    return kComponents;
}

const Component* find_component(std::wstring_view id) noexcept {
    for (const Component& c : kComponents) {
        if (c.id == id) {
            return &c;
        }
    }
    return nullptr;
}

std::filesystem::path Layout::journal(const Component& c) const {
    return root / L"journal" / (std::wstring(c.id) + L".journal");
}

std::filesystem::path Layout::target(const Component& c) const {
    return root / c.id / c.exe;
}

std::wstring Layout::app_path_key(const Component& c) const {
    return app_paths + L'\\' + std::wstring(c.exe);
}

std::wstring Layout::task_manager_key() const {
    return exe_options + L"\\taskmgr.exe";
}

Layout system_layout() {
    return Layout{exe_path().parent_path(), install_root(), LR"(HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths)",
        LR"(HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options)",
        LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\Shell Extensions\Blocked)", LR"(HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Run)", true};
}

std::vector<std::wstring> plan(const Component& c, const Layout& layout) {
    const std::filesystem::path target = layout.target(c);
    std::vector<std::wstring> steps = {
        tf<Text::inst_step_dir>(target.parent_path().native()),
        tf<Text::inst_step_file>((layout.source / c.exe).native(), target.native()),
        tf<Text::inst_step_reg>(layout.app_path_key(c)),
    };
    if (c.id == L"taskmgr") {
        steps.push_back(tf<Text::inst_step_reg>(layout.task_manager_key() + L"\\Debugger"));
        steps.emplace_back(t(Text::inst_step_taskmgr));
    }
    if (c.id == L"launcher") {
        steps.push_back(tf<Text::inst_step_reg>(layout.run_key + L'\\' + Layout::kLauncherRun));
        steps.emplace_back(t(Text::inst_step_launcher));
    }
    if (c.id == L"taskbar") {
        steps.push_back(tf<Text::inst_step_reg>(layout.run_key + L'\\' + Layout::kTaskbarRun));
        steps.emplace_back(t(Text::inst_step_taskbar));
    }
    if (c.id == L"shell") {
        steps.push_back(tf<Text::inst_step_reg>(layout.run_key + L'\\' + Layout::kShellRun));
        steps.emplace_back(t(Text::inst_step_shell));
    }
    if (c.id == L"updates") {
        steps.push_back(tf<Text::inst_step_update_task>(Layout::kUpdateTask));
    }
    if (c.id == L"search") {
        steps.push_back(tf<Text::inst_step_task>(Layout::kSearchTask));
    }
    return steps;
}

bool is_installed(const Component& c, const Layout& layout) {
    std::error_code ec;
    return std::filesystem::exists(layout.journal(c), ec);
}

Result<void> install(const Component& c, const Layout& layout) {
    const std::filesystem::path source = layout.source / c.exe;
    std::error_code ec;
    if (!std::filesystem::exists(source, ec)) {
        return Error{tf<Text::inst_missing_source>(source.native())};
    }
    const bool first = !is_installed(c, layout);
    auto journal = journal::Journal::open(layout.journal(c));
    if (!journal) {
        return journal.error();
    }
    stop_running(c, layout);
    const auto done = apply(journal.value(), c, layout);
    if (!done && first) {
        (void)uninstall(c, layout); // put back what was changed before the failure; the first error is the one to report
    }
    if (done && layout.live && c.id == L"search") {
        (void)tasks::run(Layout::kSearchTask); // search works at once, not only after the next sign-in
    }
    return done;
}

/// The right-click menu entries switched off in wincpp-settings come back: its values carry the data "WinCpp"
/// (kBlockedMark in apps/settings/setmenu.h). The user's own blocks stay. Only for the user who uninstalls.
Result<void> unblock_menu_entries(const Layout& layout) {
    const auto names = reg_value_names(layout.blocked_menu);
    if (!names) {
        return names.error();
    }
    for (const std::wstring& name : names.value()) {
        const auto value = reg_read(layout.blocked_menu, name);
        if (value && value.value() && reg_as_string(*value.value()) == std::optional<std::wstring>(L"WinCpp")) {
            if (const auto r = reg_delete_value(layout.blocked_menu, name); !r) {
                return r;
            }
        }
    }
    return {};
}

Result<void> uninstall(const Component& c, const Layout& layout) {
    if (!is_installed(c, layout)) {
        return Error{tf<Text::inst_not_installed>(c.id)};
    }
    if (c.id == L"settings") {
        if (const auto r = unblock_menu_entries(layout); !r) {
            return r;
        }
    }
    if (c.id == L"debloat") {
        // what the program changed goes back before the program does: without it nobody could undo its tweaks
        if (const auto r = undo_own_journals(layout, L"tweaks-"); !r) {
            return r;
        }
    }
    if (c.id == L"taskmgr") {
        // the Boost page's switches: the blocked shell processes and the memory watch's task. What a profile
        // stopped comes back at the next start of Windows, so its note only goes away
        if (const auto r = undo_own_journals(layout, L"boost-"); !r) {
            return r;
        }
        std::error_code ec;
        std::filesystem::remove(layout.root / L"journal" / L"boost-profile.txt", ec);
    }
    auto journal = journal::Journal::open(layout.journal(c));
    if (!journal) {
        return journal.error();
    }
    stop_running(c, layout);
    if (const auto r = journal.value().undo(); !r) {
        return r;
    }
    if (layout.live && c.id == L"search") {
        remove_saved_indexes();
    }
    RemoveDirectoryW(layout.root.c_str()); // only when nothing else of WinCpp is left
    return {};
}

std::optional<std::filesystem::path> winrust_dir(const std::filesystem::path& program_files) {
    std::filesystem::path dir = program_files / L"WinRust";
    std::error_code ec;
    if (std::filesystem::is_directory(dir, ec) && !std::filesystem::is_empty(dir, ec) && !ec) {
        return dir;
    }
    return std::nullopt;
}

} // namespace wincpp::installer
