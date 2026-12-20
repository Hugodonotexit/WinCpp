#include "media.h"

#include <limits>

#include <wincpp/utf16.h>

namespace wincpp::player {

namespace {

constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();

std::wstring_view trim(std::wstring_view s) {
    const std::size_t first = s.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(L" \t\r\n") - first + 1);
}

/// A number of digits only; nothing when empty, not digits, or too large.
std::optional<std::int64_t> number(std::wstring_view s) {
    if (s.empty()) {
        return std::nullopt;
    }
    std::int64_t out = 0;
    for (const wchar_t c : s) {
        if (c < L'0' || c > L'9' || out > (kMax - 9) / 10) {
            return std::nullopt;
        }
        out = out * 10 + (c - L'0');
    }
    return out;
}

/// "01:02:03,500" (or with a dot) -> ticks.
std::optional<std::int64_t> time(std::wstring_view s) {
    s = trim(s);
    const std::size_t mark = s.find_first_of(L",.");
    if (mark == std::wstring_view::npos || s.size() < mark + 4) {
        return std::nullopt;
    }
    const auto ms = number(s.substr(mark + 1, 3));
    if (!ms) {
        return std::nullopt;
    }
    std::int64_t seconds = 0;
    std::wstring_view hms = s.substr(0, mark);
    for (;;) {
        const std::size_t colon = hms.find(L':');
        const auto part = number(hms.substr(0, colon));
        if (!part || seconds > kMax / 60 || seconds * 60 > kMax - *part) {
            return std::nullopt;
        }
        seconds = seconds * 60 + *part;
        if (colon == std::wstring_view::npos) {
            break;
        }
        hms = hms.substr(colon + 1);
    }
    if (seconds > (kMax - kTicks) / kTicks) {
        return std::nullopt;
    }
    return seconds * kTicks + *ms * (kTicks / 1000);
}

/// The line without <...> and {...} tags.
std::wstring plain(std::wstring_view l) {
    std::wstring out;
    bool tag = false;
    for (const wchar_t c : l) {
        if (c == L'<' || c == L'{') {
            tag = true;
        }
        if (!tag) {
            out += c;
        }
        if (c == L'>' || c == L'}') {
            tag = false;
        }
    }
    return out;
}

std::optional<Cue> block(std::wstring_view text) {
    std::optional<Cue> cue;
    while (!text.empty()) {
        const std::size_t end = text.find(L'\n');
        const std::wstring_view l = text.substr(0, end);
        text = end == std::wstring_view::npos ? std::wstring_view() : text.substr(end + 1);
        if (cue) {
            if (!cue->text.empty()) {
                cue->text += L"\r\n";
            }
            cue->text += plain(l);
            continue;
        }
        const std::size_t arrow = l.find(L"-->");
        if (arrow == std::wstring_view::npos) {
            continue; // the block's number, or anything else before the times
        }
        std::wstring_view to = trim(l.substr(arrow + 3));
        to = to.substr(0, to.find_first_of(L" \t")); // position hints may follow the end time
        const auto a = time(l.substr(0, arrow)), b = time(to);
        if (!a || !b) {
            return std::nullopt;
        }
        cue = Cue{*a, *b, {}};
    }
    return cue;
}

bool has_extension(const std::filesystem::path& file, std::span<const std::wstring_view> list) {
    std::wstring ext = file.extension().native();
    if (ext.empty()) {
        return false;
    }
    ext.erase(0, 1);
    for (const std::wstring_view known : list) {
        if (iequals(ext, known)) {
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<Cue> srt(std::wstring_view text) {
    std::wstring clean;
    clean.reserve(text.size());
    for (const wchar_t c : text) {
        if (c != L'\r') {
            clean += c;
        }
    }
    std::vector<Cue> out;
    std::wstring_view rest = clean;
    while (!rest.empty()) {
        const std::size_t gap = rest.find(L"\n\n");
        if (auto cue = block(rest.substr(0, gap))) {
            out.push_back(std::move(*cue));
        }
        rest = gap == std::wstring_view::npos ? std::wstring_view() : rest.substr(gap + 2);
    }
    return out;
}

std::wstring_view cue_at(std::span<const Cue> cues, std::int64_t position) noexcept {
    for (const Cue& cue : cues) {
        if (cue.start <= position && position < cue.end) {
            return cue.text;
        }
    }
    return {};
}

std::vector<std::filesystem::path> m3u(std::wstring_view text, const std::filesystem::path& dir) {
    std::vector<std::filesystem::path> out;
    while (!text.empty()) {
        const std::size_t end = text.find(L'\n');
        const std::wstring_view l = trim(text.substr(0, end));
        text = end == std::wstring_view::npos ? std::wstring_view() : text.substr(end + 1);
        if (!l.empty() && l.front() != L'#' && l.find(L"://") == std::wstring_view::npos) {
            out.push_back(dir / l); // an absolute entry replaces the folder
        }
    }
    return out;
}

bool is_media(const std::filesystem::path& file) {
    static constexpr std::wstring_view kExtensions[] = {L"mp3", L"wav", L"wma", L"m4a", L"aac", L"flac", L"ogg", L"opus", L"mp4", L"m4v", L"mkv", L"avi", L"wmv",
        L"mov", L"webm", L"3gp"};
    return has_extension(file, kExtensions);
}

bool is_playlist(const std::filesystem::path& file) {
    static constexpr std::wstring_view kExtensions[] = {L"m3u", L"m3u8"};
    return has_extension(file, kExtensions);
}

std::optional<std::filesystem::path> neighbour(std::span<const std::filesystem::path> files, const std::filesystem::path& current, int step) {
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (files[i] == current) {
            const auto count = static_cast<long long>(files.size());
            const long long at = ((static_cast<long long>(i) + step) % count + count) % count;
            return files[static_cast<std::size_t>(at)];
        }
    }
    return std::nullopt;
}

std::wstring clock(std::int64_t ticks) {
    const std::int64_t s = ticks < 0 ? 0 : ticks / kTicks;
    wchar_t out[48];
    if (s >= 3600) {
        swprintf_s(out, L"%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    } else {
        swprintf_s(out, L"%lld:%02lld", s / 60, s % 60);
    }
    return out;
}

} // namespace wincpp::player
