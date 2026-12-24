#include "choice.h"

#include <algorithm>
#include <initializer_list>

namespace wincpp::installer {

namespace {

bool one_of(std::wstring_view id, std::initializer_list<std::wstring_view> list) noexcept {
    return std::find(list.begin(), list.end(), id) != list.end();
}

void set_tick(std::span<Mark> marks, std::wstring_view id, bool on) {
    const std::span<const Component> all = components();
    for (std::size_t i = 0; i < all.size() && i < marks.size(); ++i) {
        if (all[i].id == id) {
            marks[i].ticked = on;
        }
    }
}

} // namespace

Group group_of(const Component& c) noexcept {
    if (one_of(c.id, {L"taskbar", L"windowsstart", L"windowssearch", L"desktop", L"dock", L"shell"})) {
        return Group::shell;
    }
    if (one_of(c.id, {L"files", L"taskmgr", L"settings", L"search", L"notify", L"panel", L"clip", L"snip", L"snap", L"switch", L"volume", L"openwith"})) {
        return Group::replacements;
    }
    if (one_of(c.id, {L"purge", L"debloat", L"gamerecording"})) {
        return Group::cleanup;
    }
    return Group::programs;
}

Text group_name(Group group) noexcept {
    switch (group) {
    case Group::shell:
        return Text::setup_group_shell;
    case Group::replacements:
        return Text::setup_group_replace;
    case Group::cleanup:
        return Text::setup_group_cleanup;
    case Group::programs:
        break;
    }
    return Text::setup_group_programs;
}

bool recommended(const Component& c) noexcept {
    return one_of(c.id, {L"du", L"diskmap", L"photo", L"calc", L"notepad", L"player", L"settings", L"updates"});
}

bool full(const Component& c) noexcept {
    return group_of(c) != Group::cleanup;
}

std::optional<std::wstring_view> starts_with(const Component& c) noexcept {
    if (c.id == L"taskbar") {
        return L"--replace";
    }
    if (one_of(c.id, {L"shell", L"clip", L"snap", L"switch", L"volume"})) {
        return L"";
    }
    return std::nullopt;
}

void tick(std::span<Mark> marks, std::size_t index, bool on) {
    const std::span<const Component> all = components();
    if (index >= all.size() || index >= marks.size()) {
        return;
    }
    marks[index].ticked = on;
    const std::wstring_view id = all[index].id;
    if (on && id == L"shell") {
        set_tick(marks, L"taskbar", true);
        set_tick(marks, L"desktop", true);
    } else if (on && one_of(id, {L"windowsstart", L"windowssearch"})) {
        set_tick(marks, L"taskbar", true);
    } else if (!on && (id == L"taskbar" || id == L"desktop")) {
        set_tick(marks, L"shell", false);
        if (id == L"taskbar") {
            set_tick(marks, L"windowsstart", false);
            set_tick(marks, L"windowssearch", false);
        }
    }
}

Choice choose(std::span<const Mark> marks) {
    const std::span<const Component> all = components();
    Choice choice;
    for (std::size_t i = 0; i < all.size() && i < marks.size(); ++i) {
        const Mark& m = marks[i];
        if (m.ticked && (!m.installed || m.stale)) {
            choice.install.push_back(&all[i]);
        } else if (!m.ticked && m.installed) {
            choice.remove.push_back(&all[i]);
        }
    }
    std::reverse(choice.remove.begin(), choice.remove.end());
    // Windows' Start menu and search may run again before Explorer comes back with the end of `shell`
    std::stable_partition(choice.remove.begin(), choice.remove.end(), [](const Component* c) { return one_of(c->id, {L"windowsstart", L"windowssearch"}); });
    return choice;
}

} // namespace wincpp::installer
