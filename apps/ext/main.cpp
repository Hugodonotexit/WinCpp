// wincpp-ext install <name in the store | owner/name | link | folder> [--yes] | remove <id> | update [id] [--yes]
//            | on <id> | off <id> | list | check <folder>
// Extensions from the command line; Settings, Apps, Extensions does the same with a window.
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>

#include <io.h>
#include <stdio.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

#include "extstore.h"

using namespace wincpp;

namespace {

int fail(const std::wstring& message) {
    write_err(message + L"\n");
    return 1;
}

/// Without a person at the keyboard the answer is no.
bool agreed(const ext::Prepared& ready, bool yes) {
    write_out(ext::question(ready) + L"\n");
    if (yes) {
        return true;
    }
    if (_isatty(_fileno(stdin)) == 0) {
        write_err(std::wstring(t(Text::ext_say_yes)) + L"\n");
        return false;
    }
    write_out(L"[y/N] ");
    wchar_t answer[16] = {};
    return fgetws(answer, static_cast<int>(std::size(answer)), stdin) != nullptr && (answer[0] == L'y' || answer[0] == L'Y');
}

int put_in(ext::Prepared& ready, bool yes) {
    if (!agreed(ready, yes)) {
        return 1;
    }
    if (const auto done = ext::install(ext::root(), ready); !done) {
        return fail(done.error().message);
    }
    write_out(tf<Text::ext_installed>(ready.extension.name, ready.extension.release) + L"\n");
    return 0;
}

int list() {
    const std::vector<ext::Installed> all = ext::installed(ext::root());
    if (all.empty()) {
        write_out(std::wstring(t(Text::ext_none)) + L"\n");
    }
    for (const ext::Installed& one : all) {
        std::wstring line = to_wide(one.extension.id) + L"  " + one.extension.release + L"  " + to_wide(one.from);
        if (!one.commit.empty()) {
            line += L"  " + to_wide(std::string_view(one.commit).substr(0, 7));
        }
        line += L"  " + (one.trouble.empty() ? std::wstring(t(one.on ? Text::ext_on : Text::ext_off)) : one.trouble);
        write_out(line + L"\n");
    }
    return 0;
}

int update(std::string_view id, bool yes) {
    int code = 0;
    bool known = id.empty();
    for (const ext::Installed& one : ext::installed(ext::root())) {
        if (!id.empty() && one.extension.id != id) {
            continue;
        }
        known = true;
        auto newer = ext::newer(ext::root(), one);
        if (!newer) {
            code = fail(one.extension.name + L": " + newer.error().message);
        } else if (!newer.value()) {
            write_out(one.extension.name + L": " + std::wstring(t(Text::ext_newest)) + L"\n");
        } else {
            code = std::max(code, put_in(*newer.value(), yes));
        }
    }
    return known ? code : fail(tf<Text::ext_unknown>(to_wide(id)));
}

int check(std::wstring_view typed) {
    std::error_code ec;
    const std::filesystem::path folder = std::filesystem::absolute(typed, ec);
    if (!std::filesystem::is_directory(folder, ec)) {
        return fail(io_error(typed, ERROR_PATH_NOT_FOUND).message);
    }
    const auto ready = ext::prepare(ext::root(), folder.native()); // looks at everything an installation does
    if (!ready) {
        return fail(ready.error().message);
    }
    write_out(ext::question(ready.value()) + L"\n");
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    apply_configured_language();
    std::vector<std::wstring_view> args(argv + (argc > 0 ? 1 : 0), argv + argc);
    const bool yes = std::erase(args, L"--yes") != 0;
    const std::wstring_view command = args.empty() ? L"" : args[0], what = args.size() > 1 ? args[1] : L"";
    if (command == L"list" && args.size() == 1) {
        return list();
    }
    if (command == L"update" && args.size() <= 2) {
        return update(to_utf8(what), yes);
    }
    if (args.size() == 2 && command == L"check") {
        return check(what);
    }
    if (args.size() == 2 && command == L"install") {
        std::error_code ec;
        const std::filesystem::path folder = std::filesystem::absolute(what, ec);
        // "owner/name" could be a folder here too: one is meant only when it holds an extension
        auto ready = ext::prepare(ext::root(), std::filesystem::exists(folder / ext::kManifestName, ec) ? folder.native() : std::wstring(what));
        return ready ? put_in(ready.value(), yes) : fail(ready.error().message);
    }
    if (args.size() == 2 && (command == L"remove" || command == L"on" || command == L"off")) {
        const std::string id = to_utf8(what);
        const auto done = command == L"remove" ? ext::remove(ext::root(), id) : ext::switch_on(ext::root(), id, command == L"on");
        return done ? 0 : fail(done.error().message);
    }
    write_out(std::wstring(t(Text::ext_usage)) + L"\n");
    return args.empty() || command == L"--help" || command == L"-h" || command == L"/?" ? 0 : 2;
}
