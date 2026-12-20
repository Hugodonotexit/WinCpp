// Any bytes as a change-journal reply, an index snapshot, a pipe frame and a search answer: none may crash, and
// whatever loads must save to bytes that load to the same index.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/content.h>
#include <wincpp/doctext.h>
#include <wincpp/index.h>
#include <wincpp/pipe.h>

#include "update.h"
#include "barcore.h"

#include <wincpp/barwidgets.h>
#include <wincpp/fingerprint.h>
#include "boost.h"
#include "deskcore.h"
#include "setnet.h"
#include "modcore.h"
#include "runcore.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace wincpp;
    const std::span<const std::uint8_t> bytes(data, size);

    index::Index built;
    index::usn_records(bytes, [&built](const index::Change& change) { built.apply(change); });
    const std::vector<std::string> words = {"a"};
    (void)built.query(words, 'C');

    if (auto loaded = index::Index::load(bytes)) {
        const index::Index& first = loaded.value().index;
        (void)first.query(words, 'C');
        const auto saved = first.snapshot(loaded.value().journal_id, loaded.value().usn);
        const auto again = index::Index::load(saved);
        if (!again || again.value().index.live() != first.live() || again.value().usn != loaded.value().usn) {
            std::abort();
        }
    }
    if (const auto frame = pipe::decode(bytes, pipe::kMaxReply)) {
        if (pipe::encode(frame.value()) != std::vector<std::uint8_t>(data, data + size)) {
            std::abort();
        }
    }
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    (void)index::from_reply(text);
    (void)content::parse(text);
    (void)content::holds(text, "a");
    (void)doctext::inflate(text, 1 << 16);
    (void)doctext::ooxml_text(text);
    (void)doctext::plain_text(text);
    (void)launcher::mods::parse_head(text);
    (void)launcher::mods::parse_hotkey(text);
    (void)launcher::mods::open_kind(text);
    (void)launcher::mods::parse_settings(text);
    (void)launcher::mods::mod_name(text);
    (void)launcher::mods::parse_listed(text, launcher::mods::kReviewedHead);
    if (const auto store = launcher::mods::parse_store(text)) {
        if (launcher::mods::parse_store(launcher::mods::format_store(*store)) != store) {
            std::abort(); // what was read must write and read back the same
        }
    }
    (void)launcher::recent::parse(text);
    (void)update::parse_manifest(text);
    if (const auto tray = taskbar::parse_tray(text)) {
        std::vector<taskbar::TrayIcon> icons;
        (void)taskbar::apply_tray(icons, *tray);
        if (tray->icon.tip.size() > 127 || icons.size() > 1) {
            std::abort();
        }
    }
    (void)taskbar::parse_saved(text);
    if (const auto pins = taskbar::parse_pins(text)) {
        if (taskbar::parse_pins(taskbar::format_pins(*pins)) != pins) {
            std::abort();
        }
    }
    (void)fingerprint::may_hold(text, "phrase");
    if (const auto store = fingerprint::parse(text)) {
        if (fingerprint::parse(fingerprint::format(*store)) != store) {
            std::abort();
        }
    }
    if (content::holds(text, "ab\xD0\xB1") && !fingerprint::may_hold(fingerprint::make(content::searchable(text)), "ab\xD0\xB1")) {
        std::abort(); // the memory must never hide a file that holds the phrase
    }
    if (content::holds(text, "the") && !fingerprint::may_hold(fingerprint::make(content::searchable(text)), "the")) {
        std::abort();
    }
    if (const auto widgets = barwidgets::parse(text)) {
        if (widgets->size() > barwidgets::kMaxWidgets || barwidgets::parse(barwidgets::format(*widgets)) != widgets) {
            std::abort();
        }
    }
    if (const auto places = desktop::parse_places(text)) {
        if (desktop::parse_places(desktop::format_places(*places)) != places) {
            std::abort();
        }
    }
    if (const auto profile = taskmgr::boost::parse_profile(text)) {
        if (taskmgr::boost::parse_profile(taskmgr::boost::format_profile(*profile)) != profile) {
            std::abort();
        }
    }
    (void)settings::night_step(text);
    (void)update::parse_version(text);
    (void)update::unhex(text);
    if (const auto list = content::parse_list_request(text)) {
        (void)built.files_under(list->folder, list->extensions, 'C', 4096);
    }
    return 0;
}
