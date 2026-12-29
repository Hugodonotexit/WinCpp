# Extensions

An extension adds to WinCpp what somebody else made: looks, commands in the file manager's right-click menu, and texts
on the taskbar. It is a GitHub repository with a file named `wincpp-extension.txt` at its top. Nobody has to host
anything else: WinCpp fetches it from GitHub. The [extension store](https://wincpp.zetalon.com/extensions/) is a list of
them, so that they can be found and have short names; it holds no files either.

## Install one

In the store, **Install in WinCpp** opens Settings. Or go to Settings › Apps › Extensions › **Install an extension** and type
its name in the store, or a repository as `owner/name` or its link. A tag, branch or commit can follow: `owner/name@v1.2`. Or
on the command line, with the component `ext` installed:

```text
wincpp-ext install image-tools
wincpp-ext install owner/name
wincpp-ext list
wincpp-ext update              looks for newer versions of all of them
wincpp-ext off <id>            and on <id>, remove <id>
```

Before anything is installed WinCpp shows the name, where it comes from and what it adds, and asks.

**What to know before you say yes.** Looks are only colours. Menu commands and taskbar texts are programs, and they run
with your rights: they can read and change your files and use the internet, like any program you download. WinCpp does
not check them. It does make sure of this:

- What is installed is one exact commit of the repository. Nothing updates by itself; every newer version asks again.
- No code of an extension is loaded into WinCpp's own programs, and a WinCpp program that runs as administrator uses no
  extensions at all.
- An extension cannot be replaced by one with the same id from another repository.
- One that was installed by its name in the store gets the versions the store lists, one from `owner/name` those of the
  repository.
- A link on the web can name an extension of the store and nothing else, and WinCpp asks before it installs it.

Extensions are per user, in `%LOCALAPPDATA%\WinCpp\extensions`.

## Write one

```ini
version=1

[extension]
id=image-tools
name=Image tools
release=1.2.0
about=Makes pictures smaller
author=Your name
needs=0.3.0

[menu.half]
name=Make half as big
run=tools\half.exe --by 2
files=.png .jpg

[widget.memory]
name=Memory in use
run=memory.ps1
click=tools\details.exe

[look.forest]
name=Forest
base=win11-dark
background=#14201a
line=#2b3d33
hover=#22332a
active=#2f4a3c
accent=#5fd38d
text=#e6f2ea
dim=#93a89b
```

The file is UTF-8, at most 64 KB, with at most 32 looks, commands and texts together. Sections and keys WinCpp does not
know are passed over.

| `[extension]` | |
|---|---|
| `id` | 2 to 40 of `a-z`, `0-9` and `-`, a letter first. The same in every version |
| `name`, `release` | what people see; any text |
| `about`, `author` | may be left out |
| `account` | the name of your Zetalon account, for the store; WinCpp does not look at it |
| `needs` | the oldest WinCpp it works with; may be left out |

A **program** (`run`, `click`) is an `.exe` or `.ps1` inside the extension, its path from the top of the repository, without
spaces; what follows are its arguments. It starts in the extension's folder. Do not keep files there: an update replaces
the folder.

**`[menu.<id>]`**: a command in the file manager. `files` says what for: endings (`.png`), `folder`, `*` for every file, or
several of them with spaces between. It is shown when everything selected fits; `folder` also stands for the open folder
when nothing is selected. The full paths of what is selected are added as the last arguments. The program gets a window
if it opens one; a `.ps1` runs in Windows PowerShell 5.1.

**`[widget.<id>]`**: a text on the taskbar, before the tray icons. WinCpp starts the program without a window and shows the
last line it wrote to its output, at most 32 characters, in UTF-8. An empty line hides it. Let the program run on and write
a line when there is news; if it ends, it is started again after a minute. For something that seldom changes, `every=300`
runs it every 300 seconds instead (5 is the least). `click` starts a program when the text is clicked. All of it ends with
the taskbar. For example:

```powershell
while ($true) {
    $os = Get-CimInstance Win32_OperatingSystem
    'RAM {0:N0} %' -f (100 - 100 * $os.FreePhysicalMemory / $os.TotalVisibleMemorySize)
    Start-Sleep 10
}
```

**`[look.<id>]`**: seven colours over one of WinCpp's styles, all of them needed. `base` is `win11-dark`, `win11-light`,
`terminal`, `dock`, `tiling`, `road`, `ruby`, `win98`, `win7`, `oxid` or `normal`, and gives the shapes and the font.
`background` is the windows' colour, `line` borders, `hover` and `active` a button under the pointer and one that is pressed or
chosen, `accent` what stands out, `dim` the less important text.

### Try it

```text
wincpp-ext check .             finds mistakes and says where
wincpp-ext install .           installs the folder as it is
```

After a change, install the folder again.

### Publish it

Push it to a public GitHub repository. `owner/name` installs it then, and a new commit on the main branch is the newer
version people are offered. People who gave a tag or a commit stay on it.

To have it in the store, sign in at [dev.zetalon.com](https://dev.zetalon.com/) with a Zetalon account, put `account=<its name>`
below `[extension]` and give the repository's link. The line shows that the repository is yours; leave it there. A person
looks at the extension before it is listed. Later commits on the main branch get there by themselves within a few hours;
the first one that adds programs is looked at again. The id belongs to the repository that brought it first.

Programs that have to be built need not be in the repository. Put the finished extension, with its
`wincpp-extension.txt`, into a ZIP file, attach that to a release of the same repository, and name it with its SHA-256:

```ini
[package]
zip=https://github.com/owner/name/releases/download/v1.2.0/image-tools.zip
sha256=<64 hex digits: Get-FileHash image-tools.zip>
```

WinCpp then installs what is in the ZIP, and only if the hash fits. A download may have 64 MB, unpacked 512 MB.
