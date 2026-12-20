#include "perfview.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <wincpp/text.h>
#include <wincpp/ui/ui.h>

#include <windowsx.h>

#include "perf.h"
#include "procs.h"

using namespace wincpp;
using namespace wincpp::ui;

namespace wincpp::taskmgr {

namespace {

enum class Kind { cpu, memory, disk, network, gpu };

/// One card of the left column. `key` tells disks and network cards apart and survives their coming and going.
struct Item {
    Kind kind = Kind::cpu;
    std::wstring key;
    std::wstring title, value;
    const History* line = nullptr;
    const History* second = nullptr; // network: what is sent
    double top = 100;
};

struct Traffic {
    History receive, send;
};

struct View {
    HWND window = nullptr;
    wchar_t point = L'.';
    Machine machine;
    PerfSample now;
    History cpu, memory;
    std::map<std::uint64_t, History> gpus; // by the card's number
    std::map<unsigned, History> disks;
    std::map<std::wstring, Traffic> adapters;
    std::vector<Item> items;
    Kind chosen = Kind::cpu;
    std::wstring chosen_key;
    int scroll = 0; // of the cards, in pixels
};
View g;

/// Each kind of card has its own colour, as in Windows' Task Manager: the processor blue, memory purple, disks
/// green, the network orange, the graphics card teal. Tones that read on a dark and on a light ground.
constexpr Colour colour_of(Kind kind) noexcept {
    switch (kind) {
    case Kind::cpu:
        return rgb(56, 152, 236);
    case Kind::memory:
        return rgb(172, 92, 224);
    case Kind::disk:
        return rgb(88, 180, 60);
    case Kind::network:
        return rgb(232, 140, 44);
    default:
        return rgb(40, 188, 172);
    }
}
constexpr Colour kSendColour = rgb(236, 96, 140); // the second line of a network graph

constexpr double kLeastRate = 100.0 * 1024.0; // a network graph never zooms in further than 100 KB/s

int cards_width() {
    return px(220);
}
int card_height() {
    return px(64);
}

std::wstring percent(float value) {
    return format_cpu(value, g.point);
}

/// The cards for what the machine has now.
void build_items() {
    g.items.clear();
    g.items.push_back({Kind::cpu, L"", std::wstring(t(Text::tm_col_cpu)), percent(g.now.cpu), &g.cpu, nullptr, 100});
    g.items.push_back({Kind::memory, L"", std::wstring(t(Text::tm_col_memory)),
        format_gb(g.now.memory_used, g.point) + L" / " + format_gb(g.now.memory_total, g.point), &g.memory, nullptr, 100});
    for (const DiskUse& disk : g.now.disks) {
        const std::wstring number = std::to_wstring(disk.number);
        std::wstring title = tf<Text::tm_perf_disk>(number);
        if (!disk.letters.empty()) {
            title += L" (" + disk.letters + L")";
        }
        g.items.push_back({Kind::disk, number, std::move(title), percent(disk.active), &g.disks[disk.number], nullptr, 100});
    }
    for (const AdapterUse& adapter : g.now.adapters) {
        const Traffic& traffic = g.adapters[adapter.name];
        g.items.push_back({Kind::network, adapter.name, adapter.name, L"\x2193 " + format_rate(adapter.receive, g.point) + L"  \x2191 " + format_rate(adapter.send, g.point),
            &traffic.receive, &traffic.send, graph_top(std::max(traffic.receive.max(), traffic.send.max()), kLeastRate)});
    }
    for (std::size_t i = 0; i < g.now.gpus.size(); ++i) {
        const GpuUse& gpu = g.now.gpus[i];
        // "GPU 0", as Windows counts them; the card's name beside its load
        g.items.push_back({Kind::gpu, std::to_wstring(gpu.card), std::wstring(t(Text::tm_perf_gpu)) + L" " + std::to_wstring(i),
            percent(gpu.load) + (gpu.name.empty() ? L"" : L"  " + gpu.name), &g.gpus[gpu.card], nullptr, 100});
    }
}

const Item& chosen_item() {
    for (const Item& item : g.items) {
        if (item.kind == g.chosen && item.key == g.chosen_key) {
            return item;
        }
    }
    return g.items.front(); // the chosen disk or card is gone: the processor is always there
}

void polyline(HDC dc, const RECT& r, const History& history, double top, Colour colour, bool filled) {
    const int width = r.right - r.left, height = r.bottom - r.top;
    const std::vector<float> values = history.values();
    std::vector<POINT> line;
    for (const Point& p : graph_points(values, width, height, top)) {
        line.push_back({r.left + p.x, r.top + p.y});
    }
    if (line.size() < 2) {
        return;
    }
    if (filled) {
        std::vector<POINT> area = line;
        area.push_back({line.back().x, r.bottom});
        area.push_back({line.front().x, r.bottom});
        const wil::unique_hbrush brush(CreateSolidBrush(mix(palette().bg, colour, 0.22F)));
        const auto old_brush = wil::SelectObject(dc, brush.get());
        const auto old_pen = wil::SelectObject(dc, GetStockObject(NULL_PEN));
        Polygon(dc, area.data(), static_cast<int>(area.size()));
    }
    const wil::unique_hpen pen(CreatePen(PS_SOLID, std::max(px(3) / 2, 1), colour));
    const auto old = wil::SelectObject(dc, pen.get());
    Polyline(dc, line.data(), static_cast<int>(line.size()));
}

void graph(HDC dc, const RECT& r, const Item& item, bool grid) {
    const Palette& p = palette();
    fill(dc, r, p.bg);
    if (grid) {
        const Colour faint = mix(p.bg, p.line, 0.55F);
        for (int i = 1; i < 4; ++i) {
            const int y = r.top + (r.bottom - r.top) * i / 4;
            fill(dc, {r.left, y, r.right, y + 1}, faint);
        }
        for (int i = 1; i < 6; ++i) {
            const int x = r.left + (r.right - r.left) * i / 6;
            fill(dc, {x, r.top, x + 1, r.bottom}, faint);
        }
    }
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, r.left, r.top, r.right, r.bottom);
    if (item.line != nullptr) {
        polyline(dc, r, *item.line, item.top, colour_of(item.kind), true);
    }
    if (item.second != nullptr) {
        polyline(dc, r, *item.second, item.top, kSendColour, false);
    }
    RestoreDC(dc, saved);
    const wil::unique_hbrush frame(CreateSolidBrush(mix(p.line, colour_of(item.kind), 0.6F)));
    FrameRect(dc, &r, frame.get());
}

void paint_cards(HDC dc, const RECT& area) {
    const Palette& p = palette();
    const wil::unique_hfont strong = make_font(L"Segoe UI", 10, FW_SEMIBOLD), tiny = make_font(L"Segoe UI", 9);
    const Item& chosen = chosen_item();
    int y = area.top - g.scroll;
    for (const Item& item : g.items) {
        const RECT card = {area.left + px(6), y + px(3), area.right - px(6), y + card_height() - px(3)};
        y += card_height();
        if (card.bottom < area.top || card.top > area.bottom) {
            continue;
        }
        if (&item == &chosen) {
            round_rect(dc, card, px(8), p.active, colour_of(item.kind));
        }
        const RECT spark = {card.left + px(8), card.top + px(8), card.left + px(72), card.bottom - px(8)};
        graph(dc, spark, item, false);
        {
            const auto old = wil::SelectObject(dc, strong.get());
            label(dc, item.title, {spark.right + px(10), card.top + px(8), card.right - px(6), card.top + px(28)}, p.text, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        }
        const auto old = wil::SelectObject(dc, tiny.get());
        label(dc, item.value, {spark.right + px(10), card.top + px(28), card.right - px(6), card.bottom - px(8)}, mix(p.dim, colour_of(item.kind), 0.7F),
            DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
    }
}

using Facts = std::vector<std::pair<std::wstring, std::wstring>>;

void fact(Facts& facts, Text name, std::wstring value) {
    if (!value.empty()) {
        facts.emplace_back(t(name), std::move(value));
    }
}

/// The figures under the graph of the chosen card, and the line beside its title.
Facts facts_of(const Item& item, std::wstring& subtitle) {
    Facts facts;
    const PerfSample& s = g.now;
    switch (item.kind) {
    case Kind::cpu:
        subtitle = g.machine.cpu_name;
        fact(facts, Text::tm_use, percent(s.cpu));
        fact(facts, Text::tm_speed, format_ghz(g.machine.base_mhz * static_cast<double>(s.cpu_speed) / 100.0, g.point));
        fact(facts, Text::tm_uptime, format_uptime(s.uptime));
        fact(facts, Text::tm_processes, std::to_wstring(s.processes));
        fact(facts, Text::tm_col_threads, std::to_wstring(s.threads));
        fact(facts, Text::tm_col_handles, std::to_wstring(s.handles));
        fact(facts, Text::tm_cores, g.machine.cores > 0 ? std::to_wstring(g.machine.cores) : std::wstring());
        fact(facts, Text::tm_logical, std::to_wstring(g.machine.logical));
        fact(facts, Text::tm_base_speed, format_ghz(g.machine.base_mhz, g.point));
        break;
    case Kind::memory:
        subtitle = format_gb(s.memory_total, g.point);
        fact(facts, Text::tm_in_use, format_gb(s.memory_used, g.point));
        fact(facts, Text::tm_available, format_gb(s.memory_total - std::min(s.memory_used, s.memory_total), g.point));
        fact(facts, Text::tm_committed, format_gb(s.commit_used, g.point) + L" / " + format_gb(s.commit_limit, g.point));
        fact(facts, Text::tm_cached, format_gb(s.cached, g.point));
        fact(facts, Text::tm_paged, format_gb(s.paged_pool, g.point));
        fact(facts, Text::tm_nonpaged, format_gb(s.nonpaged_pool, g.point));
        break;
    case Kind::disk:
        for (const DiskUse& disk : s.disks) {
            if (std::to_wstring(disk.number) == item.key) {
                subtitle = disk.letters;
                fact(facts, Text::tm_active, percent(disk.active));
                fact(facts, Text::tm_response, format_ms(disk.response_ms, g.point));
                fact(facts, Text::tm_read, format_rate(disk.read, g.point));
                fact(facts, Text::tm_write, format_rate(disk.write, g.point));
            }
        }
        break;
    case Kind::network:
        for (const AdapterUse& adapter : s.adapters) {
            if (adapter.name == item.key) {
                subtitle = format_link(adapter.link, g.point);
                fact(facts, Text::tm_receive, format_rate(adapter.receive, g.point));
                fact(facts, Text::tm_send, format_rate(adapter.send, g.point));
                fact(facts, Text::tm_link, format_link(adapter.link, g.point));
            }
        }
        break;
    case Kind::gpu:
        for (const GpuUse& gpu : s.gpus) {
            if (std::to_wstring(gpu.card) == item.key) {
                subtitle = gpu.name;
                fact(facts, Text::tm_use, percent(gpu.load));
                fact(facts, Text::tm_gpu_dedicated, format_gb(gpu.dedicated, g.point) + (gpu.memory != 0 ? L" / " + format_gb(gpu.memory, g.point) : L""));
                fact(facts, Text::tm_gpu_shared, format_gb(gpu.shared, g.point));
            }
        }
        break;
    }
    return facts;
}

void paint_detail(HDC dc, const RECT& area) {
    const Palette& p = palette();
    const Item& item = chosen_item();
    const wil::unique_hfont title = make_font(L"Segoe UI", 18, FW_SEMIBOLD), plain = make_font(L"Segoe UI", 10), tiny = make_font(L"Segoe UI", 9),
                            big = make_font(L"Segoe UI", 14);
    std::wstring subtitle;
    const Facts facts = facts_of(item, subtitle);

    const int left = area.left + px(16), right = area.right - px(16);
    if (right - left < px(80)) {
        return;
    }
    int y = area.top + px(8);
    {
        const auto old = wil::SelectObject(dc, title.get());
        const int width = std::min(text_width(dc, item.title) + px(8), right - left);
        label(dc, item.title, {left, y, left + width, y + px(36)}, colour_of(item.kind), DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        const auto small_font = wil::SelectObject(dc, plain.get());
        label(dc, subtitle, {left + width + px(8), y, right, y + px(36)}, p.dim, DT_RIGHT | DT_VCENTER | DT_END_ELLIPSIS);
    }
    y += px(40);

    const int columns = right - left >= px(420) ? 3 : 2, row = px(46);
    const int rows = static_cast<int>((facts.size() + static_cast<std::size_t>(columns) - 1) / static_cast<std::size_t>(columns));
    const int below = rows * row + px(26);
    const RECT plot = {left, y + px(18), right, std::max(static_cast<int>(area.bottom) - below, y + px(18) + px(60))};
    {
        const auto old = wil::SelectObject(dc, tiny.get());
        const std::wstring top = item.kind == Kind::network ? format_rate(item.top, g.point) : std::wstring(L"100%");
        label(dc, top, {left, y, right, y + px(18)}, p.dim, DT_RIGHT | DT_VCENTER);
        if (item.kind == Kind::network) {
            // which line is which: the colours of the two lines
            const std::wstring receive(t(Text::tm_receive)), send(t(Text::tm_send));
            const int first = text_width(dc, receive) + px(16);
            label(dc, receive, {left, y, left + first, y + px(18)}, colour_of(item.kind), DT_LEFT | DT_VCENTER);
            label(dc, send, {left + first, y, right - px(90), y + px(18)}, kSendColour, DT_LEFT | DT_VCENTER);
        }
        label(dc, t(Text::tm_minute), {left, plot.bottom, right, plot.bottom + px(18)}, p.dim, DT_LEFT | DT_VCENTER);
        label(dc, L"0", {left, plot.bottom, right, plot.bottom + px(18)}, p.dim, DT_RIGHT | DT_VCENTER);
    }
    graph(dc, plot, item, true);

    y = plot.bottom + px(24);
    const int column = (right - left) / columns;
    for (std::size_t i = 0; i < facts.size(); ++i) {
        const int x = left + static_cast<int>(i % static_cast<std::size_t>(columns)) * column;
        const int top = y + static_cast<int>(i / static_cast<std::size_t>(columns)) * row;
        if (top + row > area.bottom + px(4)) {
            break;
        }
        {
            const auto old = wil::SelectObject(dc, tiny.get());
            label(dc, facts[i].first, {x, top, x + column - px(8), top + px(16)}, p.dim, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        }
        const auto old = wil::SelectObject(dc, big.get());
        // the figure the graph draws stands in the graph's colour
        label(dc, facts[i].second, {x, top + px(16), x + column - px(8), top + px(42)}, i == 0 ? colour_of(item.kind) : p.text, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
    }
}

void paint(HDC dc, const RECT& r) {
    const Palette& p = palette();
    fill(dc, r, p.bg);
    if (g.items.empty()) {
        return;
    }
    const RECT cards = {r.left, r.top, std::min(r.left + cards_width(), r.right), r.bottom};
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, cards.left, cards.top, cards.right, cards.bottom);
    paint_cards(dc, cards);
    RestoreDC(dc, saved);
    fill(dc, {cards.right, r.top, cards.right + 1, r.bottom}, p.line);
    paint_detail(dc, {cards.right + 1, r.top, r.right, r.bottom});
}

/// Keeps the scroll position inside the cards.
void clamp_scroll(HWND h) {
    const int all = static_cast<int>(g.items.size()) * card_height();
    g.scroll = std::clamp(g.scroll, 0, std::max(all - static_cast<int>(client(h).cy), 0));
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, [](HDC dc, const RECT& r) { paint(dc, r); });
        return 0;
    case WM_PRINTCLIENT: { // a screenshot or an animation asks for the picture without WM_PAINT
        RECT r{};
        GetClientRect(h, &r);
        paint(reinterpret_cast<HDC>(wp), r);
        return 0;
    }
    case WM_SIZE:
        clamp_scroll(h);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp) + g.scroll;
        if (x < cards_width() && y >= 0) {
            const auto index = static_cast<std::size_t>(y / card_height());
            if (index < g.items.size()) {
                g.chosen = g.items[index].kind;
                g.chosen_key = g.items[index].key;
                InvalidateRect(h, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_MOUSEWHEEL:
        g.scroll -= GET_WHEEL_DELTA_WPARAM(wp) * card_height() / WHEEL_DELTA;
        clamp_scroll(h);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

HWND create_perf_view(HWND parent, wchar_t decimal_point) {
    static constexpr wchar_t kClass[] = L"WinCppTaskManagerPerformance";
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    g.point = decimal_point;
    g.machine = machine();
    g.window = CreateWindowExW(0, kClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent, nullptr, wc.hInstance, nullptr);
    return g.window;
}

void perf_view_add(HWND view, const PerfSample& sample) {
    g.now = sample;
    g.cpu.push(sample.cpu);
    g.memory.push(sample.memory_total > 0 ? static_cast<float>(100.0 * static_cast<double>(sample.memory_used) / static_cast<double>(sample.memory_total)) : 0.0F);
    std::erase_if(g.gpus, [&](const auto& entry) {
        return std::none_of(sample.gpus.begin(), sample.gpus.end(), [&](const GpuUse& one) { return one.card == entry.first; });
    });
    for (const GpuUse& gpu : sample.gpus) {
        g.gpus[gpu.card].push(gpu.load);
    }
    // a disk or a card that is gone loses its history; one that is back starts a new line
    std::erase_if(g.disks, [&](const auto& entry) {
        return std::none_of(sample.disks.begin(), sample.disks.end(), [&](const DiskUse& d) { return d.number == entry.first; });
    });
    std::erase_if(g.adapters, [&](const auto& entry) {
        return std::none_of(sample.adapters.begin(), sample.adapters.end(), [&](const AdapterUse& a) { return a.name == entry.first; });
    });
    for (const DiskUse& disk : sample.disks) {
        g.disks[disk.number].push(disk.active);
    }
    for (const AdapterUse& adapter : sample.adapters) {
        Traffic& traffic = g.adapters[adapter.name];
        traffic.receive.push(static_cast<float>(adapter.receive));
        traffic.send.push(static_cast<float>(adapter.send));
    }
    build_items();
    if (view != nullptr && IsWindowVisible(view)) {
        clamp_scroll(view);
        InvalidateRect(view, nullptr, FALSE);
    }
}

} // namespace wincpp::taskmgr
