# Measurements

One-off measurements on one machine: Ryzen 9 9950X3D, 32 GB, SATA SSD with NTFS, Windows 11 build 26340, three
screens at 150%. Treat them as orders of magnitude, not lab numbers. The middle run of each is given.

## Windows, WinRust and WinCpp

Measured in December 2026. Windows and WinCpp: WinCpp built from `main` after v0.2.0. WinRust: the release
installed on 21 December 2026, with everything it offers (bar, file manager as the shell, search).

| What | Windows | WinRust | WinCpp |
|---|---:|---:|---:|
| Find a file name on all of C: | 39,101 ms | 26 ms | 33 ms |
| Open a folder window | 351 ms | 127 ms | 66 ms |
| Pack 5,000 files into a ZIP | 2.8 s | 0.97 s | 0.31 s |
| Shell memory, the shell's own processes | 205 MB | 63 MB | 78 MB |
| Shell memory with Windows' host for Store apps | 205 MB | 103 MB | 118 MB |

The ZIP figure of WinCpp is that of v0.2.1 (see "ZIP" under "Changes since the table"); with `tar.exe`, as in v0.2.0, it
was 0.89 s. The other rows are still those of v0.2.0.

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
`tar.exe` (unpacked, then compared file by file with the originals) and with `Expand-Archive`. Unpacking still
uses `tar.exe`.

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
