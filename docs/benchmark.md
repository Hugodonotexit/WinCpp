# Measurements

One-off measurements on one machine: Ryzen 9 9950X3D, 32 GB, SATA SSD with NTFS, Windows 11 build 26340, three
screens at 150%. Treat them as orders of magnitude, not lab numbers. The middle run of each is given.

## Windows, WinRust and WinCpp

Measured in December 2026. Windows: before WinCpp was installed. WinRust: the release installed on 21 December
2026, with everything it offers (bar, file manager as the shell, search). WinCpp: v0.2.2 as built on 22 December
2026, installed and signed in with.

![Windows compared with WinCpp](benchmark.svg)

![WinRust compared with WinCpp](benchmark-winrust.svg)

| What | Windows | WinRust | WinCpp | v0.2.0 |
|---|---:|---:|---:|---:|
| Find a file name on all of C: | 39,101 ms | 26 ms | 19 ms | 33 ms |
| Open a folder window | 351 ms | 127 ms | 53 ms | 66 ms |
| Pack 5,000 files into a ZIP | 2.8 s | 0.97 s | 0.31 s | 0.89 s |
| Shell memory in use, the shell's own processes | 205 MB | 63 MB | 3.4 MB | 78 MB |
| Shell memory in use with Windows' host for Store apps | 205 MB | 103 MB | 3.7 MB | 118 MB |
| Shell memory reserved, the shell's own processes | not measured | 73 MB | 51 MB | not measured |

The last column is WinCpp as it was first measured, the version "How each was measured" below describes. What
changed since, and the runs behind the WinCpp column, are under "The changes of 0.2.2, as installed". The ZIP
figure is that of v0.2.1 (see "ZIP" under "Changes since the table").

"In use" is the private working set: what lies in RAM. WinCpp hands memory it has not touched lately back to
Windows, its own and the host's, so its figure is that of an idle shell. "Reserved" is the private bytes: what the
processes have asked for, in RAM or not.

The three were not installed at the same time: Windows and WinCpp were measured first, WinRust after WinCpp was
removed. Only the folder window of WinRust and WinCpp was timed in one session, by turns.

## How each was measured

**Find a file name.** The word `notepad`.

- Windows: `dir /s /b /a C:\*notepad*`, three runs: 107,294 ms (nothing in memory yet), 38,292 ms, 39,101 ms.
- WinRust: `rs.exe notepad`, nine runs, 25 to 37 ms, middle 26 ms.
- WinCpp: `wincpp-search notepad --top 100000`, 33 ms. It could not be run again beside WinRust: its index
  server goes with the uninstall.
- Both search programs ask index servers that stay in memory and cover three drives here. WinRust's took about
  148 MB, WinCpp's about 150 MB. `dir` walks the disk each time. Starting an empty process takes 9 to 13 ms of
  each figure.

**Open a folder window.** From starting the program with `C:\Windows` until a new window is on screen and
answers a message; the window is then closed.

- Windows: `explorer.exe C:\Windows` with Explorer running as the shell, 12 runs, middle 351 ms.
- WinRust: `rust-explorer.exe --new-window C:\Windows`, 15 runs: 193, 162, 158, 158, 157, 154, 146, then 124 to
  127; middle 127 ms.
- WinCpp: `wincpp-files.exe C:\Windows`, 15 runs in turn with WinRust's: 110, then 64 to 69; middle 66 ms.
  Alone, in the earlier session, 63 ms.

**Pack 5,000 files into a ZIP.** 5,000 text files of 200 to 1,400 words, 25.3 MB together, read from memory.

- Windows: its "Compressed (zipped) folder", as "Send to" does it, two runs: 2.7 and 2.8 s.
- WinRust: "Compress to ZIP" of its file manager, picked from its menu by a script, five runs: 1.02, 0.97,
  0.97, 0.97, 0.97 s. From the pick until the finished file can be opened; the file appears after 0.38 s.
  ZIP: 5.3 MB.
- WinCpp in v0.2.0: the command its file manager ran, `tar.exe -a -c -f` as Windows ships it, three runs: 0.93,
  0.89, 0.89 s. ZIP: 5.4 MB.
- WinCpp in v0.2.1: "Compress to ZIP" picked from its menu by a script, five runs, middle 0.31 s. ZIP: 5.1 MB.

