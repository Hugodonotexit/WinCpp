# Building WinCpp and finding your way in the code

## What you need

- Windows 10 or 11, x64.
- Visual Studio 2022 or its Build Tools with the C++ workload (MSVC, the Windows SDK, CMake and Ninja come with it).
- [vcpkg](https://github.com/microsoft/vcpkg) in `C:\vcpkg`, in `%USERPROFILE%\vcpkg`, or wherever `VCPKG_ROOT`
  points. The libraries in `vcpkg.json` are built on the first configure, which takes a while once.

## Build and test

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1                    # release build + tests
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -NoTest            # build only
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Preset asan       # AddressSanitizer
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Preset analyze    # MSVC /analyze
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Preset fuzz -NoTest
```

The script finds MSVC and vcpkg by itself; a plain terminal is enough. The exes land in `build\<preset>\bin`,
the one-file installers `WinCpp.exe` (with a window) and `wincpp-setup.exe` (command line) in `build\release\setup`. Warnings are errors (`/W4 /WX`). CI
(`.github/workflows/wincpp.yml`) runs the `release`, `asan` and `analyze` presets.

The tests write only to a temporary folder and to `HKCU\Software\WinCppTests`, and remove both.

## Try a build without installing

```powershell
cd build\release\bin
.\wincpp-installer.exe list
.\wincpp-installer.exe install du diskmap --dry-run   # shows what would change, changes nothing
.\wincpp-taskbar.exe                                  # a preview strip; the Windows taskbar stays
.\wincpp-desktop.exe                                  # a preview in a window
..\setup\WinCpp.exe --look                            # the installer's window without administrator rights; Apply changes nothing
.\wincpp-settings.exe
```

Most programs run from the build folder. `docs/install.md` says which options take something of Windows' place.

For one process, without touching the settings file:

| Variable | Effect |
|---|---|
| `WINCPP_STYLE` | the style, e.g. `win11-dark`, `win11-light`, `terminal` |
| `WINCPP_LANG` | the language, e.g. `ja` |
| `WINCPP_GLASS`, `WINCPP_DOCK` | `on` or `off`: glass, and the taskbar as a floating dock |
| `WINCPP_GPU=on`, `off` | `on`: the taskbar, the Start menu and the desktop draw with the graphics card (they use GDI by themselves: the card's driver keeps some 70 MB for a program that uses it). `off`: GDI also where the card would be used, a video wallpaper |
| `WINCPP_MICA=off` | title bars in one colour |
| `WINCPP_SCROLL=windows` | Windows' scroll bars |
| `WINCPP_TASKBAR_START=1` | the preview strip opens its Start menu at once |

## Layout

| Path | What |
|---|---|
| `common/` | `wincpp-common`: texts, settings file, registry, services, processes, change journal, MFT reader, treemap layout |
| `common/lang/` | one file per language (12: en, ru, cs, de, es, fr, ja, ko, pt, tr, zh, zh-TW); `en.txt` is the reference |
| `common/res/icons/` | one icon per program (`<name>.ico` for `wincpp-<name>`); `cmake/wincpp.cmake` puts it into the exe, and every window shows it |
| `ui/` | `wincpp-ui`: the style from the settings file, window and control helpers, the theme every window is painted in, and `gpu.h`: a canvas drawn by the graphics card (Direct2D on Direct3D 11), used by the desktop while a video wallpaper plays, and by the taskbar, the Start menu and the desktop with `WINCPP_GPU=on`. In the Windows 11 styles title bars are Mica (`WINCPP_MICA=off` for one colour) and lists, trees and text boxes get thin scroll bars of our own (`WINCPP_SCROLL=windows` for Windows' bars). With no style named in the settings file the windows take the Windows 11 look (`win11-dark` or `win11-light`, as Windows' apps are set) with Windows' accent colour |
| `installer/` | `wincpp-installer`: install and uninstall through the journal, WinRust detection, restore point. It installs the exes that lie next to it |
| `setup/` | `WinCpp.exe` (`gui.cpp`): the installer with a window, the file people download; what its ticks mean is the pure `installer/choice.*`. `wincpp-setup` (in `build\<preset>\setup`): the same installer with every program inside it, one file to hand out. It unpacks the chosen programs to `%ProgramFiles%\WinCpp\setup-payload`, installs them and removes that folder. Not built by the sanitizer and analysis presets |
| `apps/du/` | `wincpp-du`: the biggest folders and files of an NTFS drive, on the command line |
| `apps/diskmap/` | `wincpp-diskmap`: the same as a treemap window |
| `apps/photo/` | `wincpp-photo`: picture viewer (WIC decoder, GDI window) |
| `apps/debloat/` | `wincpp-debloat`: turns telemetry, ads and background services off through a journal, `--undo` puts them back |
| `apps/calc/` | `wincpp-calc`: calculator with scientific, programmer and unit converter modes |
| `apps/notepad/` | `wincpp-notepad`: tabbed text editor that keeps a file's encoding and line ends |
| `apps/regedit/` | `wincpp-regedit`: registry editor with search and permissions; every delete and rename is backed up to a `.reg` file first |
| `apps/taskbar/` | `wincpp-taskbar`: the taskbar. Without options it is a harmless preview strip; `--replace` hides the Windows taskbar and starts a watchdog that brings it back if the bar dies; `--restore` brings it back by hand. The Start menu lists the programs started from it lately (`%LOCALAPPDATA%\WinCpp\start-history.txt`) and all apps under their first letters (`barcore.*`, tested). The bar and its Start menu are drawn by the graphics card on see-through windows where that works (GDI otherwise); with glass on, the screen behind them is copied, blurred and bent at the rim by a shader of our own (`ui/src/glass.cpp`) |
| `apps/desktop/` | `wincpp-desktop`: the desktop folders as icons over the wallpaper, a picture or a video (chosen in Settings, Personalization; at most 30 frames a second, without sound, resting while a window covers the desktop). GDI draws a picture; for a video the graphics card draws the desktop and decodes the video, whose frames never leave it (`WINCPP_GPU=off`, or a PC without such a card, falls back to GDI). Without options it is a preview in a window; `--desktop` covers the Windows desktop on every screen until it is closed. Icons can be carried to another cell or another screen; their places are kept in `%LOCALAPPDATA%\WinCpp\desktop-places.txt`, for each arrangement of screens by itself. No Windows setting is changed. `wincpp-shell` (installer component `shell`; it does nothing without the `taskbar` and `desktop` components) is the shell Windows starts at sign-in in place of Explorer (the installer names it in Winlogon's `Shell` value): it starts the WinCpp desktop and taskbar, then the programs of the `Run` lists and Startup folders that Task Manager has not switched off (`signin.cpp`; `--dry-run <file>` lists them), starts a taskbar or desktop of ours again when it goes away, and Explorer when that does not help (it runs as two copies that watch each other). Started while Explorer is the shell, it ends Explorer's taskbar and desktop once ours are on screen; `wincpp-shell --restore` brings Explorer back by hand |
| `apps/dock/` | `wincpp-dock`: the taskbar's look beyond the style: a bar or a floating dock, glass (the screen behind shows through, blurred; also in the Start menu) or solid, and the tint. Written to the settings file at each click |
| `apps/files/` | `wincpp-files`: the file manager; file operations go through the shell, so deletes land in the Recycle Bin and can be undone. `zipfile.*` writes and unpacks ZIP archives on all cores (zlib), `packbox.*` shows how far it is. `fileops.*` hands drops on to the shell for the folder under the pointer (`DropSite`). `filecore.*` holds the views, the order and the columns (tested), `newkinds.*` the kinds of new file of the "New" menu, which the desktop shows too (the programs' `ShellNew` keys, tested), `pictures.*` gets the pictures of the icon views on a thread of its own. "Open with" is a list of our own of the programs Windows knows for the file's kind; its last line opens `wincpp-files --pick "<file>"`, a window of ours to pick any program in, which writes the picked path into that file |
| `apps/events/` | `wincpp-events`: event viewer; a log is cleared only after its copy is saved |
| `apps/devices/` | `wincpp-devices`: device manager; devices Windows needs can't be disabled or removed |
| `apps/notify/` | `wincpp-notify`: a notification card in the screen corner (also for the messages of tray icons), and the notification centre with its history and what Windows keeps of other apps' notifications |
| `apps/panel/` | `wincpp-panel`: the quick panel the taskbar opens from its network, volume and clock (`--clock`): switches for Wi-Fi, Bluetooth and airplane mode, brightness (DDC/CI or WMI) and volume sliders, the Wi-Fi networks, a month calendar with the events of Windows' own calendar store (read only; `WINCPP_PANEL_TRIAL=1` with `--stay` shows made-up ones). The switches are the Settings program's modules, built in. `--stay` keeps it open without the keyboard, for a look |
| `apps/clip/` | `wincpp-clip`: clipboard history. Stays in the background (the four programs that do, clipboard history, snapping, window switcher and volume bar, are one process where they are installed together: the first of them in `together::kPrograms` runs the others on its thread, `common/src/together.cpp`; each program's `main.cpp` is a library with a `start()`, its `exe.cpp` the exe), keeps up to 40 texts and pictures in memory (never in a file, never what a program marks as not to be kept), shows them on Win+V and pastes the chosen one. `--show` opens the running one's list; `--stay` with `WINCPP_CLIP_TRIAL=1` shows sample rows and reads no clipboard |
| `apps/snip/` | `wincpp-snip`: freezes the screens, a drag picks a part; the picture goes to the clipboard and as PNG into Pictures\Screenshots. `--full` takes the pointer's screen at once, `--to <file>` writes only that file, `--stay` shows a made-up picture in a small window |
| `apps/snap/` | `wincpp-snap`: window snapping. Stays in the background; while a window is dragged to the top of a screen a card with six layouts drops down, and the window goes into the zone it is dropped on. Keeps out of the way while Windows 11's own card is on (`EnableSnapBar`; the installer turns it off). `--stay` shows the card only |
| `apps/switch/` | `wincpp-switch`: the window switcher. Stays in the background and asks Windows for Alt+Tab, which it gets where Explorer does not hold it; a card shows every window with its picture, Tab and the arrows go through them, letting go of Alt brings the marked one forward, Del closes it. `--stay` shows the card only, with sample cells when `WINCPP_SWITCH_TRIAL=1` |
| `apps/volume/` | `wincpp-volume`: the volume bar. Stays in the background and asks Windows for the volume keys as hotkeys; changes the volume (the Settings program's sound module, built in) and shows it for two seconds. The brightness it only shows, when Windows tells of a new one. `volumecore.*` holds the steps, the places and when a brightness is shown (tested). `--stay` shows the bar with a made-up volume and takes no key |
| `apps/ext/` | Extensions ([extensions.md](extensions.md)). `extcore.*`: the manifest and what is installed, for the taskbar (`apps/taskbar/widgets.*`) and the file manager; `extstore.*`: asking the store, fetching from GitHub, installing, removing, for Settings (`apps/settings/extensions.*`) and `wincpp-ext` |
| `apps/openwith/` | `wincpp-openwith "<file>"`: which program should open this file? The list is the file manager's (`apps/files/openers.h`). Links of Xbox Game Bar end without a window (`openwithcore.*`, tested) |
| `apps/player/` | `wincpp-player`: audio and video with the codecs Windows has, playlists, `.srt` subtitles |
| `apps/disks/` | `wincpp-disks`: disks, partitions and volumes; never changes the system drive, and asks for the letter to be typed before it destroys anything |
| `apps/taskmgr/` | `wincpp-taskmgr`: task manager; so far the Processes, Performance, App history, Startup, Users, Details, Services, Rules, "What is slow", "Worth a look" and Boost pages, and a tray icon. Boost (administrator only): the Game and Work profiles stop services and close programs and start them again, the memory cache is dropped now or by a watch task, unneeded shell processes are kept from starting, and the tweak groups of `wincpp-debloat` are switched. Everything is put back by "Turn off" and by uninstalling |
| `apps/settings/` | `wincpp-settings`: settings in Windows 11's eleven areas with twenty-one pages inside them (`setmodel.h`), and a search over them. `main.cpp` holds the pages that need more than a row and its value; `pages.*` adds the rows for Windows' many smaller settings: the table in `quick.*` (one line per setting: page, group, name, how it is read and written), the tools of Windows that open, app permissions, printers, accounts, the volume of each program (`mixer.*`). `packages.*` lists and removes Store apps and asks `winget` for programs to install; how its table is read and what may stand in its command line is in `setapps.*`, tested. What holds for the whole PC is written by a second process Windows asks about (`machine.*`, `--machine <job>`; its command line is checked in `settweaks.*`, tested) |
| `apps/search/` | `wincpp-search`: file search by name and, with `text:`, inside files (plain text, Office, PDF); `--serve X:` runs the index server of a drive (MFT scan, then the change journal) |
| `apps/purge/` | `wincpp-purge`: removes bundled Store apps and telemetry tasks for good (no undo, by design) |
| `tests/` | Catch2 tests; `tests/fuzz/` has libFuzzer targets for the MFT and journal parsers |
| `tools/sign/` | `wincpp-sign`: the owner's tool for releases (`docs/release.md`); never installed |
| `scripts/` | `build.ps1` (configure, build, test), `gen-texts.ps1` (language files to a header), `release.ps1` (the folder of a signed release) |
| `update-source.cmake` | the owner's public update key and addresses |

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
