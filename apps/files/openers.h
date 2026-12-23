// The programs that can open a file, as Windows knows them: what "Open with" in the file manager and the picker
// (apps/openwith) offer. COM must be started on the calling thread.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include <windows.h>

#include <shobjidl.h>

#include <wil/com.h>

namespace wincpp::files::ops {

struct Opener {
    std::wstring name;
    wil::com_ptr<IAssocHandler> handler;
};
struct Openers {
    std::vector<Opener> recommended; // registered for the file's kind, in Windows' order
    std::vector<Opener> others;      // every other program that says it can open files, by name
};
Openers openers_of(const std::wstring& path);
/// Opens the file with it. False when Windows refused.
bool open_file(const Opener& opener, const std::wstring& path);
/// The same with any program: `"program" "path"`.
bool open_file(HWND owner, const std::wstring& program, const std::wstring& path);
/// Lets the user pick a program in a file-manager window of ours; the owner waits behind it meanwhile.
std::optional<std::wstring> pick_program(HWND owner);

} // namespace wincpp::files::ops