**Shell memory.** Private working set, with the shell running for about twenty minutes.

- Windows: `explorer.exe` as the shell, 204.6 MB.
- WinRust: `rust-explorer` 48.5, `topbar` 13.0, `rs-shell` 1.0, `reshell` 0.5: 63 MB.
- WinCpp: `wincpp-taskbar` 43.0 and 0.9 (two processes), `wincpp-desktop` 33.1, `wincpp-shell` 0.7: 78 MB.
- Both start `ShellAppRuntime.exe`, the host of Windows that lets Store apps open without Explorer: 40.1 MB
  under WinRust, 40.6 MB under WinCpp.
- Not counted on either side: the search index servers and the search card. Under WinRust,
  `StartMenuExperienceHost.exe` (57.5 MB) and `SearchHost.exe` (42.8 MB) of Windows were also running; whether
  they ran under WinCpp was not looked at.

## The changes of 0.2.2, as installed

Measured on 22 December 2026 with the build of that day installed over 0.2.1. Search and the folder window were
timed before the first sign-in with it, memory 23 minutes after that sign-in. The same machine and the same ways
of measuring as above.

| What | WinRust | WinCpp 0.2.1 | WinCpp 0.2.2 |
|---|---:|---:|---:|
| Find a file name on all of C: | 26 ms | 28 ms | 19 ms |
| Open a folder window | 127 ms | 66 ms | 53 ms |
| Shell memory in use, the shell's own processes | 63 MB | 2.6 MB | 3.4 MB |
| Shell memory reserved, the same processes | 73 MB | 268 MB | 51 MB |

- Search: `wincpp-search notepad --top 100000`, 21 runs, three times: middle 19.0, 18.8 and 18.3 ms (the last for
  `report 2024`). `whoami.exe`, which does nothing, took 16.8 ms the same way in the same minute, so a search is two
  milliseconds more than starting a program. The 28 ms of 0.2.1 are from the day before, when `whoami.exe` took 22 ms.
- Folder window: 15 runs, 91, 61, 52, 53, 49, 57, 53, 48, 46, 49, 67, 85, 55, 59, 50; middle 53 ms.
- Memory, 23 minutes after the sign-in: `wincpp-taskbar` 1.3 and 0.8 MB in use, 9.0 and 1.9 MB reserved;
  `wincpp-desktop` 0.1 and 37.0 MB; `wincpp-shell` 0.7 and 0.5 MB, 1.5 and 1.2 MB. Together 3.4 MB in use and 51 MB
  reserved. The desktop's 37 MB are the wallpaper at the size of each of the three screens (14.1, 7.9 and 7.9 MB),
  which GDI draws from. Seven minutes after a start, before that sign-in, 6.2 MB were in use. In use is more than
  under 0.2.1 because the bar now draws in its own memory, not the graphics card's.
- `ShellAppRuntime.exe`, Windows' host for Store apps: 0.3 MB in use and 90 MB reserved at the same moment.
- The sign-in: the taskbar and the desktop were started 0.6 s after the sign-in began, and Explorer never ran.
  No such figure was taken for Windows or WinRust.
- The search card, the clipboard history, window snapping and the window switcher: one process, 1.8 MB in use and
  2.4 MB reserved, where 0.2.1 had four with 2.3 MB in use and 7.0 MB reserved together.
- The index server runs at the usual priority (8; 6 under 0.2.1).

## Whole-program optimisation

The release build uses link-time code generation, `/Ob3`, `/Gw`, `/Gy` and `/OPT:REF,ICF`. Measured before and
after: folder window 88.5 and 89 ms, search 54 and 52 ms. The time was spent waiting for Windows, not in our
code. What helped: asking every drive's index at once (54 to 33 ms), and asking Windows for the known folders
and the icon list on side threads while the window is built (88 to 63 ms).

## Changes since the table, not yet measured as installed

Made to get ahead of WinRust where the table shows WinCpp behind, and further ahead where it was not. WinCpp
was not installed when they were made, so the figures are of the build folder's programs and of the parts that
could be run alone, not of the installed programs.

**Search.** The index server compared every name byte by byte and made a lower-case copy of every name that was
not plain ASCII. It now compares sixteen places at once, copies nothing, uses up to 16 threads (8 before), and
each thread hands on only its best thousand names. One question to an index of drive C:'s 1,698,933 names, the
middle of 15 runs (`wincpp-tests "[.bench]"` with `WINCPP_BENCH_NAMES` naming a list of the names):

