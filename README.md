# WinCpp

Parts of Windows rebuilt as small native programs in C++: a taskbar with a Start menu, a desktop, a file manager, a
task manager, settings, file search, and the tools around them. One installer puts in the ones you choose and
writes down what it changed, so that uninstalling puts Windows back as it was.

WinCpp is a C++ rewrite of [WinRust](https://github.com/Lemxy/WinRust). It does not install next to WinRust:
uninstall that first.

> Early software that can replace your taskbar and desktop. Read [docs/install.md](docs/install.md) before you
> install the `taskbar`, `desktop`, `shell`, `purge` or `debloat` components, and try it in a virtual machine first.

## What is in it

| Component | Program | What it is |
|---|---|---|
| `taskbar` | `wincpp-taskbar` | Taskbar with Start menu, pinned programs, tray, clock; drawn by the graphics card, optional glass |
| `dock` | `wincpp-dock` | The taskbar's look: bar or floating dock, glass or solid, tint |
| `desktop` | `wincpp-desktop` | Desktop icons over a picture or video wallpaper |
| `shell` | `wincpp-shell` | The current user's Winlogon shell: starts the WinCpp taskbar and desktop, runs enabled Windows startup entries, and restores Explorer if WinCpp cannot recover |
| `files` | `wincpp-files` | File manager with tabs, Quick access with your own pinned folders, and drives with their free space; deletes go to the Recycle Bin |
| `taskmgr` | `wincpp-taskmgr` | Task manager: processes, performance, startup, services, rules, and a Boost page |
| `settings` | `wincpp-settings` | Settings: display, sound, network, Wi-Fi, Bluetooth, power, personalization, updates and more |
| `launcher` | `wincpp-launcher` | Alt+Space search card: programs, sums, files, Run mode, Lua mods |
| `search` | `wincpp-search` | File search by name and inside files, with an index of every NTFS drive |
| `notepad` | `wincpp-notepad` | Text editor with tabs that keeps a file's encoding and line ends |
| `terminal` | `wincpp-terminal` | Native PowerShell and CMD terminal using ConPTY, with command history and scrollback |
| `calc` | `wincpp-calc` | Calculator: scientific, programmer, unit converter |
| `photo` | `wincpp-photo` | Picture viewer |
| `player` | `wincpp-player` | Audio and video player with playlists and subtitles |
| `notify` | `wincpp-notify` | Notification cards and a notification centre |
| `panel` | `wincpp-panel` | Quick panel from the taskbar's network, volume and clock: Wi-Fi, Bluetooth, airplane mode, brightness, volume, networks, and a calendar with the events of the calendars Windows keeps |
| `clip` | `wincpp-clip` | Clipboard history on Win+V: the last texts and pictures copied, kept in memory only |
| `snip` | `wincpp-snip` | Screenshot of a part of the screen on Win+Shift+S: to the clipboard and into Pictures\Screenshots |
| `snap` | `wincpp-snap` | Window snapping: drag a window to the top of the screen and drop it on a layout |
| `switch` | `wincpp-switch` | Window switcher on Alt+Tab, with a picture of every window, where Explorer is not the shell |
| `regedit` | `wincpp-regedit` | Registry editor that backs up before it deletes |
| `events` | `wincpp-events` | Event viewer |
| `devices` | `wincpp-devices` | Device manager that protects the devices Windows needs |
| `disks` | `wincpp-disks` | Disks and partitions; never changes the system drive |
| `du`, `diskmap` | `wincpp-du`, `wincpp-diskmap` | What fills an NTFS drive, as a list or as a treemap |
| `debloat` | `wincpp-debloat` | Turns telemetry, ads and background services off, and back on |
| `purge` | `wincpp-purge` | Removes bundled Store apps and telemetry tasks for good (no undo) |
| `updates` | `wincpp-installer` | Looks for a signed update at sign-in |

Twelve languages: English, Čeština, Deutsch, Español, Français, Português, Türkçe, Русский, 日本語, 한국어, 简体中文, 繁體中文.
With no style chosen the windows take the Windows 11 look, light or dark as Windows is set, with your accent colour.

## How fast

One-off measurements on one machine (Ryzen 9 9950X3D, 32 GB, SATA SSD with NTFS, Windows 11 build 26340,
WinCpp built from `main`). Treat them as orders of magnitude, not lab numbers.

![Benchmark: Windows compared with WinCpp](docs/benchmark.svg)

| What | Windows | WinCpp | Difference | How it was measured |
|---|---:|---:|---:|---|
| Find a file name on all of C: | 39,101 ms | 33 ms | 1,185× | `dir /s /b C:\*notepad*` against `wincpp-search notepad`, which searched three drives. The first `dir` run, before Windows had the folders in memory, took 107 s. `wincpp-search` asks its index servers, which stay in memory (about 150 MB here) |
| Open a folder window | 351 ms | 63 ms | 5.6× | From starting `explorer.exe C:\Windows` (with Explorer already running as the shell) or `wincpp-files C:\Windows` until the new window is on screen and answers; 12 and 15 runs |
| Pack 5,000 files into a ZIP | 2.8 s | 0.31 s | 8.9× | 5,000 text files, 25 MB together. Windows: its "Compressed (zipped) folder". WinCpp: "Compress to ZIP" picked from its file manager's menu, which writes the archive itself on all cores (0.2.1) |
| Shell memory | 205 MB | 118 MB | 1.7× | Private working set after about twenty minutes as the shell. Windows: `explorer.exe`. WinCpp: taskbar, desktop and shell (78 MB) plus `ShellAppRuntime.exe` (41 MB), the host of Windows that WinCpp starts so that Store apps open without Explorer |

The middle run of each is shown.

The same four on the same machine with [WinRust](https://github.com/Lemxy/WinRust), the project WinCpp started from:

| What | Windows | WinRust | WinCpp |
|---|---:|---:|---:|
| Find a file name on all of C: | 39,101 ms | 26 ms | 33 ms |
| Open a folder window | 351 ms | 127 ms | 66 ms |
| Pack 5,000 files into a ZIP | 2.8 s | 0.97 s | 0.31 s |
| Shell memory, the shell's own processes | 205 MB | 63 MB | 78 MB |

WinRust was measured after WinCpp was removed; only the folder windows were timed in one session, by turns (which
is why WinCpp shows 66 ms here and 63 ms above). Every run and how it was made: [docs/benchmark.md](docs/benchmark.md).

The ZIP row is from 0.2.1, where the file manager writes ZIP files itself on all cores; with `tar.exe`, as
before, it took 0.89 s. The other rows were measured before 0.2.1 and are not measured again yet: there the
folder window opens a quarter sooner (55 ms in place of 73 ms, not installed) and one question to the search
index takes 2.9 ms in place of 20.4 ms. The figures and what they do not show are in the same document.

## Install

1. Download `WinCpp.exe` from the [latest release](https://github.com/Hugodonotexit/WinCpp/releases/latest) and
   start it. Windows asks for administrator rights.
2. Pick **WinCpp in place of Windows** and press **Install**: everything but the Windows clean-up. Or
   **Programs only**, which replaces and removes nothing in Windows, or **Choose yourself**: the list has four
   groups and is ticked as your PC is.
3. The last page shows how each component went. The WinCpp taskbar, desktop and search card start at once, and
   at every sign-in from then on.

To go back, start `WinCpp.exe` again and press **Remove WinCpp**: every component goes, what they changed in
Windows is put back, and the Windows taskbar and desktop return. One component alone: **Choose yourself**, take
its tick away, **Apply**.

The same from a terminal opened as administrator, with `wincpp-setup.exe` from the same release:

```powershell
.\wincpp-setup.exe list                                # the components and whether they are installed
.\wincpp-setup.exe install files taskmgr --dry-run     # what would change; changes nothing
.\wincpp-setup.exe install files taskmgr notepad calc updates
.\wincpp-setup.exe uninstall files
```

[docs/install.md](docs/install.md) has the details: what each component changes, how to go back, and how to get Explorer back if the taskbar fails.

## Build it yourself

Visual Studio 2022 with the C++ workload and vcpkg, then:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1
```

The exes land in `build\release\bin`. Most run from there without installing. More in [docs/build.md](docs/build.md).

## More

- [docs/install.md](docs/install.md): installing, uninstalling, updating, going back to Explorer
- [docs/build.md](docs/build.md): building, testing, the layout of the code and its rules
- [docs/release.md](docs/release.md): how signed updates work and how a release is made
- [mods/README.md](mods/README.md): writing a mod for the search card
- [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md)


- **Widgets** — clock and calendar, live network adapter details, printer queue controls (refresh, pause, resume and delete), sticky notes and a to-do pad. Notes and tasks are saved under `%LOCALAPPDATA%\\WinCpp`. Right-click the dashboard background to show or hide individual panels. Run `wincpp-widgets.exe --desktop` to place the dashboard on the desktop layer, beneath normal application windows.

## Credits and licence

WinCpp follows the design of WinRust by Lemxy and its contributors, listed in [CONTRIBUTORS.md](CONTRIBUTORS.md).
Licensed under either of [Apache 2.0](LICENSE-APACHE) or [MIT](LICENSE-MIT), at your option.
