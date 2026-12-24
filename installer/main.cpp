// wincpp-installer list
// wincpp-installer install <component>... [--dry-run] [--no-restore-point]
// wincpp-installer uninstall <component>...
// Installs the programs that lie next to it. Built as wincpp-setup it carries them inside itself (setup/CMakeLists.txt)
// and unpacks the chosen ones first.
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

#include "install.h"
#include "update.h"
#ifdef WINCPP_SETUP
#include "payload.h"

#include "payload.gen.h"
#endif

using namespace wincpp;

namespace {

void line(std::wstring_view text) {
    write_out(std::wstring(text) + L"\n");
}

void error_line(std::wstring_view text) {
    write_err(std::wstring(text) + L"\n");
}

int list(const installer::Layout& layout) {
    for (const installer::Component& c : installer::components()) {
        const std::wstring_view state = t(installer::is_installed(c, layout) ? Text::inst_state_yes : Text::inst_state_no);
        line(std::wstring(c.id) + L"\t" + std::wstring(state) + L"\t" + std::wstring(t(c.about)));
    }
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    apply_configured_language();
    const std::vector<std::wstring_view> args(argv + (argc > 0 ? 1 : 0), argv + argc);
    if (args.empty() || args[0] == L"--help" || args[0] == L"-h" || args[0] == L"/?") {
        line(t(Text::inst_usage));
        return args.empty() ? 2 : 0;
    }
    installer::Layout layout = installer::system_layout();
#ifdef WINCPP_SETUP
    // In Program Files, as the journal is: a folder a user could write to would let them swap an exe before it is installed.
    layout.source = layout.root / L"setup-payload";
#endif
    const std::wstring_view command = args[0];
    if (command == L"list") {
        return list(layout);
    }
    if (command == L"update" || command == L"autoupdate") {
        // update [--check]: by hand. autoupdate: the scheduled task, as SYSTEM, at sign-in.
        const bool check_only = args.size() == 2 && args[1] == L"--check";
        if (args.size() > (check_only ? 2U : 1U)) {
            error_line(t(Text::inst_usage));
            return 2;
        }
        if (!check_only && !is_elevated()) {
            error_line(t(Text::inst_need_admin));
            return 3;
        }
        if (!check_only) {
            // an update swaps files only: what an earlier version wrote to start its programs at sign-in is
            // brought to what this one writes, once, by the first run of the new installer
            installer::refresh_starts(layout);
        }
        const auto done = update::run(update::built_in(), layout.root, check_only);
        if (!done) {
            error_line(done.error().message);
            return 1;
        }
        if (done.value().up_to_date) {
            line(tf<Text::upd_up_to_date>(to_wide(done.value().version)));
        } else {
            line(check_only ? tf<Text::upd_available>(to_wide(done.value().version), done.value().changed.size()) : tf<Text::upd_done>(to_wide(done.value().version), done.value().changed.size()));
            for (const std::wstring& name : done.value().changed) {
                line(L"  " + name);
            }
        }
        return 0;
    }
    if (command != L"install" && command != L"uninstall") {
        error_line(t(Text::inst_usage));
        return 2;
    }

    bool dry_run = false, restore_point = true;
    std::vector<const installer::Component*> chosen;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == L"--dry-run") {
            dry_run = true;
        } else if (args[i] == L"--no-restore-point") {
            restore_point = false;
        } else if (const installer::Component* c = installer::find_component(args[i])) {
            chosen.push_back(c);
        } else if (const installer::Component* old = command == L"uninstall" ? installer::find_retired(args[i]) : nullptr) {
            chosen.push_back(old);
        } else {
            error_line(tf<Text::inst_unknown_component>(args[i]));
            return 2;
        }
    }
    if (chosen.empty()) {
        error_line(t(Text::inst_usage));
        return 2;
    }
    const bool installing = command == L"install";

    if (installing && dry_run) {
        for (const installer::Component* c : chosen) {
            line(tf<Text::inst_plan>(c->id));
            for (const std::wstring& step : installer::plan(*c, layout)) {
                line(L"  " + step);
            }
        }
        return 0;
    }
    if (!is_elevated()) {
        error_line(t(Text::inst_need_admin));
        return 3;
    }
    if (installing) {
        if (const auto winrust = installer::winrust_dir(program_files())) {
            error_line(tf<Text::inst_winrust_found>(winrust->native()));
            return 4;
        }
    }

#ifdef WINCPP_SETUP
    struct Cleanup {
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    };
    const Cleanup cleanup{installing ? layout.source : std::filesystem::path()}; // remove_all of an empty path does nothing
    if (installing) {
        std::vector<std::wstring_view> names;
        for (const installer::Component* c : chosen) {
            if (c->has_program()) {
                names.push_back(c->exe);
            }
        }
        if (const auto unpacked = installer::unpack(kPayload, names, layout.source); !unpacked) {
            error_line(unpacked.error().message);
            return 1;
        }
    }
#endif

    long long sequence = 0;
    bool point_open = false;
    if (installing && restore_point) {
        const auto point = installer::begin_restore_point(t(Text::inst_restore_point_name));
        if (point) {
            sequence = point.value();
            point_open = true;
        } else {
            error_line(tf<Text::inst_restore_point_failed>(point.error().message));
        }
    }
    if (installing) {
        for (const installer::Component& c : installer::retired()) { // what this version no longer has
            if (installer::is_installed(c, layout) && installer::uninstall(c, layout)) {
                line(tf<Text::inst_uninstalled>(c.id));
            }
        }
    }
    int failures = 0;
    for (const installer::Component* c : chosen) {
        const auto done = installing ? installer::install(*c, layout) : installer::uninstall(*c, layout);
        if (done) {
            line(installing ? tf<Text::inst_installed>(c->id) : tf<Text::inst_uninstalled>(c->id));
        } else {
            error_line(tf<Text::inst_failed>(c->id, done.error().message));
            ++failures;
        }
    }
    if (point_open) {
        installer::end_restore_point(sequence);
    }
    return failures == 0 ? 0 : 1;
}
