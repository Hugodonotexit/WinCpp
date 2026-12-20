#include "snipcore.h"

#include <algorithm>
#include <cstdio>

namespace wincpp::snip {

Box box_of(Point from, Point to, Box within) noexcept {
    Box out{std::min(from.x, to.x), std::min(from.y, to.y), std::max(from.x, to.x) + 1, std::max(from.y, to.y) + 1};
    out.left = std::clamp(out.left, within.left, within.right);
    out.right = std::clamp(out.right, within.left, within.right);
    out.top = std::clamp(out.top, within.top, within.bottom);
    out.bottom = std::clamp(out.bottom, within.top, within.bottom);
    return out;
}

bool worth_taking(Box box, int least) noexcept {
    return box.width() >= least && box.height() >= least;
}

Box around(Box a, Box b) noexcept {
    const bool has_a = a.width() > 0 && a.height() > 0, has_b = b.width() > 0 && b.height() > 0;
    if (!has_a || !has_b) {
        return has_a ? a : has_b ? b : Box{};
    }
    return {std::min(a.left, b.left), std::min(a.top, b.top), std::max(a.right, b.right), std::max(a.bottom, b.bottom)};
}

Point label_spot(Box selection, Box screen, int label_width, int label_height, int gap) noexcept {
    Point at{selection.left, selection.bottom + gap};
    if (at.y + label_height > screen.bottom) {
        at.y = selection.top - gap - label_height;
        if (at.y < screen.top) {
            at = {selection.left + gap, selection.top + gap};
        }
    }
    at.x = std::max(screen.left, std::min(at.x, screen.right - label_width));
    at.y = std::max(screen.top, std::min(at.y, screen.bottom - label_height));
    return at;
}

std::wstring size_text(Box box) {
    return std::to_wstring(std::max(box.width(), 0)) + L" \x00D7 " + std::to_wstring(std::max(box.height(), 0));
}

std::wstring file_name(std::wstring_view title, Moment when, unsigned again) {
    std::wstring out;
    for (const wchar_t c : title) {
        if (c >= 32 && std::wstring_view(L"<>:\"/\\|?*").find(c) == std::wstring_view::npos) {
            out += c;
        }
    }
    wchar_t stamp[40] = {};
    std::swprintf(stamp, std::size(stamp), L"%04d-%02d-%02d %02d%02d%02d", when.year % 10000, when.month % 100, when.day % 100, when.hour % 100, when.minute % 100, when.second % 100);
    if (!out.empty()) {
        out += L' ';
    }
    out += stamp;
    if (again > 0) {
        out += L" (" + std::to_wstring(again + 1) + L")";
    }
    return out + L".png";
}

} // namespace wincpp::snip
