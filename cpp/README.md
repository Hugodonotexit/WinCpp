# WinCpp (C++)

The C++ rewrite of WinRust, built next to the Rust tree until it replaces it. So far: the foundations and the disk tools.

| Path | What |
|---|---|
| `common/` | `wincpp-common`: texts, settings file, registry, services, processes, change journal, MFT reader, treemap layout |
| `common/lang/` | one file per language (12: en, ru, cs, de, es, fr, ja, ko, pt, tr, zh, zh-TW); `en.txt` is the reference |
| `common/res/icons/` | one icon per program (`<name>.ico` for `wincpp-<name>`); `cmake/wincpp.cmake` puts it into the exe, and every window shows it |
| `ui/` | `wincpp-ui`: the style from the settings file, window and control helpers, the theme every window is painted in, and `gpu.h`: a canvas drawn by the graphics card (Direct2D on Direct3D 11), so far used by the desktop. With no style named in the settings file the windows take the Windows 11 look (`win11-dark` or `win11-light`, as Windows' apps are set) with Windows' accent colour |
| `installer/` | `wincpp-installer`: install and uninstall through the journal, WinRust detection, restore point. It installs the exes that lie next to it |
| `setup/` | `wincpp-setup` (in `build\<preset>\setup`): the same installer with every program inside it, one file to hand out. It unpacks the chosen programs to `%ProgramFiles%\WinCpp\setup-payload`, installs them and removes that folder. Not built by the sanitizer and analysis presets |
| `apps/du/` | `wincpp-du`: the biggest folders and files of an NTFS drive, on the command line |
| `apps/diskmap/` | `wincpp-diskmap`: the same as a treemap window |
| `apps/photo/` | `wincpp-photo`: picture viewer (WIC decoder, GDI window) |
| `apps/debloat/` | `wincpp-debloat`: turns telemetry, ads and background services off through a journal, `--undo` puts them back |
| `apps/calc/` | `wincpp-calc`: calculator with scientific, programmer and unit converter modes |
| `apps/notepad/` | `wincpp-notepad`: tabbed text editor that keeps a file's encoding and line ends |
| `apps/regedit/` | `wincpp-regedit`: registry editor with search and permissions; every delete and rename is backed up to a `.reg` file first |
| `apps/taskbar/` | `wincpp-taskbar`: the taskbar. Without options it is a harmless preview strip; `--replace` hides the Windows taskbar and starts a watchdog that brings it back if the bar dies; `--restore` brings it back by hand |
| `apps/desktop/` | `wincpp-desktop`: the desktop folders as icons over the wallpaper, a picture or a video (chosen in Settings, Personalization; at most 30 frames a second, without sound, resting while a window covers the desktop). The graphics card draws the desktop and decodes the video, whose frames never leave it; `WINCPP_GPU=off`, or a PC without such a card, falls back to GDI. Without options it is a preview in a window; `--desktop` covers the Windows desktop on every screen until it is closed. Icons can be carried to another cell or another screen; their places are kept in `%LOCALAPPDATA%\WinCpp\desktop-places.txt`, for each arrangement of screens by itself. No Windows setting is changed. `wincpp-shell` (installer component `shell`; it does nothing without the `taskbar` and `desktop` components) starts at sign-in, ends Explorer's taskbar and desktop once the WinCpp ones are on screen, and starts Explorer again if either goes away (it runs as two copies that watch each other, and changes no Windows setting); `wincpp-shell --restore` brings Explorer back by hand |
| `apps/dock/` | `wincpp-dock`: the taskbar's look beyond the style: a bar or a floating dock, glass (the screen behind shows through, blurred; also in the Start menu and the search card) or solid, and the tint. Written to the settings file at each click |
| `apps/files/` | `wincpp-files`: the file manager; file operations go through the shell, so deletes land in the Recycle Bin and can be undone |
| `apps/events/` | `wincpp-events`: event viewer; a log is cleared only after its copy is saved |
| `apps/devices/` | `wincpp-devices`: device manager; devices Windows needs can't be disabled or removed |
| `apps/notify/` | `wincpp-notify`: a notification card in the screen corner, and the notification centre with its history |
| `apps/player/` | `wincpp-player`: audio and video with the codecs Windows has, playlists, `.srt` subtitles |
| `apps/disks/` | `wincpp-disks`: disks, partitions and volumes; never changes the system drive, and asks for the letter to be typed before it destroys anything |
| `apps/taskmgr/` | `wincpp-taskmgr`: task manager; so far the Processes, Performance, App history, Startup, Users, Details, Services, Rules, "What is slow", "Worth a look" and Boost pages, and a tray icon. Boost (administrator only): the Game and Work profiles stop services and close programs and start them again, the memory cache is dropped now or by a watch task, unneeded shell processes are kept from starting, and the tweak groups of `wincpp-debloat` are switched. Everything is put back by "Turn off" and by uninstalling |
| `apps/settings/` | `wincpp-settings`: settings, twelve pages |
| `apps/launcher/` | `wincpp-launcher`: the Alt+Space search card (programs, sums, files, `text:` inside files, `>` Run mode, history) and the Lua mods (`mods/README.md`) |
| `apps/search/` | `wincpp-search`: file search by name and, with `text:`, inside files (plain text, Office, PDF); `--serve X:` runs the index server of a drive (MFT scan, then the change journal) |
| `apps/purge/` | `wincpp-purge`: removes bundled Store apps and telemetry tasks for good (no undo, by design) |
| `tests/` | Catch2 tests; `tests/fuzz/` has libFuzzer targets for the MFT and journal parsers |
| `scripts/` | `build.ps1` (configure, build, test), `gen-texts.ps1` (language files to a header) |

## Updates and signing

- A release is a folder with the exes, `manifest.txt` (version and SHA-256 of each exe) and `manifest.sig`, the
  owner's ed25519 signature of the manifest. `wincpp-installer update [--check]` fetches both over https, checks the
  signature, refuses an older release, replaces only installed files whose hash differs, and writes `version.txt` last.
- The `updates` component runs `wincpp-installer autoupdate` as SYSTEM at sign-in.
- The owner's side is `wincpp-sign` (`keygen`, `manifest`, `sign`, `verify`). It is never installed.
- A build updates itself only when it was configured with `-DWINCPP_UPDATE_URL=https://...` and
  `-DWINCPP_UPDATE_KEY=<public key hex>`. Without them `update` says so and changes nothing.
- The same key signs the list of reviewed mods (`mods/README.md`).

## Build and test

Needs Visual Studio 2022 (or its Build Tools) with the C++ workload, CMake, Ninja and vcpkg.

```powershell
powershell -ExecutionPolicy Bypass -File cpp\scripts\build.ps1                    # release build + tests
powershell -ExecutionPolicy Bypass -File cpp\scripts\build.ps1 -Preset asan       # AddressSanitizer
powershell -ExecutionPolicy Bypass -File cpp\scripts\build.ps1 -Preset analyze    # MSVC /analyze
powershell -ExecutionPolicy Bypass -File cpp\scripts\build.ps1 -Preset fuzz -NoTest
```

The exes land in `cpp\build\<preset>\bin`. Warnings are errors (`/W4 /WX`).

The tests write only to a temporary folder and to `HKCU\Software\WinCppTests`, and remove both.

## Try it

```powershell
cd cpp\build\release\bin
.\wincpp-installer.exe list
.\wincpp-installer.exe install du diskmap --dry-run   # shows what would change, changes nothing
.\wincpp-du.exe C: --top 10                            # from an elevated terminal
.\wincpp-diskmap.exe C:                                # asks for administrator rights itself
```

`wincpp-installer install` and `uninstall` change the system (files under `%ProgramFiles%\WinCpp`, an `App Paths`
registry value, a restore point). Each component's journal in `%ProgramFiles%\WinCpp\journal` records what was there
before; `uninstall` plays it back.

## Rules

- A user-visible text gets a key in `common/lang/en.txt` and a line in every other language file. The build fails on a
  missing key or on `{N}` arguments that differ from English. In code: `t(Text::key)`, `tf<Text::key>(args...)`.
  A new language is one more file there plus a line in `kLanguages` of `apps/settings/main.cpp` (a `static_assert` says so).
  `WINCPP_LANG=ja` shows one process in a language without changing the saved one, as `WINCPP_STYLE` does for the style.
- Every shared file format (settings, journal) carries a version; a program that meets another version stops with a
  message instead of guessing.
- A change to Windows goes through `journal::Journal`, which writes the old state down before the change.
- Win32 handles are WIL RAII types; no raw `new` / `delete`. Functions return `Result<T>` with a message in the user's language.
- Logic that needs no Windows call stays in pure functions with tests (`mft.cpp`, `treemap.cpp`, the journal and config parsers).
