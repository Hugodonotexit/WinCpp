# WinCpp: notes for coding agents

Windows programs in C++ that take the place of parts of Windows (taskbar, Start menu, desktop, file manager, task
manager, settings, search) plus an installer that records what it changes. User docs: `README.md`,
`docs/install.md`. Code layout, build and rules: `docs/build.md`. Releases: `docs/release.md`.

## Check every change

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1                  # release build + tests
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Preset asan
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Preset analyze
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -NoTest          # build only
```

- Warnings are errors (`/W4 /WX`); the `analyze` preset finds more than the release build does.
- The code is formatted by hand: match the lines around yours.
- A text the user sees needs a key in `common/lang/en.txt` and a line in every other language file, or the build fails.
- The tests write only to a temporary folder and to `HKCU\Software\WinCppTests`.

## Never without a person asking

These change the live system:

- `WinCpp.exe` without `--look` (it asks for administrator rights, and Apply installs and removes; with `--look`
  it only shows its window and Apply changes nothing).
- `wincpp-installer` or `wincpp-setup` with `install`, `uninstall` or `update` (`list`, `install ... --dry-run`
  and `update --check` change nothing and are fine).
- `wincpp-taskbar --replace`, `--signin` or `--task` (hides the Windows taskbar), `wincpp-desktop --desktop`,
  `wincpp-shell` in any mode but `--dry-run <file>` (ends Explorer's taskbar and desktop, starts the programs
  of a sign-in), and `--task`, `--together` or no option with clip, snap, switch or volume (starts it without `--stay`;
  installed, one of them runs the others in its process: `common/src/together.cpp`).
- `wincpp-purge --apply` (no undo), `wincpp-debloat --apply` / `--undo`, `wincpp-settings --nightlight` / `--clock` / `--machine`,
  `wincpp-taskmgr --memwatch`, `wincpp-search --serve`.
- Any path that writes, deletes, kills, formats or changes a service, device, registry value or startup entry in
  `wincpp-disks`, `wincpp-regedit`, `wincpp-devices`, `wincpp-taskmgr`, `wincpp-settings`, `wincpp-files`.
- `wincpp-diskmap` asks for administrator rights as soon as it starts.
- `wincpp-panel` without `--stay` takes the keyboard, and a click in it switches Wi-Fi, Bluetooth or airplane mode,
  changes brightness or volume, or connects to a network.
- `wincpp-clip` without `--stay` (reads everything that is copied, replaces the clipboard and types Ctrl+V),
  `wincpp-snip` without `--stay` or `--to <file>` (replaces the clipboard and writes into Pictures\Screenshots),
  `wincpp-snap` without `--stay` (moves other programs' windows), `wincpp-switch` without `--stay` (takes Alt+Tab
  and brings other programs' windows to the front), `wincpp-volume` without `--stay` (takes the volume keys).
- `wincpp-ext install`, `remove`, `on`, `off` or `update` with the real profile: they change the extensions the running
  taskbar and file manager use, and what they install runs programs. With `APPDATA` and `LOCALAPPDATA` set to a scratch
  folder for the process they are fine; `list` and `check <folder>` always are.
- "Open" in `wincpp-openwith` starts a program, and its "Always open" tick writes under `HKCU\Software\Classes`.

Do not bypass UAC. Opening a window to look at it is fine: `wincpp-taskbar` without options is a preview strip
(`WINCPP_TASKBAR_START=1` opens its Start menu), `wincpp-desktop` without options is a preview window,
`--stay` shows `wincpp-panel`,
`wincpp-clip` (sample rows with `WINCPP_CLIP_TRIAL=1`), `wincpp-snip`, `wincpp-snap`, `wincpp-volume` and `wincpp-switch` (sample
cells with `WINCPP_SWITCH_TRIAL=1`) without their effects.

The secret update key is the owner's. Do not read it, generate a real one, commit one or send one anywhere.
`scripts\release.ps1` signs with it and is run by the owner.

## For a look at a window

`WINCPP_STYLE` (`win11-dark`, `win11-light`, `terminal`, ...), `WINCPP_LANG=<code>`, `WINCPP_GLASS=on|off`,
`WINCPP_DOCK=on|off`, `WINCPP_GPU=on|off`, `WINCPP_MICA=off`, `WINCPP_SCROLL=windows`, `WINCPP_FILES_VIEW=details|list|small|medium|large|huge` override the settings file for
one process.

## Code shape

- A program is `main.cpp` plus modules by feature. Logic that needs no Windows call goes into a small pure module
  with tests (`apps/taskbar/barcore.*`, `common/src/mft.cpp`).
- Shared helpers live in `common/` (texts, settings file, registry, services, processes, journal) and `ui/`
  (style, theme, controls, the graphics-card canvas). Look there before writing one.
- Win32 handles are WIL RAII types; no raw `new` / `delete`. Functions that can fail return `Result<T>` with a
  message in the user's language.
- A change to Windows goes through `journal::Journal`, which writes the old state down first.
- Every shared file format carries a version; a program that meets another version stops with a message.
