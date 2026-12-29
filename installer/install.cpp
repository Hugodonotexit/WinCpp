#include "install.h"

#include <windows.h>

#include <shlobj.h>
#include <shlwapi.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/journal.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/services.h>
#include <wincpp/together.h>
#include <wincpp/utf16.h>

namespace wincpp::installer {

namespace {

constexpr Component kComponents[] = {
    {L"du", L"wincpp-du.exe", Text::comp_du},
    {L"diskmap", L"wincpp-diskmap.exe", Text::comp_diskmap},
    {L"purge", L"wincpp-purge.exe", Text::comp_purge},
    {L"debloat", L"wincpp-debloat.exe", Text::comp_debloat},
    {L"gamerecording", L"", Text::comp_gamerecording},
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
    {L"panel", L"wincpp-panel.exe", Text::comp_panel},
    {L"clip", L"wincpp-clip.exe", Text::comp_clip},
    {L"snip", L"wincpp-snip.exe", Text::comp_snip},
    {L"snap", L"wincpp-snap.exe", Text::comp_snap},
    {L"switch", L"wincpp-switch.exe", Text::comp_switch},
    {L"volume", L"wincpp-volume.exe", Text::comp_volume},
    {L"ext", L"wincpp-ext.exe", Text::comp_ext},
    {L"openwith", L"wincpp-openwith.exe", Text::comp_openwith},
    {L"updates", L"wincpp-installer.exe", Text::comp_updates},
    {L"taskbar", L"wincpp-taskbar.exe", Text::comp_taskbar},
    {L"windowsstart", L"", Text::comp_windowsstart}, // after the taskbar: it needs that one's Start menu
    {L"windowssearch", L"", Text::comp_windowssearch},
    {L"desktop", L"wincpp-desktop.exe", Text::comp_desktop},
    {L"dock", L"wincpp-dock.exe", Text::comp_dock},
    {L"shell", L"wincpp-shell.exe", Text::comp_shell},
};

constexpr Component kRetired[] = {
    {L"launcher", L"wincpp-launcher.exe", Text::comp_launcher}, // the Alt+Space card, up to 0.2.5
};

/// The programs somebody opens from Start, and what their shortcut is called there.
constexpr std::pair<std::wstring_view, Text> kTitles[] = {
    {L"diskmap", Text::diskmap_title}, {L"photo", Text::photo_title}, {L"calc", Text::calc_title}, {L"notepad", Text::np_title},
    {L"regedit", Text::re_title}, {L"events", Text::ev_title}, {L"files", Text::fm_title}, {L"devices", Text::dev_title},
    {L"player", Text::pl_title}, {L"disks", Text::dk_title}, {L"taskmgr", Text::tm_title}, {L"settings", Text::set_title},
    {L"dock", Text::dock_title}, {L"snip", Text::snip_title},
};

/// Writes a shortcut to `target` at `file`.
Result<void> write_shortcut(const std::filesystem::path& file, const std::filesystem::path& target) {
    // the thread may have COM already, in either mode (the installer's worker has the other one for the restore
    // point): then it is used as it is, and only what was opened here is closed again
    const HRESULT opened = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto close = wil::scope_exit([opened] {
        if (SUCCEEDED(opened)) {
            CoUninitialize();
        }
    });
    wil::com_ptr_nothrow<IShellLinkW> link;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (SUCCEEDED(hr)) {
        hr = link->SetPath(target.c_str());
    }
    if (SUCCEEDED(hr)) {
        hr = link->SetWorkingDirectory(target.parent_path().c_str());
    }
    wil::com_ptr_nothrow<IPersistFile> saved;
    if (SUCCEEDED(hr)) {
        hr = link->QueryInterface(IID_PPV_ARGS(&saved));
    }
    if (SUCCEEDED(hr)) {
        hr = saved->Save(file.c_str(), TRUE);
    }
    return SUCCEEDED(hr) ? Result<void>{} : io_error(file.native(), static_cast<DWORD>(hr));
}

/// Start lists the Start menu's shortcuts: without one a program is not found there, and
/// Windows' program of the same name is. Made beside the journal first, so that the journal copies it into place
/// and takes it away again on uninstall.
Result<void> add_shortcut(journal::Journal& journal, const Component& c, const Layout& layout, const std::filesystem::path& target) {
    const auto shortcut = layout.shortcut(c);
    if (!shortcut) {
        return {};
    }
    const std::filesystem::path made = layout.journal(c).parent_path() / (std::wstring(c.id) + L".lnk");
    std::error_code ec;
    std::filesystem::create_directories(made.parent_path(), ec);
    if (const auto r = write_shortcut(made, target); !r) {
        return r;
    }
    const auto gone = wil::scope_exit([&made] { DeleteFileW(made.c_str()); });
    if (const auto r = journal.make_dir(shortcut->parent_path()); !r) {
        return r;
    }
    return journal.put_file(made, *shortcut);
}

/// The index names every file on the drives, so the server answers one user only: the one at the desktop, also
/// when the installer was elevated with another account's password.
std::wstring search_arguments() {
    std::wstring sid = desktop_user_sid();
    if (sid.empty()) {
        sid = current_user_sid();
    }
    return sid.empty() ? std::wstring(L"--serve-all") : L"--serve-all --allow " + sid;
}

/// Versions up to 0.2.1 started these programs from the `Run` list, which Windows comes to only when Explorer is
/// through with its own start. A value that still holds exactly what they wrote goes; anything else under the
/// name is somebody else's. The journal keeps what was there before the first install either way.
void drop_run_value(const Layout& layout, const wchar_t* name, const std::wstring& line) {
    const auto now = reg_read(layout.run_key, name);
    if (now && now.value() && reg_as_string(*now.value()) == std::optional<std::wstring>(line)) {
        (void)reg_delete_value(layout.run_key, name);
    }
}

/// The task that starts a program in the background at sign-in; empty for the others.
std::wstring_view start_task(std::wstring_view id) {
    return id == L"clip" ? Layout::kClipTask : id == L"snap" ? Layout::kSnapTask : id == L"switch" ? Layout::kSwitchTask :
        id == L"volume" ? Layout::kVolumeTask :
        id == L"taskbar" ? Layout::kTaskbarTask : std::wstring_view();
}

bool one_of_starts(std::wstring_view id) {
    return id == L"shell" || id == L"settings" || !start_task(id).empty();
}

/// The `Run` value of this component from a version up to 0.2.1 goes, if it is still that one.
void drop_old_start(const Component& c, const Layout& layout, const std::filesystem::path& target) {
    const std::wstring quoted = L"\"" + target.native() + L"\"";
    static constexpr std::pair<std::wstring_view, const wchar_t*> kOld[] = {{L"clip", Layout::kClipRun}, {L"snap", Layout::kSnapRun},
        {L"switch", Layout::kSwitchRun}, {L"shell", Layout::kShellRun}};
    for (const auto& [id, name] : kOld) {
        if (c.id == id) {
            drop_run_value(layout, name, quoted);
        }
    }
    if (c.id == L"taskbar") {
        drop_run_value(layout, Layout::kTaskbarRun, quoted + L" --replace");
    }
}

/// What starts a program at sign-in, and Settings from a link. Apart from the file, so that an update, which only swaps files, can bring an
/// older install's entries up to date (refresh_starts).
Result<void> register_starts(journal::Journal& journal, const Component& c, const Layout& layout, const std::filesystem::path& target) {
    if (const std::wstring_view task = start_task(c.id); !task.empty()) {
        // the taskbar and the programs that wait in the background (Win+V, snapping, Alt+Tab): from the
        // next sign-in on, for every user, at the moment of the sign-in and outside the list of startup programs.
        // Not started here: the command line leaves that to the person at the screen; the installer's window
        // starts them once its installs are through (setup/gui.cpp).
        return layout.live ? journal.add_user_task(tasks::AtLogon{std::wstring(task), target.native(), L"--task"}) : Result<void>();
    }
    if (c.id == L"shell") {
        // Windows starts this program as the shell in Explorer's place, for every user: Explorer's taskbar and
        // desktop never come up. The journal keeps the value that was there. Last, after the file: with the value
        // set and no exe a sign-in would end at a black screen.
        return journal.set_reg(layout.winlogon_key, L"Shell", reg_sz(shell_command(target)));
    }
    if (c.id == L"settings") {
        for (const Layout::ClassValue& one : layout.link_values(c)) {
            if (const auto r = journal.set_reg(one.key, one.name, reg_sz(one.value)); !r) {
                return r;
            }
        }
        return {};
    }
    if (c.id == L"updates" && layout.live) {
        return journal.add_system_task(tasks::AtLogon{Layout::kUpdateTask, target.native(), L"autoupdate"});
    }
    if (c.id == L"search" && layout.live) {
        return journal.add_system_task(tasks::AtLogon{Layout::kSearchTask, target.native(), search_arguments()});
    }
    return {};
}

/// The program of Windows a component keeps off, whose work our taskbar's Start menu does; empty for the others.
std::wstring_view kept_off(const Component& c) noexcept {
    return c.id == L"windowsstart" ? L"StartMenuExperienceHost.exe" : c.id == L"windowssearch" ? L"SearchHost.exe" : L"";
}

/// A program of Windows that shows nothing and ends at once: named as another program's "debugger" it says that this
/// one is to stay off. The task manager's Boost page writes the same (apps/taskmgr/boostsys.cpp).
std::wstring quiet_program() {
    wchar_t system[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(system, MAX_PATH);
    return std::wstring(system, n < MAX_PATH ? n : 0) + LR"(\systray.exe)";
}

bool is_quiet_program(const std::optional<RegValue>& debugger) {
    const auto there = debugger ? reg_as_string(*debugger) : std::nullopt;
    return there && CompareStringOrdinal(there->c_str(), -1, quiet_program().c_str(), -1, TRUE) == CSTR_EQUAL;
}

Result<void> keep_off(journal::Journal& journal, const Component& c, const Layout& layout) {
    const std::wstring key = layout.kept_off_key(c);
    const auto now = reg_read(key, L"Debugger");
    if (!now) {
        return now.error();
    }
    if (now.value() && !is_quiet_program(now.value())) {
        return Error{tf<Text::inst_other_debugger>(kept_off(c))};
    }
    if (now.value()) {
        // the Boost page was first: its value goes before the journal looks, or removing this component would put
        // it back after everything of WinCpp is gone
        if (const auto r = reg_delete_value(key, L"Debugger"); !r) {
            return r;
        }
    }
    if (const auto r = journal.set_reg(key, L"Debugger", reg_sz(quiet_program())); !r) {
        return r;
    }
    if (layout.live) {
        kill_processes(kept_off(c)); // the running one; when it comes back the taskbar ends it
    }
    return {};
}

/// Whether a program other than our picker is there for one of Game Bar's links: then Game Bar works, and its links
/// stay its own. A test layout asks nothing of the real system.
bool game_bar_there(const Component& openwith, const Layout& layout) {
    if (!layout.live) {
        return false;
    }
    for (const wchar_t* link : {L"ms-gamebar", L"ms-gamingoverlay"}) {
        wchar_t command[1024] = {};
        DWORD size = static_cast<DWORD>(std::size(command));
        if (SUCCEEDED(AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_COMMAND, link, nullptr, command, &size)) && StrStrIW(command, std::wstring(openwith.exe).c_str()) == nullptr) {
            return true;
        }
    }
    return false;
}

/// Whether an install turned Windows' own snap bar off already. Once only: a user who turns it on again keeps it.
bool snap_bar_done(const journal::Journal& journal) {
    const auto entries = journal.entries();
    return entries && std::any_of(entries.value().begin(), entries.value().end(), [](const journal::Entry& entry) {
        const auto* reg = std::get_if<journal::RegEntry>(&entry);
        return reg != nullptr && reg->name == Layout::kSnapBar;
    });
}

Result<void> apply(journal::Journal& journal, const Component& c, const Layout& layout) {
    if (c.id == L"gamerecording") {
        for (const auto& [key, name] : layout.game_recording()) {
            if (const auto r = journal.set_reg(key, name, reg_dword(0)); !r) {
                return r;
            }
        }
        return {};
    }
    if (!kept_off(c).empty()) {
        return keep_off(journal, c, layout);
    }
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
    if (const auto r = add_shortcut(journal, c, layout, target); !r) {
        return r;
    }
    if (c.id == L"files") {
        // a folder another program asks Windows to open shows in this file manager. The empty DelegateExecute is on
        // purpose: while Windows finds one it ignores the command and uses Explorer's own handler. The journal keeps
        // what was there, so another file manager's command comes back on uninstall.
        for (const auto& [key, command] : layout.folder_commands(c)) {
            if (const auto r = journal.set_reg(key, L"", reg_sz(command)); !r) {
                return r;
            }
            if (const auto r = journal.set_reg(key, L"DelegateExecute", reg_sz(L"")); !r) {
                return r;
            }
        }
        return {};
    }
    if (c.id == L"openwith") {
        for (const Layout::ClassValue& one : layout.open_with_values(c, !game_bar_there(c, layout))) {
            if (const auto r = journal.set_reg(one.key, one.name, reg_sz(one.value)); !r) {
                return r;
            }
        }
        return {};
    }
    if (c.id == L"taskmgr") {
        // Windows starts the "debugger" in place of taskmgr.exe and leaves the system file alone. The journal
        // keeps what was there, so another replacement's value (Process Explorer writes the same one) comes back
        // on uninstall. Last, after the file: with the value set and no exe, Ctrl+Shift+Esc would start nothing.
        return journal.set_reg(layout.task_manager_key(), L"Debugger", reg_sz(L"\"" + target.native() + L"\""));
    }
    if (c.id == L"snap" && !snap_bar_done(journal)) {
        // Windows' bar and ours would both come down at the top of the screen; ours stays away while that one is on
        if (const auto r = journal.set_reg(layout.explorer_advanced, Layout::kSnapBar, reg_dword(0)); !r) {
            return r;
        }
    }
    drop_old_start(c, layout, target);
    return register_starts(journal, c, layout, target);
}

/// The programs that wait in the background as one process (wincpp/together.h), as (component, exe): those of today
/// and the search card of earlier versions, which ran the others inside itself.
std::vector<std::pair<std::wstring_view, std::wstring_view>> waiting_programs() {
    std::vector<std::pair<std::wstring_view, std::wstring_view>> out;
    for (const together::Program& program : together::kPrograms) {
        out.emplace_back(program.component, program.exe);
    }
    for (const Component& c : kRetired) {
        out.emplace_back(c.id, c.exe);
    }
    return out;
}

/// After one of them was installed or removed, when they ran before: the first that is installed is started, as the
/// user at the desktop, and runs the others. Without this, ending one would end all of them until the next sign-in.
void start_together(const Layout& layout) {
    for (const together::Program& program : together::kPrograms) {
        const Component* c = find_component(program.component);
        std::error_code ec;
        if (c != nullptr && std::filesystem::is_regular_file(layout.target(*c), ec)) {
            if (!run_as_desktop_user(L"\"" + layout.target(*c).native() + L"\" " + std::wstring(together::kQuiet), {}, false)) {
                (void)tasks::run(start_task(program.component)); // no program of the user's to start it from yet: the update task runs early
            }
            return;
        }
    }
}

/// On the real system a running copy holds its file: end it first, whichever program it is. The task manager
/// stays in the tray, the desktop covers the screen, and the index server runs as a task.
/// True: the programs that wait in the background ran and were ended; start_together() once the files are in place.
bool stop_running(const Component& c, const Layout& layout, bool leaving) {
    if (!layout.live || !c.has_program()) {
        return false;
    }
    const auto waiting = waiting_programs();
    if (std::any_of(waiting.begin(), waiting.end(), [&c](const auto& one) { return one.first == c.id; })) {
        // whichever of them was started first runs the others inside itself: this one may be part of any
        bool ran = false;
        for (const auto& [id, exe] : waiting) {
            ran = kill_processes(exe) > 0 || ran;
        }
        for (int i = 0; i < 30; ++i) {
            bool left = false;
            for (const auto& [id, exe] : waiting) {
                left = left || process_running(exe);
            }
            if (!left) {
                break;
            }
            Sleep(100);
        }
        return ran;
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
        if (!leaving) {
            return false; // it guards the session: its file is moved aside and the new one runs from the next sign-in
        }
        // both copies go first, or one would be ended in the middle of bringing Explorer back. Then the exe is
        // asked to start Explorer if no shell runs, after Explorer is named as the shell again: started while
        // another program is, it may open a folder window and nothing else. The journal then writes the value
        // that was there before the install.
        const std::filesystem::path exe = layout.target(c);
        kill_processes(c.exe);
        for (int i = 0; i < 30 && process_running(c.exe); ++i) {
            Sleep(100);
        }
        std::error_code ec;
        if (std::filesystem::exists(exe, ec)) {
            (void)reg_write(layout.winlogon_key, L"Shell", reg_sz(L"explorer.exe"));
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
    return false;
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


/// Whether a command line starts this exe: "<exe>" and what follows.
bool runs(std::wstring_view line, const std::filesystem::path& exe) {
    const std::wstring start = L"\"" + exe.native() + L"\"";
    return line.size() >= start.size() && iequals(line.substr(0, start.size()), start);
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

std::span<const Component> retired() noexcept {
    return kRetired;
}

const Component* find_retired(std::wstring_view id) noexcept {
    const auto* const found = std::find_if(std::begin(kRetired), std::end(kRetired), [id](const Component& c) { return c.id == id; });
    return found != std::end(kRetired) ? found : nullptr;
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

std::wstring Layout::kept_off_key(const Component& c) const {
    return exe_options + L'\\' + std::wstring(kept_off(c));
}

std::optional<std::filesystem::path> Layout::shortcut(const Component& c) const {
    for (const auto& [id, title] : kTitles) {
        if (id == c.id && !start_menu.empty()) {
            return start_menu / L"WinCpp" / (std::wstring(t(title)) + L".lnk");
        }
    }
    return std::nullopt;
}

std::vector<Layout::FolderCommand> Layout::folder_commands(const Component& files) const {
    const std::wstring program = L"\"" + target(files).native() + L"\"", folder = program + L" \"%1\"";
    return {{classes + LR"(\Directory\shell\open\command)", folder}, {classes + LR"(\Folder\shell\open\command)", folder}, {classes + LR"(\Drive\shell\open\command)", folder},
        {classes + LR"(\Folder\shell\explore\command)", folder},
        // Windows' own "new window" object: what starts Explorer without a folder
        {classes + LR"(\CLSID\{52205fd8-5dfb-447d-801a-d0b52f2e83e1}\shell\opennewwindow\command)", program}};
}

std::vector<Layout::ClassValue> Layout::open_with_values(const Component& openwith, bool game_links) const {
    const std::wstring command = L"\"" + target(openwith).native() + L"\" \"%1\"";
    std::vector<ClassValue> out;
    // "Unknown": a file whose kind nothing is registered for; "Undecided": several programs are, and none was chosen.
    // The empty DelegateExecute is on purpose, as for folders: while Windows finds one it starts its own picker
    for (const wchar_t* verb : {LR"(\Unknown\shell\Open\command)", LR"(\Unknown\shell\openas\command)", LR"(\Unknown\shell\OpenWithSetDefaultOn\command)", LR"(\Undecided\shell\open\command)"}) {
        out.push_back({classes + verb, L"", command});
        out.push_back({classes + verb, L"DelegateExecute", L""});
    }
    if (game_links) {
        for (const wchar_t* link : {LR"(\ms-gamebar)", LR"(\ms-gamingoverlay)"}) {
            out.push_back({classes + link, L"URL Protocol", L""});
            out.push_back({classes + link, L"NoOpenWith", L""}); // not offered as a program to choose
            out.push_back({classes + link + LR"(\shell\open\command)", L"", command});
        }
    }
    return out;
}

std::vector<Layout::ClassValue> Layout::link_values(const Component& settings) const {
    return {{links, L"", L"URL:WinCpp"}, {links, L"URL Protocol", L""}, {links + LR"(\shell\open\command)", L"", L"\"" + target(settings).native() + L"\" --link \"%1\""}};
}

std::vector<std::pair<std::wstring, std::wstring>> Layout::game_recording() const {
    return {{game_store, L"GameDVR_Enabled"}, {game_capture, L"AppCaptureEnabled"}};
}

bool behind(const Component& c, const Layout& layout) {
    if (!kept_off(c).empty()) { // turning the Boost page's switch off takes the value along
        const auto now = reg_read(layout.kept_off_key(c), L"Debugger");
        return now && !now.value();
    }
    if (c.id == L"snap" && is_installed(c, layout)) {
        const auto journal = journal::Journal::open(layout.journal(c));
        return journal && !snap_bar_done(journal.value());
    }
    if (c.id != L"files") {
        return false;
    }
    const std::vector<Layout::FolderCommand> commands = layout.folder_commands(c);
    return std::any_of(commands.begin(), commands.end(), [](const Layout::FolderCommand& one) {
        const auto there = reg_key_exists(one.key);
        return there && !there.value();
    });
}

Layout system_layout() {
    wil::unique_cotaskmem_string programs;
    const std::filesystem::path start_menu = SUCCEEDED(SHGetKnownFolderPath(FOLDERID_CommonPrograms, 0, nullptr, &programs)) ? programs.get() : L"";
    return Layout{exe_path().parent_path(), install_root(), LR"(HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths)",
        LR"(HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options)",
        LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\Shell Extensions\Blocked)", LR"(HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Run)", LR"(HKCU\Software\Classes)", start_menu, true,
        LR"(HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon)", LR"(HKCU\System\GameConfigStore)", LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\GameDVR)",
        LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\Run)", LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced)", LR"(HKLM\SOFTWARE\Classes\wincpp)"};
}

std::wstring shell_command(const std::filesystem::path& exe) {
    wchar_t brief[MAX_PATH] = {};
    const DWORD n = GetShortPathNameW(exe.c_str(), brief, MAX_PATH);
    return n > 0 && n < MAX_PATH && std::wstring_view(brief).find(L' ') == std::wstring_view::npos ? std::wstring(brief) : exe.native();
}

void refresh_starts(const Layout& layout) {
    for (const Component& c : components()) {
        if (!one_of_starts(c.id) || !is_installed(c, layout)) {
            continue;
        }
        const std::filesystem::path target = layout.target(c);
        std::error_code ec;
        if (!std::filesystem::exists(target, ec)) {
            continue;
        }
        bool current = !layout.live;
        if (c.id == L"shell") {
            const auto now = reg_read(layout.winlogon_key, L"Shell");
            current = now && now.value() && reg_as_string(*now.value()) == std::optional<std::wstring>(shell_command(target));
        } else if (c.id == L"settings") {
            const auto now = reg_read(layout.links, L"URL Protocol");
            current = now && now.value();
        } else if (layout.live) {
            const auto there = tasks::enabled(start_task(c.id));
            current = there && there.value();
        }
        // in two steps, a sign-in apart: in the session in which the new entry is written the old one still
        // starts the program; it goes once the new one has been there from the start
        if (current) {
            drop_old_start(c, layout, target);
        } else if (auto journal = journal::Journal::open(layout.journal(c))) {
            (void)register_starts(journal.value(), c, layout, target);
        }
    }
    for (const Component& c : kRetired) {
        if (is_installed(c, layout)) {
            (void)uninstall(c, layout);
        }
    }
}

std::vector<std::wstring> plan(const Component& c, const Layout& layout) {
    if (c.id == L"gamerecording") {
        std::vector<std::wstring> switches;
        for (const auto& [key, name] : layout.game_recording()) {
            switches.push_back(tf<Text::inst_step_reg>(key + L"\\" + name + L" = 0"));
        }
        return switches;
    }
    if (!kept_off(c).empty()) {
        return {tf<Text::inst_step_reg>(layout.kept_off_key(c) + L"\\Debugger")};
    }
    const std::filesystem::path target = layout.target(c);
    std::vector<std::wstring> steps = {
        tf<Text::inst_step_dir>(target.parent_path().native()),
        tf<Text::inst_step_file>((layout.source / c.exe).native(), target.native()),
        tf<Text::inst_step_reg>(layout.app_path_key(c)),
    };
    if (const auto shortcut = layout.shortcut(c)) {
        steps.push_back(tf<Text::inst_step_shortcut>(shortcut->native()));
    }
    if (c.id == L"files") {
        for (const Layout::FolderCommand& one : layout.folder_commands(c)) {
            steps.push_back(tf<Text::inst_step_reg>(one.key));
        }
        steps.emplace_back(t(Text::inst_step_files));
    }
    if (c.id == L"taskmgr") {
        steps.push_back(tf<Text::inst_step_reg>(layout.task_manager_key() + L"\\Debugger"));
        steps.emplace_back(t(Text::inst_step_taskmgr));
    }
    if (c.id == L"settings") {
        steps.push_back(tf<Text::inst_step_reg>(layout.links));
    }
    if (c.id == L"clip") {
        steps.push_back(tf<Text::inst_step_signin_task>(Layout::kClipTask));
    }
    if (c.id == L"snap") {
        steps.push_back(tf<Text::inst_step_reg>(layout.explorer_advanced + L"\\" + Layout::kSnapBar + L" = 0"));
        steps.push_back(tf<Text::inst_step_signin_task>(Layout::kSnapTask));
    }
    if (c.id == L"switch") {
        steps.push_back(tf<Text::inst_step_signin_task>(Layout::kSwitchTask));
    }
    if (c.id == L"volume") {
        steps.push_back(tf<Text::inst_step_signin_task>(Layout::kVolumeTask));
    }
    if (c.id == L"openwith") {
        for (const Layout::ClassValue& one : layout.open_with_values(c, !game_bar_there(c, layout))) {
            steps.push_back(tf<Text::inst_step_reg>(one.name.empty() ? one.key : one.key + L"\\" + one.name));
        }
    }
    if (c.id == L"taskbar") {
        steps.push_back(tf<Text::inst_step_signin_task>(Layout::kTaskbarTask));
        steps.emplace_back(t(Text::inst_step_taskbar));
    }
    if (c.id == L"shell") {
        steps.push_back(tf<Text::inst_step_reg>(layout.winlogon_key + L"\\Shell"));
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

/// A program that still runs holds its file against writing, but not against another name: "<exe>.old", as an update
/// names it (update.cpp), whose clean-up takes it later. The value is where the file went; nothing when it was free.
std::optional<std::filesystem::path> move_held_file(const std::filesystem::path& target) {
    const wil::unique_hfile open(CreateFileW(target.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (open || GetLastError() != ERROR_SHARING_VIOLATION) {
        return std::nullopt;
    }
    std::filesystem::path old = target.native() + L".old";
    if (!DeleteFileW(old.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
        old += std::to_wstring(GetTickCount64()); // that one runs too
    }
    return MoveFileExW(target.c_str(), old.c_str(), 0) ? std::optional(old) : std::nullopt;
}

/// The files updates moved aside go with the program, or they would keep its folder.
void remove_old_files(const std::filesystem::path& target) {
    const std::wstring start = target.filename().native() + L".old";
    std::error_code ec;
    std::vector<std::filesystem::path> gone;
    for (std::filesystem::directory_iterator it(target.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().filename().native().starts_with(start)) {
            gone.push_back(it->path());
        }
    }
    for (const std::filesystem::path& path : gone) {
        std::filesystem::remove(path, ec);
    }
}

Result<void> install(const Component& c, const Layout& layout) {
    const std::filesystem::path source = layout.source / c.exe;
    std::error_code ec;
    if (c.has_program() && !std::filesystem::exists(source, ec)) {
        return Error{tf<Text::inst_missing_source>(source.native())};
    }
    if (!kept_off(c).empty() && !is_installed(*find_component(L"taskbar"), layout)) {
        return Error{std::wstring(t(Text::tm_boost_need_taskbar))};
    }
    const bool first = !is_installed(c, layout);
    auto journal = journal::Journal::open(layout.journal(c));
    if (!journal) {
        return journal.error();
    }
    const bool waited = stop_running(c, layout, false);
    const auto aside = c.has_program() ? move_held_file(layout.target(c)) : std::nullopt;
    const auto done = apply(journal.value(), c, layout);
    if (!done && aside && !std::filesystem::exists(layout.target(c), ec)) {
        std::filesystem::rename(*aside, layout.target(c), ec); // the new file did not come: the old one stays
    }
    if (waited) {
        start_together(layout); // also after a failure: the others were ended with this one
    }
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

/// Settings' night light (apps/settings/netextras.cpp): its helper starts from the user's `Run` list and colours the
/// screens. With the setting off it puts the plain colours back and ends by itself, which it is given time for.
void end_night_light(const Layout& layout, const std::filesystem::path& settings_exe) {
    constexpr wchar_t kName[] = L"WinCppNightLight";
    const auto now = reg_read(layout.user_run, kName);
    const auto line = now && now.value() ? reg_as_string(*now.value()) : std::nullopt;
    if (!line || !runs(*line, settings_exe)) {
        return;
    }
    (void)reg_delete_value(layout.user_run, kName);
    if (!layout.live) {
        return;
    }
    if (auto config = load_config(config_path())) {
        config.value().set("display", "night", "0");
        (void)save_config(config_path(), config.value());
    }
    for (int i = 0; i < 30; ++i) {
        const wil::unique_mutex_nothrow helper(OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\WinCppNightLight"));
        if (!helper) {
            return;
        }
        Sleep(100);
    }
}

/// The kinds of file `openwith` was told to open with this program from now on (WinCpp.open.<ext>, apps/openwith):
/// without the program they would open nothing. Choices of other programs stay, they work without us.
void drop_choices(const Layout& layout, const std::filesystem::path& exe) {
    constexpr std::wstring_view kOurs = L"WinCpp.open";
    const auto classes = reg_subkeys(layout.classes);
    if (!classes) {
        return;
    }
    for (const std::wstring& name : classes.value()) {
        if (!name.starts_with(kOurs) || name.size() <= kOurs.size() || name[kOurs.size()] != L'.') {
            continue;
        }
        const std::wstring key = layout.classes + L'\\' + name, extension = layout.classes + L'\\' + name.substr(kOurs.size());
        const auto command = reg_read(key + LR"(\shell\open\command)", L"");
        const auto line = command && command.value() ? reg_as_string(*command.value()) : std::nullopt;
        if (!line || !runs(*line, exe)) {
            continue;
        }
        const auto used = reg_read(extension, L"");
        if (used && used.value() && reg_as_string(*used.value()) == std::optional<std::wstring>(name)) {
            (void)reg_delete_value(extension, L"");
            (void)reg_delete_key_if_empty(extension);
        }
        (void)reg_delete_tree(key);
    }
}

/// The services a profile of the Boost page stopped run again now: a shut-down with fast start would keep them
/// stopped. Its lines are "svc <name>" (apps/taskmgr/boost.h). The programs it closed come with the next sign-in.
void end_boost_profile(const Layout& layout) {
    const std::filesystem::path file = layout.root / L"journal" / L"boost-profile.txt";
    if (const auto text = read_file(file); layout.live && text && text.value()) {
        std::string_view rest = *text.value();
        while (!rest.empty()) {
            const auto end = rest.find('\n');
            std::string_view line = rest.substr(0, end);
            rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
            if (line.ends_with('\r')) {
                line.remove_suffix(1);
            }
            if (line.starts_with("svc ")) {
                start_service(to_wide(line.substr(4)));
            }
        }
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
}

/// Whether this is the last component there is. Then nothing of WinCpp may stay changed after it.
bool is_last(const Component& c, const Layout& layout) {
    const auto other = [&](const Component& one) { return one.id != c.id && is_installed(one, layout); };
    return std::none_of(std::begin(kComponents), std::end(kComponents), other) && std::none_of(std::begin(kRetired), std::end(kRetired), other);
}

/// After the last component: the note of the version, and folders that are empty. Files of the user keep theirs.
void remove_leftovers(const Layout& layout) {
    std::error_code ec;
    std::filesystem::remove(layout.root / L"version.txt", ec);
    for (const std::span<const Component> list : {components(), retired()}) {
        for (const Component& one : list) {
            if (one.has_program()) {
                RemoveDirectoryW(layout.target(one).parent_path().c_str()); // only when empty
            }
        }
    }
    RemoveDirectoryW((layout.root / L"journal").c_str());
}

Result<void> uninstall(const Component& c, const Layout& layout) {
    if (!is_installed(c, layout)) {
        return Error{tf<Text::inst_not_installed>(c.id)};
    }
    const bool last = is_last(c, layout);
    if (last) {
        // debloat and the task manager also work without being installed (from the folder of a release): what they
        // changed then has no component to go with. Before the last one, so that a failure can be tried again
        for (const std::wstring_view prefix : {L"tweaks-", L"boost-"}) {
            if (const auto r = undo_own_journals(layout, prefix); !r) {
                return r;
            }
        }
        end_boost_profile(layout);
    }
    if (c.has_program()) {
        drop_choices(layout, layout.target(c));
    }
    if (c.id == L"taskbar") {
        // our Start menu and its search go with the taskbar: Windows' own come back first, or there would be none
        for (const Component& one : components()) {
            if (!kept_off(one).empty() && is_installed(one, layout)) {
                if (const auto r = uninstall(one, layout); !r) {
                    return r;
                }
            }
        }
    }
    if (c.id == L"settings") {
        end_night_light(layout, layout.target(c));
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
        // the Boost page's switches: the blocked shell processes and the memory watch's task
        if (const auto r = undo_own_journals(layout, L"boost-"); !r) {
            return r;
        }
        end_boost_profile(layout);
    }
    auto journal = journal::Journal::open(layout.journal(c));
    if (!journal) {
        return journal.error();
    }
    const bool waited = stop_running(c, layout, true);
    if (c.has_program()) {
        remove_old_files(layout.target(c));
    }
    const auto undone = journal.value().undo();
    if (waited) {
        start_together(layout);
    }
    if (!undone) {
        return undone;
    }
    if (layout.live && c.id == L"search") {
        remove_saved_indexes();
    }
    if (last) {
        remove_leftovers(layout);
    }
    RemoveDirectoryW(layout.root.c_str()); // only when nothing else of WinCpp is left
    if (!layout.start_menu.empty()) {
        RemoveDirectoryW((layout.start_menu / L"WinCpp").c_str()); // the same: the first component made it, the last empties it
    }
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
