#include "suspect.h"

#include <algorithm>
#include <array>
#include <utility>

#include "procs.h"

namespace wincpp::taskmgr {

namespace {

/// Windows processes that harmful programs like to be mistaken for.
constexpr std::array<std::wstring_view, 12> kSystemNames = {L"svchost.exe", L"lsass.exe", L"csrss.exe", L"winlogon.exe", L"services.exe", L"smss.exe", L"wininit.exe", L"spoolsv.exe",
    L"taskhostw.exe", L"dwm.exe", L"explorer.exe", L"conhost.exe"};

/// Folders from which programs that are here to stay do not usually run.
constexpr std::pair<std::wstring_view, Reason::Folder> kRiskyFolders[] = {{L"\\temp\\", Reason::Folder::temp}, {L"\\downloads\\", Reason::Folder::downloads},
    {L"\\$recycle.bin\\", Reason::Folder::recycle_bin}, {L"\\users\\public\\", Reason::Folder::shared}};

} // namespace

std::wstring short_path(std::wstring_view path) {
    return path.size() <= 70 ? std::wstring(path) : L"\x2026" + std::wstring(path.substr(path.size() - 68));
}

std::vector<Reason> assess(const Facts& facts) {
    std::vector<Reason> out;
    const std::wstring name = lower(facts.name), parent = lower(facts.parent);
    if (!facts.path.empty()) {
        std::wstring file = lower(facts.path);
        std::replace(file.begin(), file.end(), L'/', L'\\');
        std::wstring windows = lower(facts.windows);
        if (!windows.empty() && windows.back() != L'\\') {
            windows.push_back(L'\\'); // "C:\Windows2\x.exe" is not in "C:\Windows"
        }
        const bool in_windows = !windows.empty() && file.starts_with(windows);
        if (std::find(kSystemNames.begin(), kSystemNames.end(), name) != kSystemNames.end() && !in_windows) {
            out.push_back({Reason::Kind::fake_system, Reason::Folder::none, 3, {std::wstring(facts.name), short_path(facts.path)}});
        }
        if (!facts.exists) {
            out.push_back({Reason::Kind::file_gone, Reason::Folder::none, 3, {}});
        }
        Reason::Folder risky = Reason::Folder::none;
        for (const auto& [part, folder] : kRiskyFolders) {
            if (file.find(part) != std::wstring::npos) {
                risky = folder;
                break;
            }
        }
        if (risky != Reason::Folder::none) {
            out.push_back({Reason::Kind::risky_folder, risky, 2, {short_path(facts.path)}});
        }
        // Windows' own files and Store apps are signed through a catalogue, which is not looked up here
        const bool by_catalogue = in_windows || file.find(L"\\program files\\windowsapps\\") != std::wstring::npos;
        if (!by_catalogue) {
            if (facts.signature == Signature::bad) {
                out.push_back({Reason::Kind::signature_bad, Reason::Folder::none, 2, {}});
            } else if (facts.signature == Signature::none) {
                out.push_back(risky != Reason::Folder::none ? Reason{Reason::Kind::unsigned_risky, Reason::Folder::none, 2, {}} : Reason{Reason::Kind::unsigned_file, Reason::Folder::none, 1, {}});
            }
        }
    }
    if (!parent.empty()) {
        if (name == L"svchost.exe" && parent != L"services.exe") {
            out.push_back({Reason::Kind::wrong_parent, Reason::Folder::none, 3, {L"svchost.exe", L"services.exe", std::wstring(facts.parent)}});
        } else if (name == L"lsass.exe" && parent != L"wininit.exe") {
            out.push_back({Reason::Kind::wrong_parent, Reason::Folder::none, 3, {L"lsass.exe", L"wininit.exe", std::wstring(facts.parent)}});
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Reason& a, const Reason& b) { return a.level > b.level; });
    return out;
}

} // namespace wincpp::taskmgr
