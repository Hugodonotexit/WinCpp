#include "history.h"

#include <algorithm>
#include <cstdint>
#include <cwctype>

namespace wincpp::notify {

namespace {

std::wstring clean(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t& c : out) {
        if (c == L'\t' || c == L'\r' || c == L'\n') {
            c = L' ';
        }
    }
    return out;
}

/// The next tab-separated field; the last one (`rest` true) takes everything that is left.
std::wstring_view take(std::wstring_view& s, bool rest = false) {
    const std::size_t tab = rest ? std::wstring_view::npos : s.find(L'\t');
    const std::wstring_view field = s.substr(0, tab);
    s = tab == std::wstring_view::npos ? std::wstring_view() : s.substr(tab + 1);
    return field;
}

bool blank(std::wstring_view s) {
    return s.find_first_not_of(L" \t\r") == std::wstring_view::npos;
}

/// The text of a piece of XML: entities and CDATA become what they stand for.
std::wstring plain(std::wstring_view s) {
    static constexpr std::wstring_view kData = L"<![CDATA[";
    std::wstring out;
    while (!s.empty()) {
        if (s.starts_with(kData)) {
            const std::size_t end = s.find(L"]]>");
            out += s.substr(kData.size(), end == std::wstring_view::npos ? end : end - kData.size());
            s = end == std::wstring_view::npos ? std::wstring_view() : s.substr(end + 3);
            continue;
        }
        const std::size_t end = s.front() == L'&' ? s.substr(0, 12).find(L';') : std::wstring_view::npos;
        if (end == std::wstring_view::npos) {
            out += s.front();
            s.remove_prefix(1);
            continue;
        }
        const std::wstring_view name = s.substr(1, end - 1);
        std::uint32_t code = 0;
        if (name == L"amp") {
            code = L'&';
        } else if (name == L"lt") {
            code = L'<';
        } else if (name == L"gt") {
            code = L'>';
        } else if (name == L"quot") {
            code = L'"';
        } else if (name == L"apos") {
            code = L'\'';
        } else if (name.size() > 1 && name.front() == L'#') {
            const bool hex = name[1] == L'x' || name[1] == L'X';
            for (const wchar_t c : name.substr(hex ? 2 : 1)) {
                const std::uint32_t digit = c >= L'0' && c <= L'9' ? c - L'0' : hex && c >= L'a' && c <= L'f' ? c - L'a' + 10U : hex && c >= L'A' && c <= L'F' ? c - L'A' + 10U : 99U;
                if (digit == 99U || code > 0x10FFFF) {
                    code = 0;
                    break;
                }
                code = code * (hex ? 16U : 10U) + digit;
            }
        }
        if (code == 0 || code > 0x10FFFF) {
            out += s.substr(0, end + 1); // not one we know: as it stands
        } else if (code > 0xFFFF) {
            out += static_cast<wchar_t>(0xD800 + ((code - 0x10000) >> 10));
            out += static_cast<wchar_t>(0xDC00 + ((code - 0x10000) & 0x3FF));
        } else {
            out += static_cast<wchar_t>(code);
        }
        s.remove_prefix(end + 1);
    }
    return out;
}

void add_lines(std::vector<std::wstring_view>& out, std::wstring_view all) {
    while (!all.empty()) {
        const std::size_t end = all.find(L'\n');
        if (const std::wstring_view l = all.substr(0, end); !blank(l)) {
            out.push_back(l);
        }
        all = end == std::wstring_view::npos ? std::wstring_view() : all.substr(end + 1);
    }
}

} // namespace

Request split_open(std::span<const std::wstring> args) {
    Request out;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == L"--open") {
            if (i + 1 < args.size()) {
                out.open = args[i + 1];
            }
            break;
        }
        if (!out.text.empty()) {
            out.text += L' ';
        }
        out.text += args[i];
    }
    return out;
}

std::wstring line(std::wstring_view time, std::wstring_view title, std::wstring_view text, std::wstring_view open) {
    return clean(time) + L"\t" + clean(title) + L"\t" + clean(text) + L"\t" + clean(open) + L"\n";
}

