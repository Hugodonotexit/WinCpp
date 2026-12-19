# WinCpp mods

A mod is one Lua file that adds your own rows, commands, shortcuts and timers to the search card (Alt+Space).

## Installing a mod

Copy the `.lua` file into `%APPDATA%\WinCpp\mods\` (create the folder if it is not there). The card loads new and
changed files the next time it opens. Delete the file to remove the mod.

Nobody has reviewed a mod for you: read a file before you copy it. What a mod can do is limited to the functions
below, but a mod with the `clipboard` permission reads what you copy, one with the `windows` permission learns
which window you work in, and one with the `typing` permission types text into the program you are in.

Check a file without installing it:

```powershell
& "C:\Program Files\WinCpp\wincpp-launcher.exe" --check my-mod.lua
```

## A mod

```lua
-- name: Copy date
-- author: your-name
-- description: puts today's date on the clipboard
-- permissions: clipboard

command("Copy date", function()
    copy(today())
end)

search(function(q)
    if q == "date" then
        return { title = today(), subtitle = "Enter copies today's date", copy = today() }
    end
end)

hotkey("Win+Shift+D", function()
    copy(today())
end)
```

The comment lines at the top are the mod's head. The file's top level runs once when the mod loads and registers
the blocks; the blocks run later.

## Blocks

| Block | Runs |
|---|---|
| `command("Name", function() ... end)` | from a row in the card: type part of the name |
| `search(function(q) ... end)` | for every text typed into the card. Return nothing, a text, a row, or a list of up to 5 of them |
| `hotkey("Win+Shift+D", function() ... end)` | on a global shortcut. It needs Ctrl, Alt or Win, and cannot be one Windows uses itself |
| `every(60, function() ... end)` | again and again, that many seconds apart (1 to 86400) |
| `on("clipboard", function(text) ... end)` | when text is copied anywhere (not by the mod itself). Needs the `clipboard` permission |
| `on("window", function(title, program) ... end)` | when another window comes to the front: its title and its program's file name, as in `"notepad.exe"`. Needs the `windows` permission |
| `on("battery", function(percent, charging) ... end)` | when the battery's charge or the power cable changes. No permission |
| `expand(":sig", "Best regards")`, `expand(";date", function() return today() end)` | when the abbreviation is typed in any program: it is rubbed out and the text typed in its place. Needs the `typing` permission |
| `widget(30, function() return "text" end)` | every that many seconds (1 to 3600): the text shows on the WinCpp taskbar, left of the tray. One line, up to 60 bytes. No permission |

A row is a table: `{ title = "...", subtitle = "...", copy = "text" }` copies on Enter,
`{ title = "...", open = "https://..." }` opens.

## Functions

| Function | Does | Permission |
|---|---|---|
| `say(text)`, `say(title, text)` | shows a message box | |
| `open(target)` | opens a web page (`https://...`), a Settings page (`ms-settings:...`), a shell folder (`shell:...`), a folder, or a document by its full path. Never a program, a script or a shortcut: it returns `false` | |
| `now()`, `today()`, `time()` | `"2026-12-19 12:34:56"`, `"2026-12-19"`, `"12:34"` | |
| `save(key, value)`, `load(key, default)` | the mod's own memory, kept between restarts: text, numbers, true/false | |
| `setting(key, default)` | a value from `<mod>.settings` next to the mod, which the user edits: lines of `key = value` | |
| `print(...)` | writes a line to `<mod>.log` next to the mod. Errors go there too | |
| `clipboard()` | the text on the clipboard, or `nil` | `clipboard` |
| `copy(text)` | puts text on the clipboard | `clipboard` |

## Limits

- Lua 5.5 with the `string`, `table`, `math` and `utf8` libraries. There is no `io`, `os`, `require`, `debug` or
  coroutine library, and no way to load other code. Note that `load` here is the mod's memory, not Lua's compiler.
- A block has 2 seconds to finish, a `search` block a quarter of a second. One that takes longer is stopped.
- A mod has 32 MB of memory, 50 commands, 20 shortcuts, 20 timers and 8 `on` blocks per event.
- A mod has 50 abbreviations and 4 widgets. An abbreviation is 2 to 32 characters without spaces; its text is at
  most 4000 bytes. Pick ones that no word ends in (`:sig`, not `sig`).
- While any mod has an abbreviation, the card watches the keyboard to see whether the last characters typed end in
  one. They stay in memory, a few dozen at most; they are never stored, shown, or given to a mod: a mod learns only
  that its own abbreviation was typed. Mouse clicks are watched for the same time, only to know that the caret may
  have moved: a click makes the card forget what was typed.
- An `on` block hears of changes only: the same text copied twice, or the same window again, is told once. While
  the mods are busy, only the latest news of each kind is kept. The search card must be running (it is, from
  sign-in on, once installed).
- A mod that asks for a permission this version does not know is not loaded.
- A mod that asks for a permission runs only when it is **reviewed** or **allowed by you**:
  - Reviewed: the file's SHA-256 is in `reviewed.txt`, the list the owner signs after reading each mod
    (`wincpp-sign sign <secret key> reviewed.txt`). The list counts only with a good signature, checked at every load.
  - Allowed: you chose "Allow this file" in the mods window (`wincpp-launcher --mods`). It holds for exactly that
    file: after any edit the mod stops until you allow it again.
- The mods window also fetches the reviewed list and installs reviewed mods, when the build was given a catalogue
  address (`WINCPP_MODS_URL`) and the owner's public key (`WINCPP_UPDATE_KEY`).
