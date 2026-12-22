# Installing WinCpp

Windows 10 or 11, x64. Installing and uninstalling need administrator rights.

## The installer with a window

`WinCpp.exe` is one file with every program inside it. It asks for administrator rights when it starts.

It has four steps, named at its left: Options, Components, Installing, Finish.

- **WinCpp in place of Windows** on the first page installs every component but `purge` and `debloat`, which
  take things away from Windows. What is installed already stays.
- **Programs only** installs `du diskmap photo calc notepad player settings updates`: nothing in Windows is
  replaced or removed by them.
- The taskbar of a user who has pinned nothing to it yet shows the WinCpp file manager and settings, then the
  programs pinned to the Windows taskbar. Those are only read: the Windows taskbar has its own again on removal.
  A window without an icon gets its app's or its program's picture on the bar.
- At sign-in, the shell is started directly by Winlogon for the current user. It brings up the WinCpp taskbar and
  desktop before it takes over from Explorer, then starts enabled entries from Windows' Run, RunOnce and Startup
  folders. Entries disabled in Task Manager's Startup page are left off. The taskbar, search card, clipboard
  history, snapping and switcher use per-user Task Scheduler logon tasks rather than Run entries.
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
  `files settings notepad calc photo player launcher search updates`.

The installer refuses to install while `%ProgramFiles%\WinRust` exists: uninstall WinRust first.

## What an install changes

For every component:

- its exe in `%ProgramFiles%\WinCpp\<component>\`;
- an `App Paths` registry value, so that Win+R and `start` find the exe by name.

Some add more, and `--dry-run` says so:

| Component | Also |
|---|---|
| `taskmgr` | a registry value that hands Ctrl+Shift+Esc and every other start of Windows' Task Manager to `wincpp-taskmgr` |
| `launcher` | the per-user task `\\WinCpp\\Search card`: the Alt+Space card starts at sign-in |
| `clip` | the per-user task `\\WinCpp\\Clipboard history`: the clipboard history starts at sign-in |
| `snap` | the per-user task `\\WinCpp\\Window snapping`: window snapping starts at sign-in |
| `switch` | the per-user task `\\WinCpp\\Window switcher`: the window switcher starts at sign-in |
| `snip` | a Start menu shortcut; with the WinCpp taskbar, Win+Shift+S starts it |
| `search` | the scheduled task `\WinCpp\Search index`: the index server, as SYSTEM, at sign-in |
| `updates` | the scheduled task `\WinCpp\Update`: looks for a signed update, as SYSTEM, at sign-in |
| `taskbar` | the per-user task `\\WinCpp\\Taskbar`: from the next sign-in on the WinCpp taskbar stands in place of the Windows one |
| `shell` | the current user's Winlogon `Shell` value: WinCpp starts in place of Explorer, and restores Explorer after repeated startup failures |

Each component's journal in `%ProgramFiles%\WinCpp\journal` records what was there before each change.
`uninstall` plays it back in reverse: files, registry values and tasks return to what they were.

Your own settings are in `%APPDATA%\WinCpp` and `%LOCALAPPDATA%\WinCpp`. Uninstalling leaves them.

## Components to think about first

- **`taskbar`** hides the Windows taskbar from the next sign-in on. A watchdog brings the Windows taskbar back
  if ours dies. By hand: `wincpp-taskbar --restore`.
- **`shell`** needs `taskbar` and `desktop`. It ends Explorer's taskbar and desktop once ours are up, and starts
  Explorer again if either of ours goes away. By hand: `wincpp-shell --restore`, or Ctrl+Alt+Del, Task Manager,
  Run new task, `explorer.exe`.
- **`debloat`** installs a tool; nothing is switched off until you run it. What it switches off it writes down,
  and `wincpp-debloat --undo` puts it back.
- **`purge`** installs a tool that removes bundled Store apps and telemetry tasks for good. There is no undo.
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
is installed), and "Run new task" with `explorer.exe` brings the Windows taskbar and desktop back. The restore point made before the install is
the last resort.

## Updates

With the `updates` component installed, WinCpp looks for a newer release at every sign-in. A release is taken only
if its list of files is signed with the key built into the installer, and only if it is newer than what is
installed. By hand, from an administrator terminal:

```powershell
wincpp-installer update --check     # says what would change
wincpp-installer update
```

A build you made yourself updates from the address and key in `update-source.cmake` (`docs/release.md`).

## The look

Settings, Personalization chooses the style, the language, glass and the dock. The same choices are in
`%APPDATA%\WinCpp`'s settings file. Mods for the search card are described in `mods/README.md`.