std::wstring date_label(std::wstring_view date, std::wstring_view today, std::wstring_view yesterday, std::wstring_view today_text, std::wstring_view yesterday_text) {
    if (date == today) {
        return std::wstring(today_text);
    }
    if (date == yesterday) {
        return std::wstring(yesterday_text);
    }
    if (date.size() == 10 && date[4] == L'-' && date[7] == L'-') {
        return std::wstring(date.substr(8, 2)) + L"." + std::wstring(date.substr(5, 2)) + L"." + std::wstring(date.substr(0, 4));
    }
    return std::wstring(date);
}

std::vector<Entry> entries(std::wstring_view all, std::wstring_view today, std::wstring_view yesterday, std::wstring_view today_text, std::wstring_view yesterday_text) {
    std::vector<Entry> out;
    std::optional<std::wstring> day;
    std::size_t notes = 0;
    std::size_t end = all.size();
    while (end > 0 && notes < kShown) {
        // the line that ends at `end`, walking from the newest (last) one up
        const std::size_t before = end == 0 ? std::wstring_view::npos : all.rfind(L'\n', end - 1);
        const std::size_t start = before == std::wstring_view::npos ? 0 : before + 1;
        std::wstring_view l = all.substr(start, end - start);
        end = before == std::wstring_view::npos ? 0 : before;
        if (!l.empty() && l.back() == L'\r') {
            l.remove_suffix(1);
        }
        if (blank(l)) {
            continue;
        }
        const std::wstring_view time = take(l);
        const std::wstring date(time.substr(0, 10));
        if (day != date) {
            day = date;
            Entry heading;
            heading.day = true;
            heading.title = date_label(date, today, yesterday, today_text, yesterday_text);
            out.push_back(std::move(heading));
        }
        Entry note;
        note.time = time.size() > 11 ? time.substr(11) : time;
        note.title = take(l);
        note.text = take(l);
        note.open = take(l, true);
        out.push_back(std::move(note));
        ++notes;
    }
    return out;
}

std::wstring headed(std::wstring_view app, std::wstring_view title) {
    if (title.empty() || title == app) {
        return std::wstring(app);
    }
    return app.empty() ? std::wstring(title) : std::wstring(app) + L" \u00b7 " + std::wstring(title);
}

std::wstring merged(std::wstring_view own, std::wstring_view others) {
    std::vector<std::wstring_view> lines;
    add_lines(lines, own);
    add_lines(lines, others);
    std::ranges::stable_sort(lines, {}, [](std::wstring_view l) { return l.substr(0, l.find(L'\t')); });
    std::wstring out;
    out.reserve(own.size() + others.size() + 2);
    for (const std::wstring_view l : lines) {
        out += l;
        out += L'\n';
    }
    return out;
}

Toast toast_text(std::wstring_view payload) {
    static constexpr std::wstring_view kOpen = L"<text";
    static constexpr std::wstring_view kClose = L"</text>";
    Toast out;
    if (const std::size_t start = payload.find(L"<binding"); start != std::wstring_view::npos) {
        payload.remove_prefix(start);
    }
    payload = payload.substr(0, payload.find(L"</binding>"));
    for (std::size_t at = payload.find(kOpen); at != std::wstring_view::npos; at = payload.find(kOpen)) {
        payload.remove_prefix(at + kOpen.size());
        const std::size_t end = payload.find(L'>');
        if (end == std::wstring_view::npos) {
            break;
        }
        const std::wstring_view tag = payload.substr(0, end);
        payload.remove_prefix(end + 1);
        if (tag.ends_with(L'/') || (!tag.empty() && !iswspace(tag.front()))) {
            continue; // <text/>, or another element whose name only starts so
        }
        const std::size_t close = payload.find(kClose);
        const std::wstring said = plain(payload.substr(0, close));
        payload = close == std::wstring_view::npos ? std::wstring_view() : payload.substr(close + kClose.size());
        if (tag.find(L"attribution") != std::wstring_view::npos || blank(said)) {
            continue;
        }
        if (out.title.empty()) {
            out.title = said;
        } else {
            out.text += (out.text.empty() ? L"" : L" ") + said;
        }
    }
    return out;
}

} // namespace wincpp::notify
