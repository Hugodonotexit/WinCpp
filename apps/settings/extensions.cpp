#include "extensions.h"

#include <memory>
#include <utility>

#include <shellapi.h>

#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/style.h>
#include <wincpp/ui/ui.h>

#include "extstore.h"

namespace wincpp::settings {

using namespace wincpp::ui;

namespace {

enum : unsigned { kGet, kNewer, kStore, kListFirst = 100, kSwitch = 0, kRemove, kLookFirst, kEach = 40 };
static_assert(kLookFirst + ext::kMaxParts <= kEach);

std::vector<ext::Installed> g_shown; // in the order of the rows
bool g_busy = false;                 // one thing at a time

using Ready = std::shared_ptr<std::vector<ext::Prepared>>;

void done(HWND main, const std::wstring& trouble) {
    g_busy = false;
    if (!trouble.empty()) {
        info(main, trouble);
    }
}

/// Asks about each one that was fetched, then installs those with a yes. `trouble`: what went wrong before.
void ask_and_install(HWND main, const Ready& ready, std::wstring trouble, const Later& later) {
    std::erase_if(*ready, [main](const ext::Prepared& one) { return !confirm(main, ext::question(one)); });
    if (ready->empty()) {
        done(main, trouble);
        return;
    }
    later(main, [ready, trouble = std::move(trouble)]() -> std::function<void(HWND)> {
        std::wstring said = trouble;
        for (ext::Prepared& one : *ready) {
            if (const auto put = ext::install(ext::root(), one); !put) {
                said += (said.empty() ? L"" : L"\n") + one.extension.name + L": " + put.error().message;
            }
        }
        ready->clear(); // their folders go here, not on the window's thread
        return [said](HWND window) { done(window, said); };
    });
}

void look_for_newer(HWND main, const Later& later) {
    g_busy = true;
    later(main, [later]() -> std::function<void(HWND)> {
        const Ready ready = std::make_shared<std::vector<ext::Prepared>>();
        std::wstring trouble;
        for (const ext::Installed& one : ext::installed(ext::root())) {
            if (one.commit.empty()) {
                continue; // from a folder of this PC: its author installs it again when it is ready
            }
            auto newer = ext::newer(ext::root(), one);
            if (!newer) {
                trouble += (trouble.empty() ? L"" : L"\n") + one.extension.name + L": " + newer.error().message;
            } else if (newer.value()) {
                ready->push_back(std::move(*newer.value()));
            }
        }
        if (ready->empty() && trouble.empty()) {
            trouble = t(Text::set_ext_newest);
        }
        return [ready, trouble, later](HWND window) { ask_and_install(window, ready, trouble, later); };
    });
}

} // namespace

void extension_get(HWND main, std::wstring typed, const Later& later) {
    g_busy = true;
    later(main, [typed = std::move(typed), later]() -> std::function<void(HWND)> {
        auto found = ext::prepare(ext::root(), typed);
        const Ready ready = std::make_shared<std::vector<ext::Prepared>>();
        std::wstring trouble;
        if (found) {
            ready->push_back(std::move(found).value());
        } else {
            trouble = found.error().message;
        }
        return [ready, trouble, later](HWND window) { ask_and_install(window, ready, trouble, later); };
    });
}

std::vector<Row> extension_rows(unsigned first) {
    std::vector<Row> rows;
    rows.push_back({RowKind::header, std::wstring(t(Text::set_ext))});
    rows.push_back({RowKind::action, std::wstring(t(Text::set_ext_get)), std::wstring(t(g_busy ? Text::set_ext_busy : Text::set_home_ext)), false, !g_busy, first + kGet, 0, std::wstring(t(Text::set_do_install))});
    rows.push_back({RowKind::action, std::wstring(t(Text::set_ext_store)), std::wstring(t(Text::set_ext_store_hint)), false, true, first + kStore, 0, std::wstring(t(Text::set_do_open))});
    g_shown = ext::installed(ext::root());
    if (g_shown.empty()) {
        rows.push_back({RowKind::info, std::wstring(t(Text::ext_none))});
        return rows;
    }
    rows.push_back({RowKind::action, std::wstring(t(Text::set_ext_newer)), std::wstring(t(Text::set_ext_newer_hint)), false, !g_busy, first + kNewer});
    const std::string worn = palette_from();
    for (std::size_t i = 0; i < g_shown.size() && kListFirst + (i + 1) * kEach <= kExtensionIds; ++i) {
        const ext::Installed& one = g_shown[i];
        const unsigned ids = first + kListFirst + static_cast<unsigned>(i) * kEach;
        const ext::Extension& is = one.extension;
        rows.push_back({RowKind::header, is.name});
        if (one.trouble.empty()) {
            rows.push_back({RowKind::toggle, is.about.empty() ? ext::parts_text(is) : is.about, L"", one.on, !g_busy, ids + kSwitch});
            for (std::size_t k = 0; k < is.looks.size(); ++k) {
                const bool used = worn == is.id + "/" + is.looks[k].id;
                rows.push_back({RowKind::action, tf<Text::set_ext_look>(is.looks[k].name), used ? std::wstring(t(Text::set_ext_used)) : std::wstring(), false, one.on && !used && !g_busy, ids + kLookFirst + static_cast<unsigned>(k), 0,
                    std::wstring(t(Text::set_ext_use))});
            }
            rows.push_back({RowKind::info, std::wstring(t(Text::set_version)), is.author.empty() ? is.release : is.release + L", " + is.author});
        } else {
            rows.push_back({RowKind::info, one.trouble});
        }
        rows.push_back({RowKind::info, std::wstring(t(Text::set_ext_from)), to_wide(one.from) + (one.commit.empty() ? std::wstring() : L" (" + to_wide(std::string_view(one.commit).substr(0, 7)) + L")")});
        rows.push_back({RowKind::action, is.name, ext::parts_text(is), false, !g_busy, ids + kRemove, 0, std::wstring(t(Text::set_ext_remove))});
    }
    return rows;
}

void extension_clicked(HWND main, unsigned index, const Later& later) {
    if (index == kStore) {
        ShellExecuteW(main, L"open", ext::kStorePage, nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (g_busy) {
        return;
    }
    if (index == kGet) {
        if (const auto typed = prompt(main, t(Text::set_ext_get_ask), L""); typed && typed->find_first_not_of(L' ') != std::wstring::npos) {
            extension_get(main, *typed, later);
        }
        return;
    }
    if (index == kNewer) {
        look_for_newer(main, later);
        return;
    }
    const std::size_t at = index < kListFirst ? g_shown.size() : (index - kListFirst) / kEach;
    if (at >= g_shown.size()) {
        return;
    }
    const ext::Installed& one = g_shown[at];
    const unsigned what = (index - kListFirst) % kEach;
    if (what == kSwitch) {
        if (const auto set = ext::switch_on(ext::root(), one.extension.id, !one.on); !set) {
            info(main, set.error().message);
        }
    } else if (what == kRemove) {
        if (!confirm(main, tf<Text::set_ext_remove_ask>(one.extension.name.empty() ? to_wide(one.extension.id) : one.extension.name))) {
            return;
        }
        g_busy = true;
        later(main, [id = one.extension.id]() -> std::function<void(HWND)> {
            const auto gone = ext::remove(ext::root(), id);
            return [said = gone ? std::wstring() : gone.error().message](HWND window) { done(window, said); };
        });
    } else if (what - kLookFirst < one.extension.looks.size()) {
        ext::wear(one.extension, one.extension.looks[what - kLookFirst]);
    }
}

std::wstring extension_look() {
    const std::string worn = palette_from();
    if (worn.empty()) {
        return {};
    }
    for (const ext::Installed& one : ext::installed(ext::root())) {
        for (const ext::Look& look : one.extension.looks) {
            if (worn == one.extension.id + "/" + look.id) {
                return look.name;
            }
        }
    }
    return to_wide(worn);
}

} // namespace wincpp::settings
