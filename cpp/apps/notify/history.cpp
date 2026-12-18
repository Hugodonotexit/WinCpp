#include "history.h"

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

} // namespace wincpp::notify
