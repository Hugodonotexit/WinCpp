# Making a release

For the owner of the signing key. Everybody else builds and installs without any of this.

## How updates work

- A release is a folder with the exes, `manifest.txt` (the version and the SHA-256 of each exe) and `manifest.sig`,
  the owner's ed25519 signature of the manifest.
- `wincpp-installer update` fetches both files over https, checks the signature against the public key built into
  it, refuses a release that is not newer than the install, replaces only the installed files whose hash differs
  and writes `version.txt` last. `update --check` only says what it would do.
- The `updates` component runs `wincpp-installer autoupdate` as SYSTEM at sign-in.
- The same key signs the list of reviewed mods (`mods/README.md`).

The public key and the addresses are in `update-source.cmake`. All three values are public; what is filled in
there wins over `-DWINCPP_UPDATE_KEY=...` and `-DWINCPP_UPDATE_URL=...` on the command line. A build with an empty
key or address does not update itself and says so.

## Once: the key pair

```powershell
mkdir $env:USERPROFILE\.wincpp
build\release\bin\wincpp-sign.exe keygen $env:USERPROFILE\.wincpp\update-secret.key $env:USERPROFILE\.wincpp\update-public.key
```

- Put the printed public key into `WINCPP_OWNER_UPDATE_KEY` of `update-source.cmake`.
- Keep `update-secret.key` out of the repository and keep a copy off this PC. Without it no install can be updated
  again; whoever has it can sign an update for every install. `keygen` never writes over an existing file.

## Each release

1. Raise the version in `CMakeLists.txt` (`project(WinCpp VERSION x.y.z ...)`). An install refuses a release that
   is not newer than itself.
2. Run `powershell -ExecutionPolicy Bypass -File scripts\release.ps1`. It
   - stops if the key files are missing, the secret key lies inside the repository, or the public key file is not
     the key in `update-source.cmake`;
   - builds the `release` preset and runs the tests;
   - copies every `wincpp-*.exe` except `wincpp-sign` and `wincpp-tests` to `build\release-out`;
   - writes `manifest.txt`, signs it, and checks the signature the way an install will;
   - adds `WinCpp.exe` (with a window) and `wincpp-setup.exe` (command line), the one-file installers for new
     installs (they are not in the manifest).
3. Upload every file of `build\release-out` to the address in `WINCPP_OWNER_UPDATE_URL`.

With releases on GitHub the address is `https://github.com/<owner>/<repository>/releases/latest/download`: create a
release with the tag `v<version>` and attach all the files. The repository must be public, and the release must not
be a draft or a pre-release, or `latest` does not point to it.

Check from any build: `build\release\bin\wincpp-installer.exe update --check`. Error 404 for `manifest.txt` means
there is no published release at the address yet.

## The tool

```
wincpp-sign keygen <secret-key-file> <public-key-file>
wincpp-sign manifest <release-folder> <version>      version as "v0.2.0"
wincpp-sign sign <secret-key-file> <manifest.txt>    writes manifest.sig next to it
wincpp-sign verify <public-key-file> <manifest.txt>
```

`wincpp-sign` is never installed and never part of a release.