| Question | Hits | Before | After |
|---|---:|---:|---:|
| `notepad` | 149 | 20.4 ms | 2.9 ms |
| `report 2024` | 0 | 20.4 ms | 2.7 ms |
| `a` | 1,094,890 | 47.8 ms | 11.7 ms |

`wincpp-search` itself takes 11 ms when no server answers (an empty process takes 10 ms), so a whole search
should come to about 15 ms against WinRust's 26 ms. That sum is an estimate until it is measured installed.

**Shell memory.** Nearly all of the taskbar's and the desktop's memory belongs to the graphics driver, which
reserves tens of megabytes for any program that draws with the card: the taskbar preview holds 21 MB in use with
the card and 5 MB without (`WINCPP_GPU=off`), the desktop preview 37 MB and 10 MB. Both now hand the memory they
have not used lately back to Windows, a quarter of a minute after the start and then once a minute, unless the
pointer is on them or they are in front. Private working set of the previews:

| | Before the rest | After it | Reserved (private bytes), unchanged |
|---|---:|---:|---:|
| Taskbar, one bar | 21.0 MB | 6.4 MB | 77 MB |
| Desktop, one window | 37.8 MB | 0.2 MB, 9.6 MB once drawn again | 143 MB |

This lowers what the table's memory row counts (memory in use), not what the programs have reserved. In reserved
memory WinRust stays far ahead: its four shell processes reserve 73 MB together, and it does not draw with the
card. As the shell on three screens the two WinCpp programs should come to well under WinRust's 63 MB in use;
that too is to be measured installed.

**ZIP.** The file manager no longer starts `tar.exe`: it writes the archive itself (`apps/files/zipfile.cpp`,
with zlib). The files are read and compressed on up to 32 threads and written in the order they were picked, so
the same files give the same archive each time. "Compress to ZIP" picked from the file manager's menu by a
script, the way WinRust's was measured, from the pick until the finished file can be opened:

| | Runs | Middle | ZIP |
|---|---|---:|---:|
| WinRust (from the table) | 1.02, 0.97, 0.97, 0.97, 0.97 s | 0.97 s | 5.3 MB |
| WinCpp before, `tar.exe`, same session as the next row | 1.13, 0.96, 0.99 s | 0.99 s | 5.4 MB |
| WinCpp now | 0.31, 0.32, 0.31, 0.31, 0.31 s | 0.31 s | 5.1 MB |

More than four threads gain nothing with files this small: the packing alone (`wincpp-tests "[.zipbench]"` with
`WINCPP_BENCH_ZIP` naming the folder) took 0.72 s with one thread, 0.51 s with two and 0.37 s with four as with
32. The archive was read back with Python's `zipfile` (5,001 entries, every checksum right), with Windows'
`tar.exe` (unpacked, then compared file by file with the originals) and with `Expand-Archive`. Unpacking: see below.
uses `tar.exe`.

**Reserved memory of the desktop (after 0.2.1).** Installed, on three screens, the desktop had 194 MB reserved and
70 threads, the taskbar 74 MB and 39 threads; WinRust's four shell processes reserve 73 MB together. The graphics
driver is the cause: a program that draws with the card gets some 70 MB and forty threads from it, however little it
draws. The desktop's still picture with icons looks the same drawn by GDI, so it now uses the card only once a video
wallpaper is chosen. The preview window: 85 to 92 MB reserved and 46 threads before, 11.8 MB and 9 threads after.
The taskbar and the Start menu no longer use the card either: a preview bar had 71.3 MB reserved and 45 threads with
it, 8.9 MB and 9 threads without. What changes to the eye: the bar's see-through look is Windows' own blur and no
longer a blur of ours, and the corners of the dock's pill are cut, not smoothed. `WINCPP_GPU=on` draws all three with
the card as before; a program that does then asks the driver, when it rests, to give back what it holds (13 MB less
in the desktop preview). As installed on three screens the figures are still to be measured.

