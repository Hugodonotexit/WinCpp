// wincpp-purge              show what would be removed (nothing is modified)
// wincpp-purge --apply      REMOVE it, for good (administrator). There is no undo: only a log of what went is kept
// wincpp-purge --ask        list, then ask to type YES before removing
// --onedrive / --edge       (with --apply or --ask) also uninstall OneDrive / try to uninstall Edge
//
// What Tiny11 cuts out of the image, done on a running system: bundled Store apps (installed and provisioned, so new
// users do not get them back) and the telemetry scheduled tasks. Never touched: the Store, Settings, the shell hosts and
// runtimes (junk.cpp). Reinstalling an app means Store or winget; deleted tasks do not come back.
// This is the one WinCpp program without a journal: what it removes cannot be put back, and it says so.
#include <algorithm>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

#include "junk.h"
#include "system.h"

using namespace wincpp;

namespace {

void line(std::wstring_view text) {
    write_out(std::wstring(text) + L"\n");
}

std::wstring or_absent(const std::optional<std::filesystem::path>& setup) {
    return setup ? setup->native() : std::wstring(t(Text::purge_not_present));
}

void plan(bool onedrive, bool edge) {
    line(t(Text::purge_dry_run));
    line(L"");
    const auto found = purge::find_apps();
    if (found) {
        for (const purge::App& app : found.value().apps) {
            line(L"  " + (app.provisioned ? tf<Text::purge_app_provisioned>(app.name) : tf<Text::purge_app_installed>(app.name)));
        }
        line(L"  " + tf<Text::purge_apps_found>(found.value().apps.size()));
        if (!found.value().all_users) {
            line(L"  " + std::wstring(t(Text::purge_user_only)));
        }
    } else {
        line(L"  " + found.error().message);
    }
    for (const std::wstring_view task : purge::telemetry_tasks()) {
        if (purge::task_exists(task)) {
            line(L"  " + tf<Text::purge_task>(task));
        }
    }
    if (onedrive) {
        line(L"  OneDrive           " + or_absent(purge::onedrive_setup()));
    }
    if (edge) {
        line(L"  Edge               " + or_absent(purge::edge_setup()));
    }
}

/// An uninstaller's run as a Result: a start failure or an exit code other than 0 is an error.
Result<void> run_setup(const std::filesystem::path& setup, std::wstring_view args) {
    const auto code = run_and_wait(setup, args);
    if (!code) {
        return code.error();
    }
    if (code.value() != 0) {
        return Error{tf<Text::purge_exit_code>(code.value())};
    }
    return {};
}

int apply(bool onedrive, bool edge) {
    if (!is_elevated()) {
        write_err(std::wstring(t(Text::purge_need_admin)) + L"\n");
        return 3;
    }
    const std::filesystem::path log_file = program_data() / L"WinCpp" / L"purge-removed.txt";
    std::string log;
    std::size_t failed = 0;
    const auto did = [&](const std::wstring& what, const Result<void>& done) {
        if (done) {
            line(tf<Text::purge_removed>(what));
            log += to_utf8(what) + "\r\n";
        } else {
            line(tf<Text::purge_failed>(what, done.error().message));
            ++failed;
        }
    };

    const auto found = purge::find_apps();
    if (!found) {
        write_err(found.error().message + L"\n");
        return 1;
    }
    for (const purge::App& app : found.value().apps) {
        did(app.provisioned ? tf<Text::purge_app_provisioned>(app.name) : tf<Text::purge_app_installed>(app.name), purge::remove_app(app));
    }
    for (const std::wstring_view task : purge::telemetry_tasks()) {
        if (purge::task_exists(task)) {
            did(tf<Text::purge_task>(task), purge::delete_task(task));
        }
    }
    if (onedrive) {
        if (const auto setup = purge::onedrive_setup()) {
            kill_processes(L"OneDrive.exe");
            did(L"OneDrive", run_setup(*setup, L"/uninstall"));
        } else {
            line(tf<Text::purge_skip>(L"OneDrive"));
        }
    }
    if (edge) {
        if (const auto setup = purge::edge_setup()) {
            // Windows only lets Edge go outside the EU when this value exists
            (void)reg_write(LR"(HKLM\SOFTWARE\Microsoft\EdgeUpdateDev)", L"AllowUninstall", reg_sz(L""));
            did(std::wstring(t(Text::purge_edge)), run_setup(*setup, L"--uninstall --system-level --verbose-logging --force-uninstall"));
        } else {
            line(tf<Text::purge_skip>(L"Edge"));
        }
    }

    // the log grows over the runs: what an earlier run removed stays listed
    if (!log.empty()) {
        std::string all;
        if (auto old = read_file(log_file); old && old.value()) {
            all = std::move(*old.value());
        }
        (void)write_file_atomic(log_file, all + log);
    }
    line(L"");
    line(tf<Text::purge_done_log>(log_file.native()));
    if (failed > 0) {
        write_err(tf<Text::purge_failed_count>(failed) + L"\n");
        return 1;
    }
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    apply_configured_language();
    const std::vector<std::wstring_view> args(argv + (argc > 0 ? 1 : 0), argv + argc);
    const auto has = [&](std::wstring_view flag) { return std::find(args.begin(), args.end(), flag) != args.end(); };
    if (has(L"--help") || has(L"-h") || has(L"/?")) {
        line(t(Text::purge_usage));
        return 0;
    }
    purge::init();
    const bool onedrive = has(L"--onedrive"), edge = has(L"--edge");
    if (has(L"--ask")) {
        plan(onedrive, edge);
        write_out(L"\n" + std::wstring(t(Text::purge_ask)) + L" ");
        std::wstring answer;
        std::getline(std::wcin, answer);
        int code = 0;
        if (answer == L"YES") {
            code = apply(onedrive, edge);
        } else {
            line(t(Text::purge_nothing));
        }
        line(L"");
        line(t(Text::purge_press_enter));
        std::getline(std::wcin, answer);
        return code;
    }
    if (has(L"--apply")) {
        return apply(onedrive, edge);
    }
    plan(onedrive, edge);
    return 0;
}
