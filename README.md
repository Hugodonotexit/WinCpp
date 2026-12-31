<p align="center">
  <img src="docs/logo.svg" alt="WinCpp logo" width="128" height="128">
</p>

<h1 align="center">WinCpp</h1>

<p align="center">
  <a href="https://github.com/sponsors/Hugodonotexit"><img src="https://img.shields.io/badge/Donate-GitHub_Sponsors-ea4aaa?style=for-the-badge&logo=githubsponsors&logoColor=white" alt="Donate through GitHub Sponsors"></a>
</p>

Parts of Windows rebuilt as small native programs in C++: a taskbar with a Start menu, a desktop, a file manager, a
task manager, settings, file search, and the tools around them. One installer puts in the ones you choose and
writes down what it changed, so that uninstalling puts Windows back as it was.

WinCpp is a C++ rewrite of [WinRust](https://github.com/Lemxy/WinRust). It does not install next to WinRust:
uninstall that first.

> Early software that can replace your taskbar and desktop. Read [docs/install.md](docs/install.md) before you
> install the `taskbar`, `desktop`, `shell`, `purge` or `debloat` components, and try it in a virtual machine first.

## Install

1. Download `WinCpp.exe` from the [latest release](https://github.com/Hugodonotexit/WinCpp/releases/latest) and
   start it. Windows asks for administrator rights.
2. Pick **WinCpp in place of Windows** and press **Install**: everything but the Windows clean-up
   (**Everything, with the Windows clean-up** installs the two clean-up programs too). Or
   **Programs only**, which replaces and removes nothing in Windows, or **Choose yourself**: the list has four
   groups and is ticked as your PC is.
3. The last page shows how each component went. The WinCpp taskbar and desktop start at once, and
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

## What is in it

| Component | Program | What it is |
|---|---|---|
| `taskbar` | `wincpp-taskbar` | Taskbar with Start menu (search, recent programs, all apps by letter), pinned programs, tray, clock; optional glass |
| `windowsstart` | none | Keeps the Windows Start menu (`StartMenuExperienceHost`) from running in the background, as the taskbar above has its own; removing it lets it run again |
| `windowssearch` | none | Keeps the Windows search window (`SearchHost`) and its six Edge WebView2 processes from running, as the Start menu above searches; Win+S opens nothing then, or with `shell` the Start menu. Removing it lets them run again |
| `dock` | `wincpp-dock` | The taskbar's look: bar or floating dock, glass or solid, tint |
| `desktop` | `wincpp-desktop` | Desktop icons over a picture or video wallpaper |
| `shell` | `wincpp-shell` | The shell Windows starts at sign-in in place of Explorer: starts the two above and your startup programs, and brings Explorer back if they fail |
| `files` | `wincpp-files` | File manager with tabs, six views from details to extra large icons with previews, Quick access with your own pinned folders, and drives with their free space; cut files turn pale until they are pasted, and a paste asks before it overwrites; files are dragged onto folders and drives, packed and unpacked with a progress window; deletes go to the Recycle Bin |
| `taskmgr` | `wincpp-taskmgr` | Task manager: processes, performance, startup, services, rules, and a Boost page |
| `settings` | `wincpp-settings` | Settings, in the areas you know from Windows 11: display, sound, notifications, power, storage, Bluetooth, mouse, keyboard, printers, network, personalization, apps (uninstall, repair, or add one with `winget`), accounts, time and language, gaming, accessibility, privacy, security and updates, with a search over all of them; what it does not have itself is a row that opens the page in Windows' own Settings |
| `search` | `wincpp-search` | File search by name and inside files, with an index of every NTFS drive |
| `notepad` | `wincpp-notepad` | Text editor with tabs that keeps a file's encoding and line ends |
| `calc` | `wincpp-calc` | Calculator: scientific, programmer, unit converter |
| `photo` | `wincpp-photo` | Picture viewer |
| `player` | `wincpp-player` | Audio and video player with playlists and subtitles |
| `notify` | `wincpp-notify` | Notification centre with the notifications of all apps (Win+N with `shell`), and cards for the messages of tray icons |
| `panel` | `wincpp-panel` | Quick panel from the taskbar's network, volume and clock: Wi-Fi, Bluetooth, airplane mode, brightness, volume, networks, and a calendar with the events of the calendars Windows keeps |
| `clip` | `wincpp-clip` | Clipboard history on Win+V: the last texts and pictures copied, kept in memory only |
| `snip` | `wincpp-snip` | Screenshot of a part of the screen on Win+Shift+S: to the clipboard and into Pictures\Screenshots |
| `snap` | `wincpp-snap` | Window snapping: drag a window to the top of the screen and drop it on a layout |
| `switch` | `wincpp-switch` | Window switcher on Alt+Tab, with a picture of every window, where Explorer is not the shell |
| `volume` | `wincpp-volume` | The bar that shows the volume when a volume key is pressed, and a laptop's brightness where Explorer is not the shell |
| `openwith` | `wincpp-openwith` | Asks which program opens a file of an unknown kind, in place of "Pick an app"; links to a missing Xbox Game Bar end quietly |
| `ext` | `wincpp-ext` | Extensions on the command line: looks, right-click commands and taskbar texts made by others, installed from the [extension store](https://wincpp.zetalon.com/extensions/) or GitHub. Settings › Apps › Extensions does the same with a window; [how to write one](docs/extensions.md) |
| `regedit` | `wincpp-regedit` | Registry editor that backs up before it deletes |
| `events` | `wincpp-events` | Event viewer |
| `devices` | `wincpp-devices` | Device manager that protects the devices Windows needs |
| `disks` | `wincpp-disks` | Disks and partitions; never changes the system drive |
| `du`, `diskmap` | `wincpp-du`, `wincpp-diskmap` | What fills an NTFS drive, as a list or as a treemap |
| `debloat` | `wincpp-debloat` | Turns telemetry, ads and background services off, and back on |
| `purge` | `wincpp-purge` | Removes bundled Store apps and telemetry tasks for good (no undo) |
| `gamerecording` | none | Turns Windows' game recording off, so that Windows stops asking for Xbox Game Bar at a game's start; removing it turns it back on |
| `updates` | `wincpp-installer` | Looks for a signed update at sign-in |

Twelve languages: English, Čeština, Deutsch, Español, Français, Português, Türkçe, Русский, 日本語, 한국어, 简体中文, 繁體中文.
With no style chosen the windows take the Windows 11 look, light or dark as Windows is set, with your accent colour.

## How fast

One-off measurements on one machine (Ryzen 9 9950X3D, 32 GB, SATA SSD with NTFS, Windows 11 build 26340,
WinCpp built from `main`). Treat them as orders of magnitude, not lab numbers.

![Benchmark: Windows compared with WinCpp](docs/benchmark.svg)

| What | Windows | WinCpp | Difference | How it was measured |
|---|---:|---:|---:|---|
| Find a file name on all of C: | 39,101 ms | 19 ms | 2,058× | `dir /s /b C:\*notepad*` against `wincpp-search notepad`, which searched three drives. The first `dir` run, before Windows had the folders in memory, took 107 s. `wincpp-search` asks its index servers, which stay in memory (about 150 MB here) |
| Open a folder window | 351 ms | 53 ms | 6.6× | From starting `explorer.exe C:\Windows` (with Explorer already running as the shell) or `wincpp-files C:\Windows` until the new window is on screen and answers; 12 and 15 runs |
| Pack 5,000 files into a ZIP | 2.8 s | 0.31 s | 8.9× | 5,000 text files, 25 MB together. Windows: its "Compressed (zipped) folder". WinCpp: "Compress to ZIP" picked from its file manager's menu, which writes the archive itself on all cores (0.2.1) |
| Shell memory in use | 205 MB | 3.7 MB | 55× | Private working set after about twenty minutes as the shell. Windows: `explorer.exe`. WinCpp: taskbar, desktop and shell (3.4 MB) plus `ShellAppRuntime.exe` (0.3 MB), the host of Windows that WinCpp starts so that Store apps open without Explorer. WinCpp hands memory it is not using back to Windows, so this is what stays in RAM while the shell is idle; what its own processes have reserved is 51 MB |

The middle run of each is shown. Search, the folder window and memory are of 0.2.2; the ZIP row is of 0.2.1.

The same on the same machine with [WinRust](https://github.com/Lemxy/WinRust), the project WinCpp started from:

![Benchmark: WinRust compared with WinCpp](docs/benchmark-winrust.svg)

| What | Windows | WinRust | WinCpp | WinCpp against WinRust |
|---|---:|---:|---:|---:|
| Find a file name on all of C: | 39,101 ms | 26 ms | 19 ms | 1.4× faster |
| Open a folder window | 351 ms | 127 ms | 53 ms | 2.4× faster |
| Pack 5,000 files into a ZIP | 2.8 s | 0.97 s | 0.31 s | 3.1× faster |
| Shell memory in use, the shell's own processes | 205 MB | 63 MB | 3.4 MB | 19× less |
| Shell memory reserved, the same processes | not measured | 73 MB | 51 MB | 1.4× less |

WinRust was measured on 21 December 2026, after WinCpp was removed, so the two never ran side by side. Starting a
program that does nothing took 17 to 22 ms on this machine on those days, which is most of both search figures.
Every run and how it was made: [docs/benchmark.md](docs/benchmark.md).

The file manager writes ZIP files itself on all cores since 0.2.1; with `tar.exe`, as before, the ZIP row was
0.89 s. In 0.2.0 the search took 33 ms, the folder window 66 ms and the shell had 78 MB in use. What changed, and
what the figures do not show, is in the same document.

## Build it yourself

Visual Studio 2022 with the C++ workload and vcpkg, then:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1
```

The exes land in `build\release\bin`. Most run from there without installing. More in [docs/build.md](docs/build.md).

## More

- [docs/install.md](docs/install.md): installing, uninstalling, updating, going back to Explorer
- [docs/extensions.md](docs/extensions.md): installing extensions and writing your own
- [docs/build.md](docs/build.md): building, testing, the layout of the code and its rules
- [docs/release.md](docs/release.md): how signed updates work and how a release is made
- [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md)

## Credits and licence

WinCpp follows the design of WinRust by Lemxy and its contributors, listed in [CONTRIBUTORS.md](CONTRIBUTORS.md).
Licensed under either of [Apache 2.0](LICENSE-APACHE) or [MIT](LICENSE-MIT), at your option.