**Search from the command line (after 0.2.1).** Timed inside `wincpp-search` as installed: 5.6 ms passed before the
question was sent, on loading `shell32.dll` twice over (to take the command line apart, and to ask for the settings
folder), and the answer took 3 to 17 ms by turns and 200 ms now and then. The libraries are now loaded only by the
paths that need them (0.4 ms before the question is sent). The slow answers came from the server: Windows starts a
task's program below the usual priority for processor and memory, and the server now puts itself back to the usual
one. Against the server of 0.2.1, still running at low priority, by turns, 21 runs each, twice: 39.7 and 27.7 ms
before, 21.8 and 21.5 ms after; `whoami.exe`, which does nothing, takes 17.8 ms the
same way. What the new server's priority adds is to be measured installed.

**Unpacking a ZIP (after 0.2.1).** The file manager reads the archive itself (`apps/files/zipfile.cpp`) and no longer
starts `tar.exe`; files are unpacked on up to 32 threads. `wincpp-tests "[.unzipbench]"` with `WINCPP_BENCH_UNZIP`
naming the archive, against `tar.exe -x -f`, the usual of four or five runs:

| Archive | `tar.exe` | WinCpp |
|---|---:|---:|
| The 5,000 text files of the table, 25.3 MB, 5.3 MB packed | 2.0 s | 1.8 s |
| 48 text files of 20 MB each, 130 MB packed | 0.79 s | 0.34 s |

With thousands of small files the threads gain nothing: one thread takes the same 1.8 s as 32. The time is Windows
making 5,000 new files, about a third of a millisecond each, and that is not ours to shorten. An archive whose entry
would land outside the folder it is unpacked into ("..", a drive, a device name) is refused before anything is
written; a password or a way of packing other than "stored" and "deflated" is refused too, where `tar.exe` knew a few
more.

**The question itself (after 0.2.1).** Two changes in the index server. Its worker threads stay from one question to
the next; before, fifteen were started for every question. And a name is compared 32 places at once where the
processor has AVX2 (asked when the server starts; 16 places otherwise), reading past a short name into the names
that follow it, where before every name shorter than 16 places and the word was compared byte by byte, which is
most names. An index of 1,074,176 names collected from this PC's drive C:, the middle of 15 runs, twice
(`wincpp-tests "[.bench]"`):

| Question | Hits | Before | After |
|---|---:|---:|---:|
| `notepad` | 138 | 2.22 and 2.24 ms | 1.49 and 1.03 ms |
| `report 2024` | 0 | 1.92 and 2.07 ms | 1.25 and 0.91 ms |
| `a` | 760,025 | 8.77 and 9.09 ms | 10.00 and 9.36 ms |

A single letter is not faster: there the time goes into ranking three quarters of a million hits.

**One process for the programs that wait (after 0.2.1).** The search card, the clipboard history, window snapping
and the window switcher were four processes that each keep a hidden window and wait for a key or a drag: 0.5 to
0.7 MB in use and 1.6 to 2.2 MB reserved each, as installed. Installed together they are now one process, the first
of them running the others on its one thread. What that saves is to be measured installed; the price is that a fault
in one of them ends all four until the next sign-in.

**Folder window.** A trace of the start showed where the 66 ms went, and four parts of it did not have to be
waited for:

- The window waited up to 8 ms for the names of the known folders (Desktop, Downloads, ...), which another thread
  asks Windows for. It no longer waits: the side panel takes them when they are there, mostly before the window
  shows.
- The input method (here: Chinese) took 9 ms the first time a control got the keyboard, before anything was
  drawn. The controls now get it right after the first drawing; so does the registration for files dropped on the
  list (3.5 ms).
- The first use of the font (3 to 4 ms) and the loading of the program's icon (3 ms) happen on side threads while
  the window is made.
- The colours were put on every control twice (2 ms).

The build before these changes and the build after, by turns, 15 runs each, twice:

| | Middle of the first 15 | Middle of the second 15 |
|---|---:|---:|
| Before | 73 ms | 73 ms |
| After | 56 ms | 55 ms |

WinRust was no longer installed when this was measured, and Explorer was the shell again, under which the build
from before takes 73 ms and not the 66 ms it took beside WinRust. So 55 ms is not a figure to put beside
WinRust's 127 ms; a quarter less than before is what was measured. The window looks the same, point for point,
in the dark, the light and the terminal look. Not tried by hand: typing with the input method in the first
moment after the window opens. Less than a second later the input method's libraries were loaded as before.
