#include "setsecurity.h"

#include <algorithm>

namespace wincpp::settings {

namespace {

std::wstring decoded(std::wstring_view text) {
    static constexpr std::pair<std::wstring_view, wchar_t> kEntities[] = {{L"&lt;", L'<'}, {L"&gt;", L'>'}, {L"&quot;", L'"'}, {L"&apos;", L'\''}, {L"&amp;", L'&'}};
    std::wstring out;
    for (std::size_t i = 0; i < text.size();) {
        bool found = false;
        for (const auto& [entity, c] : kEntities) {
            if (text.substr(i, entity.size()) == entity) {
                out += c;
                i += entity.size();
                found = true;
                break;
            }
        }
        if (!found) {
            out += text[i++];
        }
    }
    return out;
}

/// The text of <Data Name='name'>, decoded; empty when there is none.
std::wstring data(std::wstring_view xml, std::wstring_view name) {
    for (const wchar_t quote : {L'\'', L'"'}) {
        const std::wstring start = std::wstring(L"<Data Name=") + quote + std::wstring(name) + quote + L">";
        if (const auto at = xml.find(start); at != std::wstring_view::npos) {
            const auto from = at + start.size(), to = xml.find(L"</Data>", from);
            return to == std::wstring_view::npos ? std::wstring() : decoded(xml.substr(from, to - from));
        }
    }
    return {};
}

} // namespace

std::vector<Threat> threats_from(std::span<const std::wstring> event_xml) {
    std::vector<std::wstring> seen;
    std::vector<Threat> out;
    for (const std::wstring& xml : event_xml) {
        const std::wstring id = data(xml, L"Detection ID");
        if (id.empty() || out.size() == 8 || std::find(seen.begin(), seen.end(), id) != seen.end()) {
            continue;
        }
        seen.push_back(id);
        Threat threat;
        threat.name = data(xml, L"Threat Name");
        threat.date = data(xml, L"Detection Time").substr(0, 10);
        threat.action = data(xml, L"Action Name");
        threat.quarantined = data(xml, L"Action ID") == L"2";
        // one detection may list several things ("file:_a; process:_..."): the first is the file
        std::wstring first = data(xml, L"Path");
        first = first.substr(0, first.find(L"; "));
        const auto mark = first.find(L":_");
        threat.path = mark == std::wstring::npos ? first : first.substr(mark + 2);
        out.push_back(std::move(threat));
    }
    return out;
}

Health health_of(long result, int health) noexcept {
    return result != 0 ? Health::unknown : health == 0 ? Health::ok : Health::attention;
}

bool smartscreen_on(const std::optional<std::wstring>& setting, std::optional<std::uint32_t> policy) noexcept {
    return (!setting || *setting != L"Off") && policy != 0U;
}

std::size_t available(std::span<const Update> found) noexcept {
    return static_cast<std::size_t>(std::count_if(found.begin(), found.end(), [](const Update& u) { return !u.optional; }));
}

void toggle_pick(std::vector<std::wstring>& picks, std::wstring_view id) {
    if (const auto at = std::find(picks.begin(), picks.end(), id); at != picks.end()) {
        picks.erase(at);
    } else {
        picks.emplace_back(id);
    }
}

void keep_picks(std::vector<std::wstring>& picks, std::span<const Update> found) {
    std::erase_if(picks, [&found](const std::wstring& pick) {
        return std::none_of(found.begin(), found.end(), [&pick](const Update& u) { return u.optional && u.id == pick; });
    });
}

bool wanted(const Update& update, bool picked, std::span<const std::wstring> picks) noexcept {
    return picked ? update.optional && std::find(picks.begin(), picks.end(), update.id) != picks.end() : !update.optional;
}

} // namespace wincpp::settings
