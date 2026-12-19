# WinCpp mods

A mod is one Lua file that adds your own rows, commands, shortcuts and timers to the search card (Alt+Space).

## Installing a mod

Copy the `.lua` file into `%APPDATA%\WinCpp\mods\` (create the folder if it is not there). The card loads new and
changed files the next time it opens. Delete the file to remove the mod.

Nobody has reviewed a mod for you: read a file before you copy it. What a mod can do is limited to the functions
below, but a mod with the `clipboard` permission reads what you copy.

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
- A mod has 32 MB of memory, 50 commands, 20 shortcuts and 20 timers.
- A mod that asks for a permission this version does not know is not loaded.
- A mod that asks for a permission runs only when it is **reviewed** or **allowed by you**:
  - Reviewed: the file's SHA-256 is in `reviewed.txt`, the list the owner signs after reading each mod
    (`wincpp-sign sign <secret key> reviewed.txt`). The list counts only with a good signature, checked at every load.
  - Allowed: you chose "Allow this file" in the mods window (`wincpp-launcher --mods`). It holds for exactly that
    file: after any edit the mod stops until you allow it again.
- The mods window also fetches the reviewed list and installs reviewed mods, when the build was given a catalogue
  address (`WINCPP_MODS_URL`) and the owner's public key (`WINCPP_UPDATE_KEY`).
