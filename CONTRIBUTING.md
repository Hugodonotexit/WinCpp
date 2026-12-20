# Contributing to WinCpp

Bug reports, focused fixes, feature proposals and translations are welcome.

## Before you start

- For a bug or a feature, [open an issue](https://github.com/Hugodonotexit/WinCpp/issues/new) first. Discuss a
  larger change before writing it.
- One pull request is one fix or one feature.
- No unrelated formatting changes and no build output.

## Reporting a bug

- Your Windows version and which WinCpp components are installed (`wincpp-installer list`).
- The steps that lead to the problem and what you expected.
- Error messages or screenshots.

## Building and testing

`docs/build.md` has the tools you need, the commands and the layout of the code. In short:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1                  # release build + tests
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Preset asan     # AddressSanitizer
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Preset analyze  # MSVC /analyze
```

CI runs all three. Warnings are errors. If automated tests do not cover what you changed, say in the pull request
what you checked by hand.

## Changes to Windows

Several components change services, registry values, scheduled tasks, the taskbar or the shell. Try such changes
in a disposable virtual machine, not on the PC you rely on.

A change to Windows goes through `journal::Journal`, which writes the old state down before the change, so that
uninstalling puts it back. Say in the pull request what a user will see and what changes on their system.

## Adding a program

1. `apps/<name>/` with a `CMakeLists.txt` that calls `wincpp_add_exe(wincpp-<name> ...)`, and an
   `add_subdirectory(apps/<name>)` line in the root `CMakeLists.txt`.
2. An icon `common/res/icons/<name>.ico`.
3. A line in `kComponents` of `installer/install.cpp`, with a `comp_<name>` text.
4. The name in `WINCPP_PAYLOAD` of `setup/CMakeLists.txt` and in the artifact list of `.github/workflows/wincpp.yml`.

## Translations

Every user-visible text has a key in `common/lang/en.txt` and a line in each of the other language files. The
build fails on a missing key or on `{0}`, `{1}` arguments that differ from English. A new language is one more
file in `common/lang/` and a line in `kLanguages` of `apps/settings/main.cpp`.

## Pull requests

- Build and run the tests above.
- Summarize the change, link the issue and list what you tested.
- Name compatibility concerns and every change to Windows settings or to what the installer does.
- For a visual change attach a screenshot or a short video.
