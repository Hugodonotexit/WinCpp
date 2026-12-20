# Where the builds of this repository update themselves from, and whose signature they trust. Filled in by the
# owner; all three values are public. Empty: the value given with -D on the command line is used, or none (such a
# build does not update itself and has no mod catalogue).
#
# The key is the line `wincpp-sign keygen <secret-key-file> <public-key-file>` writes to the public key file. The
# secret key file never comes near this repository: whoever has it can sign an update for every install.
# The addresses are https folders: the update one holds manifest.txt, manifest.sig and the exes of the newest
# release (scripts/release.ps1 makes that folder), the mods one holds reviewed.txt, reviewed.sig and the mods.
# For releases on GitHub: https://github.com/<owner>/<repository>/releases/latest/download

set(WINCPP_OWNER_UPDATE_KEY "019a36c5cdb80088845c586a517c104fcf48d69f037ddae84d7d170b7870274b")
set(WINCPP_OWNER_UPDATE_URL "https://github.com/Hugodonotexit/WinCpp/releases/latest/download")
set(WINCPP_OWNER_MODS_URL "")
