#include <wincpp/treemap.h>

#include <algorithm>

namespace wincpp {

std::vector<TreemapCell> squarify(std::span<const TreemapItem> items, double x, double y, double w, double h) {
    std::vector<TreemapCell> out;
    double total = 0;
    for (const TreemapItem& item : items) {
        total += static_cast<double>(item.size);
    }
    if (total <= 0 || w <= 0 || h <= 0) {
        return out;
    }
    out.reserve(items.size());
    const double scale = w * h / total;
    const auto area = [&](std::size_t k) { return static_cast<double>(items[k].size) * scale; };
    std::size_t i = 0;
    while (i < items.size()) {
        if (area(i) <= 0) {
            break; // biggest first: the rest are empty too
        }
        const double side = std::min(w, h);
        // the worst aspect ratio of a strip with area sum `s`, biggest cell `mx` and smallest `mn`
        const auto worst = [side](double s, double mx, double mn) { return std::max(side * side * mx / (s * s), s * s / (side * side * mn)); };
        std::size_t j = i + 1;
        double s = area(i), mx = area(i), mn = area(i);
        double current = worst(s, mx, mn);
        while (j < items.size() && area(j) > 0) {
            const double a = area(j);
            const double next = worst(s + a, std::max(mx, a), std::min(mn, a));
            if (next > current) {
                break;
            }
            s += a;
            mx = std::max(mx, a);
            mn = std::min(mn, a);
            current = next;
            ++j;
        }
        if (w >= h) {
            // a column on the left
            const double cw = s / h;
            double yy = y;
            for (std::size_t k = i; k < j; ++k) {
                const double ch = area(k) / cw;
                out.push_back(TreemapCell{items[k].id, x, yy, x + cw, yy + ch});
                yy += ch;
            }
            x += cw;
            w -= cw;
        } else {
            // a row on top
            const double rh = s / w;
            double xx = x;
            for (std::size_t k = i; k < j; ++k) {
                const double cw = area(k) / rh;
                out.push_back(TreemapCell{items[k].id, xx, y, xx + cw, y + rh});
                xx += cw;
            }
            y += rh;
            h -= rh;
        }
        i = j;
    }
    return out;
}

} // namespace wincpp
