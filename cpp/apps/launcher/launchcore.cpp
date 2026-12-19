#include "launchcore.h"

#include <algorithm>
#include <tuple>

#include <wincpp/index.h>
#include <wincpp/utf16.h>

#include "calc.h"

namespace wincpp::launcher {

namespace {

bool ends_with_lnk(std::wstring_view name) {
    return name.size() > 4 && iequals(name.substr(name.size() - 4), L".lnk");
}

} // namespace

std::pair<std::wstring, std::wstring> labels(std::wstring_view path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    std::wstring_view name = slash == std::wstring_view::npos ? path : path.substr(slash + 1);
    const std::wstring_view folder = slash == std::wstring_view::npos ? std::wstring_view() : path.substr(0, slash);
    if (ends_with_lnk(name)) {
        name.remove_suffix(4);
    }
    return {std::wstring(name), std::wstring(folder)};
}

std::vector<Program> programs_from(std::span<const std::wstring> paths) {
    std::vector<Program> out;
    for (const std::wstring& path : paths) {
        const std::size_t slash = path.find_last_of(L"\\/");
        if (!ends_with_lnk(slash == std::wstring::npos ? std::wstring_view(path) : std::wstring_view(path).substr(slash + 1))) {
            continue;
        }
        std::wstring name = labels(path).first;
        const std::string low = index::lower(to_utf8(name));
        if (low.find("uninstall") != std::string::npos) {
            continue; // nobody looks for those by typing
        }
        if (std::none_of(out.begin(), out.end(), [&name](const Program& p) { return iequals(p.name, name); })) {
            out.push_back({std::move(name), path});
        }
    }
    return out;
}

std::vector<Program> match_programs(std::span<const Program> programs, std::span<const std::string> words, std::size_t max) {
    if (words.empty()) {
        return {};
    }
    std::vector<std::tuple<int, std::size_t, std::size_t>> hits; // (name match, length, index)
    for (std::size_t i = 0; i < programs.size(); ++i) {
        const std::string name = index::lower(to_utf8(programs[i].name));
        if (!std::all_of(words.begin(), words.end(), [&name](const std::string& word) { return name.find(word) != std::string::npos; })) {
            continue;
        }
        hits.emplace_back(name == words[0] ? 0 : name.starts_with(words[0]) ? 1 : 2, name.size(), i);
    }
    std::sort(hits.begin(), hits.end());
    std::vector<Program> out;
    for (std::size_t i = 0; i < hits.size() && i < max; ++i) {
        out.push_back(programs[std::get<2>(hits[i])]);
    }
    return out;
}

std::optional<Item> calc_item(std::wstring_view typed) {
    // a plain number or a word is a search, not a sum: something must be worked out
    const bool has_digit = std::any_of(typed.begin(), typed.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
    const bool has_operator = typed.find_first_of(L"+-*/^%(") != std::wstring_view::npos;
    if (!has_digit || !has_operator || typed.size() > 200) {
        return std::nullopt;
    }
    const auto value = calc::eval(typed);
    if (!value) {
        return std::nullopt;
    }
    std::wstring shown = calc::show(*value);
    return Item{Kind::calc, L"= " + shown, std::wstring(typed), std::move(shown)};
}

std::vector<Item> merge(std::optional<Item> calc, std::span<const Program> programs, std::span<const std::wstring> files) {
    std::vector<Item> out;
    if (calc) {
        out.push_back(std::move(*calc));
    }
    for (const Program& program : programs) {
        if (out.size() >= kMaxRows) {
            return out;
        }
        out.push_back({Kind::program, program.name, labels(program.path).second, program.path});
    }
    for (const std::wstring& file : files) {
        if (out.size() >= kMaxRows) {
            break;
        }
        if (std::any_of(out.begin(), out.end(), [&file](const Item& item) { return iequals(item.target, file); })) {
            continue;
        }
        auto [name, folder] = labels(file);
        out.push_back({Kind::file, std::move(name), std::move(folder), file});
    }
    return out;
}

int card_height(std::size_t rows) noexcept {
    const auto shown = static_cast<int>(std::min(rows, kMaxRows));
    return kInputHeight + (shown == 0 ? 0 : shown * kRowHeight + kPad) + kFootHeight;
}

std::optional<std::size_t> row_at(int y, std::size_t rows) noexcept {
    if (y < kInputHeight) {
        return std::nullopt;
    }
    const auto row = static_cast<std::size_t>((y - kInputHeight) / kRowHeight);
    return row < std::min(rows, kMaxRows) ? std::optional<std::size_t>(row) : std::nullopt;
}

std::size_t move_selection(std::size_t selected, int delta, std::size_t rows) noexcept {
    if (rows == 0) {
        return 0;
    }
    const auto count = static_cast<long long>(rows);
    const long long next = ((static_cast<long long>(std::min(selected, rows - 1)) + delta) % count + count) % count;
    return static_cast<std::size_t>(next);
}

} // namespace wincpp::launcher
