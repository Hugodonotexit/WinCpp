# Security policy

## Supported versions

Security fixes go into the latest published release of WinCpp. Update before reporting.

## Reporting a vulnerability

Report privately with GitHub's **Report a vulnerability**:
https://github.com/Hugodonotexit/WinCpp/security/advisories/new

Do not report an undisclosed vulnerability in a public issue, discussion or pull request.

Include, where you can:

- the WinCpp version or commit, and the Windows version;
- what an attacker gains and what they need for it;
- steps to reproduce, or a small proof of concept;
- logs or screenshots with personal data and secrets removed.

Of special interest: anything that lets a program without administrator rights change what the installer, the
updater or a scheduled task of WinCpp runs; a way past the signature check of updates or of the reviewed mods list;
and input from other programs that WinCpp reads (tray messages, pipes, files in folders a user can write to).

There is no bug bounty. Do not access data that is not yours and do not test against other people's systems.
