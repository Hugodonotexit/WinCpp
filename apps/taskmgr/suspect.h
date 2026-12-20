// "Worth a look": processes that look unlike what they claim to be. These are hints for attention, not a virus
// scanner: a match does not mean a program is harmful, and no match does not mean it is not. No Windows call.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::taskmgr {

enum class Signature {
    unknown,  // still being checked, or it cannot be checked
    good,     // a valid digital signature
    none,     // no signature
    bad,      // a signature that is invalid or not trusted
};

struct Reason {
    enum class Kind {
        fake_system,    // the name of a Windows process, the file outside the Windows folder: name, path
        file_gone,      // the file was deleted after the start
        risky_folder,   // runs from a folder programs do not live in: path (which folder: `folder`)
        signature_bad,
        unsigned_risky, // unsigned and in such a folder
        unsigned_file,
        wrong_parent,   // svchost or lsass started by something else: name, who should start it, who did
    } kind = Kind::unsigned_file;
    enum class Folder { none, temp, downloads, recycle_bin, shared } folder = Folder::none;
    int level = 1; // 1 low, 2 medium, 3 high
    std::vector<std::wstring> args;
    bool operator==(const Reason&) const = default;
};

struct Facts {
    std::wstring_view name;    // "svchost.exe"
    std::wstring_view path;    // the program's file; empty when Windows does not tell: nothing about the file is judged
    std::wstring_view parent;  // the name of the process that started it; empty when unknown
    bool exists = true;        // false only when the file is known to be gone
    Signature signature = Signature::unknown;
    std::wstring_view windows; // "C:\Windows"
};

/// The reasons, the gravest first; empty for a process nothing stands out about.
std::vector<Reason> assess(const Facts& facts);
/// A long path with its start cut off: "…\Programs\tool\tool.exe", at most 70 characters.
std::wstring short_path(std::wstring_view path);

} // namespace wincpp::taskmgr
