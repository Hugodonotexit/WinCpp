# Installing WinCpp

Windows 10 or 11, x64. Installing and uninstalling need administrator rights.

## The installer with a window

`WinCpp.exe` is one file with every program inside it. It asks for administrator rights when it starts.

It has four steps, named at its left: Options, Components, Installing, Finish.

- **WinCpp in place of Windows** on the first page installs every component but `purge`, `debloat` and
  `gamerecording`, which take things away from Windows. What is installed already stays.
- **Everything, with the Windows clean-up** installs those three as well. `purge` and `debloat` clean nothing
  by being installed: each changes Windows only when it is run. `gamerecording` works at once.
- **Programs only** installs `du diskmap photo calc notepad player settings updates`: nothing in Windows is
  replaced or removed by them.
- The taskbar of a user who has pinned nothing to it yet shows the WinCpp file manager and settings, then the
  programs pinned to the Windows taskbar. Those are only read: the Windows taskbar has its own again on removal.
  A window without an icon gets its app's or its program's picture on the bar.
- What Windows would start at the next sign-in is started right after its install as well: the taskbar (which
  hides the Windows one), the shell (which starts the WinCpp desktop and ends Explorer's once both are up) and
  the programs that wait in the background. They start with your rights, not the installer's administrator rights. The command-line
  installer does not start them.
- **Choose yourself** leads to the list of components in four groups: the shell (in place of Explorer),
  programs that take the place of Windows ones, programs that stand beside Windows, and Windows clean-up. Each
  is ticked when it is installed.
- A tick installs a component; a tick taken away removes it. Nothing changes before **Apply**, which first asks
  with the list of what it will install and remove.
- **Remove WinCpp**, at the bottom left once something is installed, asks once and then removes every
  component, last installed first. Each puts back what it changed in Windows; the taskbar and the shell bring
  the Windows taskbar and Explorer back as they go. The settings file in `%APPDATA%\WinCpp` stays.
- Ticking `shell` ticks `taskbar` and `desktop`, which it needs; unticking one of those unticks `shell`.
- "installed, another version" means the file in place differs from the one this `WinCpp.exe` carries. With
  its tick left on, **Apply** puts the carried one in its place: this is how a newer `WinCpp.exe` updates.
- A Windows restore point is made first unless you take that tick away under **Options**.
- The last page lists each component with its result, and the reason under one that failed.
- The language box at the top right switches the window and every other WinCpp program.

The window cannot be closed while it works. Removals run first, last installed first.

## The installer on the command line

`wincpp-setup.exe` carries the same programs as `WinCpp.exe`, without a window. `wincpp-installer.exe` is the same installer for a
folder of exes that lie next to it (a build folder). Both take the same commands:

```
wincpp-setup list
wincpp-setup install <component>... [--dry-run] [--no-restore-point]
wincpp-setup uninstall <component>...
wincpp-setup update [--check]
```

- `list` shows every component and whether it is installed. The README has the table of what they are.
- `install ... --dry-run` prints each step and changes nothing. Read it before the real thing.
- `install` makes a Windows restore point first (`--no-restore-point` skips that), then installs each component.
- You name the components; there is no "everything". A sensible first set that replaces nothing of Windows:
  `files settings notepad calc photo player search updates`.

The installer refuses to install while `%ProgramFiles%\WinRust` exists: uninstall WinRust first.

## What an install changes

For every component:

- its exe in `%ProgramFiles%\WinCpp\<component>\`;
- an `App Paths` registry value, so that Win+R and `start` find the exe by name.

Some add more, and `--dry-run` says so:

| Component | Also |
|---|---|
| `taskmgr` | a registry value that hands Ctrl+Shift+Esc and every other start of Windows' Task Manager to `wincpp-taskmgr` |
| `files` | registry values for your user that open folders, drives and new Explorer windows other programs ask for in `wincpp-files`; a browser's upload box is Windows' own and stays |
| `clip` | the scheduled task `\WinCpp\Clipboard history`: the clipboard history starts at sign-in |
| `snap` | the scheduled task `\WinCpp\Window snapping`: window snapping starts at sign-in; `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced`, value `EnableSnapBar` = 0: Windows' own snap bar stays away, so only one shows (Settings › Multitasking turns it on again; ours then keeps out of the way) |
| `switch` | the scheduled task `\WinCpp\Window switcher`: the window switcher starts at sign-in |
| `volume` | the scheduled task `\WinCpp\Volume bar`: the volume bar starts at sign-in |
| `settings` | the key `HKLM\SOFTWARE\Classes\wincpp`: a link `wincpp:extension/<id>`, as the extension store has them, opens Settings, which asks before it installs that extension |
| `openwith` | registry values for your user: files of a kind no program is registered for open `wincpp-openwith`, and, where Xbox Game Bar is not installed, so do its links `ms-gamebar:` and `ms-gamingoverlay:`, which it ends without a window |
| `ext` | nothing. The extensions you install, here or in Settings, are in `%LOCALAPPDATA%\WinCpp\extensions` and stay when WinCpp is uninstalled; delete that folder to be rid of them. A look in use is in the settings file |
| `snip` | a Start menu shortcut; with the WinCpp taskbar, Win+Shift+S starts it |
| `search` | the scheduled task `\WinCpp\Search index`: the index server, as SYSTEM, at sign-in |
| `updates` | the scheduled task `\WinCpp\Update`: looks for a signed update, as SYSTEM, at sign-in |
| `taskbar` | the scheduled task `\WinCpp\Taskbar`: from the next sign-in on the WinCpp taskbar stands in place of the Windows one |
| `windowsstart` | the value `Debugger` under `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\StartMenuExperienceHost.exe` |
| `windowssearch` | the value `Debugger` under `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\SearchHost.exe` |
| `shell` | the value `Shell` under `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon`: Windows starts `wincpp-shell` as the shell at sign-in, in place of Explorer |

Each component's journal in `%ProgramFiles%\WinCpp\journal` records what was there before each change.
`uninstall` plays it back in reverse: files, registry values and tasks return to what they were.

Not in a journal, and put back as well: the menu entries and the night light of `settings`, what `debloat` and Task
Manager's Boost page switched (also when they ran without being installed: with the last component), the services a
Boost profile stopped, and kinds of file you chose to always open with a WinCpp program.

What stays: Store apps and tasks `wincpp-purge` removed (no undo), and what you set yourself in Windows' own settings
through WinCpp, such as a proxy, the time zone or a startup program switched off.

Your own settings are in `%APPDATA%\WinCpp` and `%LOCALAPPDATA%\WinCpp`. Uninstalling leaves them.

## Components to think about first

- **`taskbar`** hides the Windows taskbar from the next sign-in on. A watchdog brings the Windows taskbar back
  if ours dies. By hand: `wincpp-taskbar --restore`.
- **`windowsstart`** and **`windowssearch`** have no program and need `taskbar`: while the values above are there, the
  WinCpp taskbar ends the Windows Start menu (`StartMenuExperienceHost`) and the Windows search window (`SearchHost`,
  with its six Edge WebView2 processes; 63 MB together on the PC this was written on). Windows starts them again a few
  times and then gives up. If something keeps asking for one, the taskbar lets it be after twenty ends, for the rest of
  ten minutes. Without `SearchHost`, Win+S opens nothing, or with `shell` the Start menu. Removing the taskbar removes both first. Up to 0.2.6.0 there
  was only the value, which Windows 11 does not heed for its Start menu.
- **`launcher`**, the Alt+Space search card of versions up to 0.2.5, is gone, and with it the Lua mods. Where it is
  installed, the next install or update check of a newer version removes it. Programs are found in the Start menu,
  files in the file manager and with `wincpp-search`. Win+R opens Windows' Run box.
- **`shell`** needs `taskbar` and `desktop`. From the next sign-in on Windows starts `wincpp-shell` as the shell
  in place of Explorer, so Explorer's taskbar and desktop never come up. It starts the WinCpp desktop and
  taskbar and then the programs Explorer would have started: the `Run` and `RunOnce` lists and the Startup
  folders, without what you switched off on Task Manager's Startup page. `wincpp-shell --dry-run <file>` writes
  that list into a file and changes nothing. Not started: programs that ask for administrator rights at their
  start (Windows does not start those at sign-in either), the machine-wide `RunOnce` list, and the startup tasks
  of Store apps.
  The taskbar then also answers the keys Explorer did: Win+D shows the desktop, Win+M and Win+Shift+M put all windows
  down and back, Win+Home all but the one in front, Win+S and Win+Q open the Start menu to search, and Win+N opens the
  list of notifications if `notify` is installed. Messages of tray icons come up as cards of `notify`.
  A taskbar or desktop of ours that goes away is started again; if it will not stay up, Explorer is. By hand:
  Ctrl+Alt+Del, Task Manager, Run new task, `wincpp-shell --restore`. Uninstalling the component writes the old
  `Shell` value back. Installed into a running session, it ends Explorer's taskbar and desktop once ours are up.
- **At sign-in** the taskbar and the programs that wait in the background (clipboard history,
  window snapping, window switcher, volume bar) are started by scheduled tasks, at the moment of the sign-in, as the user
  who signs in and with that user's ordinary rights. Those four are then one process: the first of them that is
  installed (in that order) runs the others, so Task Manager shows one of their names, not four. They are not in the `Run` list: Windows comes to it only
  when Explorer is through with its own start, which was 50 seconds on the PC this was written on, and Task
  Manager shows it as startup programs. An install or the first update check of a newer version removes the
  `Run` values that versions up to 0.2.1 wrote.
- **`debloat`** installs a tool; nothing is switched off until you run it. What it switches off it writes down,
  and `wincpp-debloat --undo` puts it back.
- **`purge`** installs a tool that removes bundled Store apps and telemetry tasks for good. There is no undo.
- **`gamerecording`** has no program: it sets `GameDVR_Enabled` (`HKCU\System\GameConfigStore`) and
  `AppCaptureEnabled` (`HKCU\Software\Microsoft\Windows\CurrentVersion\GameDVR`) to 0, for the user who installs.
  With recording on and Xbox Game Bar removed, Windows shows "Pick an app" when a game starts. Clips from Game
  Bar are no longer possible; other recorders are not touched. Uninstalling it writes the old values back. The Xbox
  button and Win+G still call Game Bar; `openwith` lets those calls end quietly.
- **`volume`** takes the volume keys for itself and changes the volume in steps of 2, as Windows does; Windows' own
  bar then does not come. With Shift, Ctrl or Alt held the keys go to Windows. A laptop's brightness keys stay
  Windows' own; the bar only shows the new brightness, and only where Explorer is not the shell.
- **`openwith`** takes over files whose kind no program is registered for. "Always open" in its window writes
  the choice under `HKCU\Software\Classes` (`.ext` and `WinCpp.open.ext`); uninstalling leaves those choices, except for WinCpp programs. A
  kind that has a program already, and links to an app that is not installed (other than Game Bar's), still get
  Windows' own window: Windows keeps those to itself.
- **`disks`**, **`regedit`**, **`devices`** change real disks, registry keys and devices when you tell them to.
  `disks` never changes the system drive and asks for the letter to be typed before it destroys anything;
  `regedit` saves a `.reg` copy before every delete and rename.

Try the taskbar and desktop without installing them: `wincpp-taskbar.exe` without options is a preview strip that
leaves the Windows taskbar alone, and `wincpp-desktop.exe` without options is a preview in a window.

## Going back

```powershell
wincpp-setup uninstall shell taskbar desktop      # any components, in any order
```

Then sign out and in. If the screen has no taskbar at all: Ctrl+Shift+Esc opens a task manager (ours, if `taskmgr`
is installed), and "Run new task" with `"C:\Program Files\WinCpp\shell\wincpp-shell.exe" --restore` brings the
Windows taskbar and desktop back for this session. While `wincpp-shell` is named as the shell, `explorer.exe` by
itself may open a folder window and nothing else; from that window the uninstall above can be started. The
restore point made before the install is the last resort.

## Updates

With the `updates` component installed, WinCpp looks for a newer release at every sign-in. A release is taken only
if its list of files is signed with the key built into the installer, and only if it is newer than what is
installed. Settings › About also looks when it is opened, downloads the newer release into
`%LOCALAPPDATA%\WinCpp\update` and offers to install it. By hand, from an administrator terminal:

```powershell
wincpp-installer update --check     # says what would change
wincpp-installer update
```

A build you made yourself updates from the address and key in `update-source.cmake` (`docs/release.md`).

## The look

Settings, Personalization chooses the style and the language; Settings, Taskbar chooses the dock, glass and its tint,
where the icons stand, whether the dock hides under a window, and seconds in the clock. The same choices are in
`%APPDATA%\WinCpp`'s settings file.
