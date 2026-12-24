// WinCpp.exe: the installer with a window. It carries every program inside itself (setup/CMakeLists.txt).
// Four steps, named at the left: Options (WinCpp in place of Windows, the programs only, or choose yourself),
// Components (the list in groups, ticked as this PC is: a tick installs, a tick taken away removes), Installing
// and Finish (how each went). What Windows would start at the next sign-in (the taskbar, the shell, the search
// card) is started right after its install, with the user's rights, so the change shows at once.
// With something installed, "Remove WinCpp" takes every component away and puts Windows back as it was.
// It asks for administrator rights when it starts.
//   WinCpp.exe --look    the window without those rights, to look at: Apply changes nothing
#include <algorithm>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include "choice.h"
#include "install.h"
#include "payload.h"

#include "payload.gen.h"

using namespace wincpp;
using namespace wincpp::ui;

namespace {

constexpr UINT kList = 100, kLanguage = 101, kBack = 102, kNext = 103, kRemove = 104;
/// The cards of the first page, from the top.
constexpr int kFull = 0, kEverything = 1, kPrograms = 2, kChoose = 3;
constexpr UINT kProgress = WM_APP + 1; // from the worker: a job changed; wParam 1: all of them are done

struct Language {
    const char* code;
    const wchar_t* name; // in the language itself
};
constexpr Language kLanguages[] = {{"en", L"English"}, {"cs", L"\u010Ce\u0161tina"}, {"de", L"Deutsch"}, {"es", L"Espa\u00F1ol"}, {"fr", L"Fran\u00E7ais"},
    {"pt", L"Portugu\u00EAs"}, {"tr", L"T\u00FCrk\u00E7e"}, {"ru", L"\u0420\u0443\u0441\u0441\u043A\u0438\u0439"}, {"ja", L"\u65E5\u672C\u8A9E"},
    {"ko", L"\uD55C\uAD6D\uC5B4"}, {"zh", L"\u7B80\u4F53\u4E2D\u6587"}, {"zh-TW", L"\u7E41\u9AD4\u4E2D\u6587"}};
static_assert(std::size(kLanguages) == kLangCount, "a language of common/lang is missing from the installer's list");

enum class LineKind { title, note, header, component, option, job };
struct Line {
    LineKind kind = LineKind::note;
    std::size_t index = 0; // component: in components(); job: in jobs
    std::wstring text;
    int top = 0, height = 0;
};

enum class JobState { waiting, running, good, failed };
struct Job {
    const installer::Component* component = nullptr;
    bool install = false;
    JobState state = JobState::waiting;
    std::wstring message; // why it failed
};

enum class Page { options, components, installing, finish };
constexpr Text kSteps[] = {Text::setup_step_options, Text::setup_step_components, Text::setup_step_installing, Text::setup_step_finish};

struct State {
    HWND main = nullptr, list = nullptr;
    installer::Layout layout;
    bool look = false;
    Page page = Page::options;
    int option = 0; // the card chosen on the first page: kFull, kEverything, kPrograms or kChoose
    RECT cards[4] = {}; // where the cards were painted
    int hot_card = -1;
    std::vector<installer::Mark> marks;
    bool restore_point = true;

    std::vector<Line> lines;
    int scroll = 0, total = 0;
    std::optional<std::size_t> hot, current; // lines under the pointer and under the keyboard
    std::optional<int> drag; // the knob is held: how far under its top

    std::mutex lock; // jobs and warning, once the worker runs
    std::vector<Job> jobs;
    std::wstring warning;
    std::jthread worker;

    wil::unique_hfont title_font, bold;
} g;

HWND item(UINT id) {
    return GetDlgItem(g.main, static_cast<int>(id));
}

bool tickable(const Line& line) {
    return line.kind == LineKind::component || line.kind == LineKind::option;
}

// ---- what the list shows ----

void read_marks() {
    g.marks.clear();
    for (const installer::Component& c : installer::components()) {
        installer::Mark m;
        m.installed = installer::is_installed(c, g.layout);
        m.stale = m.installed && (installer::carried_differs(kPayload, c.exe, g.layout.target(c)) || installer::behind(c, g.layout));
        m.ticked = m.installed;
        g.marks.push_back(m);
    }
}

std::size_t failures() {
    return static_cast<std::size_t>(std::count_if(g.jobs.begin(), g.jobs.end(), [](const Job& j) { return j.state == JobState::failed; }));
}

void build_lines() {
    g.lines.clear();
    g.lines.push_back({LineKind::title, 0, std::wstring(t(kSteps[static_cast<std::size_t>(g.page)]))});
    if (g.page == Page::components) {
        g.lines.push_back({LineKind::note, 0, std::wstring(t(Text::setup_intro))});
        const std::span<const installer::Component> all = installer::components();
        for (const installer::Group group : installer::kGroups) {
            g.lines.push_back({LineKind::header, 0, std::wstring(t(installer::group_name(group)))});
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (installer::group_of(all[i]) == group) {
                    g.lines.push_back({LineKind::component, i, std::wstring(t(all[i].about))});
                }
            }
        }
        g.lines.push_back({LineKind::header, 0, std::wstring(t(Text::setup_group_options))});
        g.lines.push_back({LineKind::option, 0, std::wstring(t(Text::setup_restore_point))});
        return;
    }
    const std::scoped_lock hold(g.lock);
    std::wstring note(t(Text::setup_working));
    if (g.page == Page::finish) {
        const std::size_t failed = failures();
        note = failed == 0 ? std::wstring(t(Text::setup_done)) : tf<Text::setup_done_failed>(failed);
        if (!g.warning.empty()) {
            note += L"\n" + g.warning;
        }
    }
    g.lines.push_back({LineKind::note, 0, std::move(note)});
    for (std::size_t i = 0; i < g.jobs.size(); ++i) {
        g.lines.push_back({LineKind::job, i, g.jobs[i].message});
    }
}

int wrapped_height(HDC dc, std::wstring_view s, int width) {
    if (s.empty()) {
        return 0;
    }
    RECT r = {0, 0, std::max(width, 1), 0};
    DrawTextW(dc, s.data(), static_cast<int>(s.size()), &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    return r.bottom;
}

void set_scroll(int to) {
    const int page = client(g.list).cy;
    g.scroll = std::clamp(to, 0, std::max(0, g.total - page));
    InvalidateRect(g.list, nullptr, FALSE);
}

/// The scroll bar's knob in the list's own coordinates; nothing when everything fits.
std::optional<RECT> knob() {
    const SIZE c = client(g.list);
    if (g.total <= c.cy || c.cy <= 0) {
        return std::nullopt;
    }
    const int high = std::max(px(32), static_cast<int>(static_cast<long long>(c.cy) * c.cy / g.total));
    const int top = static_cast<int>(static_cast<long long>(g.scroll) * (c.cy - high) / (g.total - c.cy));
    return RECT{c.cx - px(9), top + px(2), c.cx - px(4), top + high - px(2)};
}

/// The knob's top goes to `y`.
void drag_knob(int y) {
    const SIZE c = client(g.list);
    if (const auto k = knob()) {
        const int room = c.cy - (k->bottom - k->top + px(4));
        if (room > 0) {
            set_scroll(static_cast<int>(static_cast<long long>(y) * (g.total - c.cy) / room));
        }
    }
}

/// Where each line stands: the texts wrap, so the heights follow the width.
void place_lines() {
    if (g.list == nullptr) {
        return;
    }
    const wil::unique_hdc_window dc(GetDC(g.list));
    const auto old = wil::SelectObject(dc.get(), ui_font());
    const int width = client(g.list).cx;
    int y = px(8);
    for (Line& line : g.lines) {
        line.top = y;
        switch (line.kind) {
        case LineKind::title:
            line.height = px(52);
            break;
        case LineKind::note:
            line.height = wrapped_height(dc.get(), line.text, width - px(48)) + px(14);
            break;
        case LineKind::header:
            line.height = px(44);
            break;
        case LineKind::option:
            line.height = px(40);
            break;
        case LineKind::component:
        case LineKind::job:
            line.height = px(34) + wrapped_height(dc.get(), line.text, width - px(84)) + (line.text.empty() ? 0 : px(8));
            break;
        }
        y += line.height;
    }
    g.total = y + px(8);
    set_scroll(g.scroll);
}

void show_lines() {
    build_lines();
    g.hot.reset();
    if (g.current && (*g.current >= g.lines.size() || !tickable(g.lines[*g.current]))) {
        g.current.reset();
    }
    place_lines();
}

// ---- painting ----

void tick_box(HDC dc, int x, int y, bool on) {
    const Palette& p = palette();
    const RECT box = {x, y, x + px(18), y + px(18)};
    if (on) {
        round_rect(dc, box, px(6), p.accent);
        glyph(dc, L"\uE73E", box, ink_on(p.accent), 9);
    } else {
        round_rect(dc, box, px(6), p.bg, p.dim);
    }
}

void wrapped(HDC dc, std::wstring_view s, RECT r, Colour colour) {
    SetTextColor(dc, colour);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s.data(), static_cast<int>(s.size()), &r, DT_WORDBREAK | DT_NOPREFIX);
}

struct Word {
    std::wstring text;
    Colour colour;
};

/// What stands at the right end of a component's or job's line.
Word state_word(const Line& line) {
    const Palette& p = palette();
    if (line.kind == LineKind::component) {
        const installer::Mark& m = g.marks[line.index];
        if (m.stale) {
            return {std::wstring(t(Text::setup_state_other)), kWarn};
        }
        return {m.installed ? std::wstring(t(Text::inst_state_yes)) : std::wstring(), p.dim};
    }
    const Job& job = g.jobs[line.index];
    switch (job.state) {
    case JobState::waiting:
        return {std::wstring(t(Text::setup_waiting)), p.dim};
    case JobState::running:
        return {std::wstring(t(job.install ? Text::setup_installing : Text::setup_removing)), p.accent};
    case JobState::good:
        return {std::wstring(t(job.install ? Text::inst_state_yes : Text::setup_removed)), kGood};
    case JobState::failed:
        break;
    }
    return {std::wstring(t(Text::setup_failed)), kBad};
}

void paint_line(HDC dc, const Line& line, std::size_t at, int width) {
    const Palette& p = palette();
    const int top = line.top - g.scroll;
    const RECT whole = {px(12), top, width - px(12), top + line.height};
    if (tickable(line) && (g.hot == at || (g.current == at && GetFocus() == g.list))) {
        round_rect(dc, {whole.left, whole.top + px(2), whole.right, whole.bottom - px(2)}, px(8), p.hover, g.current == at && GetFocus() == g.list ? std::optional<Colour>(p.line) : std::nullopt);
    }
    switch (line.kind) {
    case LineKind::title: {
        const auto old = wil::SelectObject(dc, g.title_font.get());
        label(dc, line.text, {px(24), top, width - px(24), top + line.height}, p.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        break;
    }
    case LineKind::note:
        wrapped(dc, line.text, {px(24), top + px(2), width - px(24), top + line.height}, p.dim);
        break;
    case LineKind::header: {
        const auto old = wil::SelectObject(dc, g.bold.get());
        label(dc, line.text, {px(24), top + px(12), width - px(24), top + line.height}, p.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        break;
    }
    case LineKind::option:
        tick_box(dc, px(24), top + px(11), g.restore_point);
        label(dc, line.text, {px(56), top, width - px(24), top + line.height}, p.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        break;
    case LineKind::component:
    case LineKind::job: {
        const bool component = line.kind == LineKind::component;
        const std::scoped_lock hold(g.lock);
        const installer::Component& c = component ? installer::components()[line.index] : *g.jobs[line.index].component;
        if (component) {
            tick_box(dc, px(24), top + px(9), g.marks[line.index].ticked);
        } else {
            const Job& job = g.jobs[line.index];
            glyph(dc, job.install ? L"\uE710" : L"\uE738", {px(24), top + px(9), px(42), top + px(27)}, p.dim, 9); // plus, minus
        }
        const Word word = state_word(line);
        const int word_width = text_width(dc, word.text);
        label(dc, word.text, {width - px(28) - word_width, top + px(8), width - px(28), top + px(28)}, word.colour, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        {
            const auto old = wil::SelectObject(dc, g.bold.get());
            label(dc, c.id, {px(56), top + px(8), width - px(40) - word_width, top + px(28)}, p.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        wrapped(dc, line.text, {px(56), top + px(30), width - px(28), top + line.height}, component ? p.dim : kBad);
        break;
    }
    }
}

void paint_list() {
    paint_buffered(g.list, [](HDC dc, const RECT& r) {
        fill(dc, r, palette().bg);
        const auto old = wil::SelectObject(dc, ui_font());
        for (std::size_t i = 0; i < g.lines.size(); ++i) {
            const Line& line = g.lines[i];
            if (line.top + line.height - g.scroll >= r.top && line.top - g.scroll <= r.bottom) {
                paint_line(dc, line, i, r.right);
            }
        }
        if (const auto k = knob()) {
            round_rect(dc, *k, px(5), mix(palette().bg, palette().dim, g.drag ? 0.9f : 0.55f));
        }
    });
}

// ---- the list's mouse and keys ----

std::optional<std::size_t> line_at(int y) {
    for (std::size_t i = 0; i < g.lines.size(); ++i) {
        if (y + g.scroll >= g.lines[i].top && y + g.scroll < g.lines[i].top + g.lines[i].height) {
            return i;
        }
    }
    return std::nullopt;
}

void toggle(std::size_t at) {
    if (g.page != Page::components || at >= g.lines.size()) {
        return;
    }
    const Line& line = g.lines[at];
    if (line.kind == LineKind::option) {
        g.restore_point = !g.restore_point;
    } else if (line.kind == LineKind::component) {
        installer::tick(g.marks, line.index, !g.marks[line.index].ticked);
    }
    InvalidateRect(g.list, nullptr, FALSE);
}

/// The next line that takes a tick, up or down from the current one.
void step(int by) {
    const std::size_t count = g.lines.size();
    std::size_t at = g.current.value_or(by > 0 ? count - 1 : 0);
    for (std::size_t tried = 0; tried < count; ++tried) {
        at = (at + count + static_cast<std::size_t>(by > 0 ? 1 : count - 1)) % count;
        if (tickable(g.lines[at])) {
            g.current = at;
            const Line& line = g.lines[at];
            const int page = client(g.list).cy;
            if (line.top < g.scroll) {
                set_scroll(line.top - px(8));
            } else if (line.top + line.height > g.scroll + page) {
                set_scroll(line.top + line.height - page + px(8));
            }
            InvalidateRect(g.list, nullptr, FALSE);
            return;
        }
    }
}

LRESULT CALLBACK list_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_list();
        return 0;
    case WM_SIZE:
        place_lines();
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        set_scroll(g.scroll - GET_WHEEL_DELTA_WPARAM(wp) * px(96) / WHEEL_DELTA);
        return 0;
    case WM_MOUSEMOVE: {
        if (g.drag) {
            drag_knob(GET_Y_LPARAM(lp) - *g.drag);
            return 0;
        }
        std::optional<std::size_t> hot = g.page == Page::components ? line_at(GET_Y_LPARAM(lp)) : std::nullopt;
        if (hot && !tickable(g.lines[*hot])) {
            hot.reset();
        }
        if (hot != g.hot) {
            g.hot = hot;
            InvalidateRect(h, nullptr, FALSE);
        }
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g.hot) {
            g.hot.reset();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (g.drag) {
            g.drag.reset();
            if (msg == WM_LBUTTONUP) {
                ReleaseCapture();
            }
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(h);
        if (const auto k = knob(); k && GET_X_LPARAM(lp) >= client(h).cx - px(16)) {
            const int y = GET_Y_LPARAM(lp);
            if (y < k->top || y >= k->bottom) {
                drag_knob(y - (k->bottom - k->top) / 2); // a press beside the knob brings it there
            }
            g.drag = y - (knob().value_or(*k).top - px(2));
            SetCapture(h);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (const auto at = line_at(GET_Y_LPARAM(lp)); at && tickable(g.lines[*at])) {
            g.current = at;
            toggle(*at);
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_DOWN || wp == VK_UP) {
            step(wp == VK_DOWN ? 1 : -1);
        } else if (wp == VK_SPACE && g.current) {
            toggle(*g.current);
        } else if (wp == VK_NEXT || wp == VK_PRIOR) {
            set_scroll(g.scroll + (wp == VK_NEXT ? 1 : -1) * client(h).cy);
        }
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

// ---- the work ----

/// On its own thread: the window stays alive while files are copied and a restore point is made.
void work(std::vector<Job> jobs, bool restore_point) {
    const auto report = [](std::size_t at, JobState state, std::wstring message) {
        {
            const std::scoped_lock hold(g.lock);
            g.jobs[at].state = state;
            g.jobs[at].message = std::move(message);
        }
        PostMessageW(g.main, kProgress, 0, 0);
    };
    struct Cleanup {
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    };
    std::vector<std::wstring_view> names;
    const bool installing = std::any_of(jobs.begin(), jobs.end(), [](const Job& job) { return job.install; });
    for (const Job& job : jobs) {
        if (job.install && job.component->has_program()) {
            names.push_back(job.component->exe);
        }
    }
    const Cleanup cleanup{names.empty() ? std::filesystem::path() : g.layout.source}; // remove_all of an empty path does nothing
    std::wstring unpack_error;
    if (!names.empty()) {
        if (const auto unpacked = installer::unpack(kPayload, names, g.layout.source); !unpacked) {
            unpack_error = unpacked.error().message;
        }
    }
    long long sequence = 0;
    bool point_open = false;
    if (restore_point && installing && unpack_error.empty()) {
        if (const auto point = installer::begin_restore_point(t(Text::inst_restore_point_name))) {
            sequence = point.value();
            point_open = true;
        } else {
            const std::scoped_lock hold(g.lock);
            g.warning = tf<Text::inst_restore_point_failed>(point.error().message);
        }
    }
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        report(i, JobState::running, {});
        if (jobs[i].install && !unpack_error.empty()) {
            report(i, JobState::failed, unpack_error);
            continue;
        }
        const auto done = jobs[i].install ? installer::install(*jobs[i].component, g.layout) : installer::uninstall(*jobs[i].component, g.layout);
        report(i, done ? JobState::good : JobState::failed, done ? std::wstring() : done.error().message);
        jobs[i].state = done ? JobState::good : JobState::failed;
    }
    // what Windows starts at sign-in starts now too, in the order of the components: the taskbar before the shell,
    // which waits for it. Not in their own folders: every program opened from the bar would hold the folder, and
    // removing WinCpp would stop at it. With the rights of the user at the desktop: every program opened from the
    // bar inherits them.
    for (const Job& job : jobs) {
        if (const auto arguments = job.install && job.state == JobState::good ? installer::starts_with(*job.component) : std::nullopt) {
            const std::filesystem::path exe = g.layout.target(*job.component);
            (void)run_as_desktop_user(L"\"" + exe.native() + L"\" " + std::wstring(*arguments), {}, false);
        }
    }
    if (point_open) {
        installer::end_restore_point(sequence);
    }
    PostMessageW(g.main, kProgress, 1, 0);
}

std::wstring names_of(const std::vector<const installer::Component*>& list) {
    std::wstring s;
    for (const installer::Component* c : list) {
        s += (s.empty() ? L"" : L", ") + std::wstring(c->id);
    }
    return s.empty() ? std::wstring(L"\u2013") : s;
}

/// What the ticks mean, and with it the programs this version no longer has: they go at the next Apply.
installer::Choice chosen() {
    installer::Choice choice = installer::choose(g.marks);
    for (const installer::Component& c : installer::retired()) {
        if (installer::is_installed(c, g.layout)) {
            choice.remove.push_back(&c);
        }
    }
    return choice;
}

bool anything_installed() {
    return std::any_of(g.marks.begin(), g.marks.end(), [](const installer::Mark& m) { return m.installed; });
}

void show_page(Page page) {
    g.page = page;
    g.scroll = 0;
    const bool choosing = page == Page::options || page == Page::components;
    Text next = Text::setup_close;
    if (page == Page::options) {
        next = g.option == kChoose ? Text::setup_next : Text::setup_install;
    } else if (page == Page::components) {
        next = Text::setup_apply;
    }
    set_text(item(kNext), t(next));
    set_text(item(kBack), t(Text::setup_back));
    set_text(item(kRemove), t(Text::setup_remove_all));
    ShowWindow(item(kBack), page == Page::components || page == Page::finish ? SW_SHOW : SW_HIDE);
    ShowWindow(item(kRemove), choosing && anything_installed() ? SW_SHOW : SW_HIDE);
    ShowWindow(g.list, page == Page::options ? SW_HIDE : SW_SHOW);
    for (const UINT id : {kLanguage, kNext, kBack}) {
        EnableWindow(item(id), page != Page::installing);
    }
    SetWindowTextW(g.main, std::wstring(t(Text::setup_title)).c_str());
    show_lines();
    InvalidateRect(g.main, nullptr, FALSE);
}

/// The first page again, with the PC as it is now.
void start_over() {
    read_marks();
    show_page(Page::options);
}

/// Does what the ticks say. `ask`: with a question first, when the user picked the components one by one.
void begin(bool ask) {
    const installer::Choice choice = chosen();
    if (choice.install.empty() && choice.remove.empty()) {
        info(g.main, t(Text::setup_nothing));
        return;
    }
    if (g.look) {
        info(g.main, tf<Text::setup_look>(names_of(choice.install), names_of(choice.remove)));
        return;
    }
    if (!choice.install.empty()) {
        if (const auto winrust = installer::winrust_dir(program_files())) {
            info(g.main, tf<Text::inst_winrust_found>(winrust->native()));
            return;
        }
    }
    if (ask && !confirm(g.main, tf<Text::setup_confirm>(names_of(choice.install), names_of(choice.remove)))) {
        return;
    }
    std::vector<Job> jobs;
    for (const installer::Component* c : choice.remove) {
        jobs.push_back({c, false});
    }
    for (const installer::Component* c : choice.install) {
        jobs.push_back({c, true});
    }
    {
        const std::scoped_lock hold(g.lock);
        g.jobs = jobs;
        g.warning.clear();
    }
    show_page(Page::installing);
    g.worker = std::jthread(work, std::move(jobs), g.restore_point);
}

void next() {
    if (g.page == Page::finish) {
        SendMessageW(g.main, WM_CLOSE, 0, 0);
    } else if (g.page == Page::components) {
        begin(true);
    } else if (g.page == Page::options && g.option == kChoose) {
        show_page(Page::components);
    } else if (g.page == Page::options) {
        // what is installed stays; the card's components come on top
        const std::span<const installer::Component> all = installer::components();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const bool wanted = g.option == kEverything || (g.option == kFull ? installer::full(all[i]) : installer::recommended(all[i]));
            g.marks[i].ticked = g.marks[i].installed || wanted;
        }
        begin(false);
    }
}

/// Every component goes, last installed first; each puts back what it changed, the taskbar and the shell bring
/// Windows' own back (installer/install.cpp).
void remove_all() {
    for (installer::Mark& m : g.marks) {
        m.ticked = false;
    }
    const installer::Choice choice = chosen();
    std::wstring question = tf<Text::setup_ask_remove>(names_of(choice.remove));
    if (std::any_of(choice.remove.begin(), choice.remove.end(), [](const installer::Component* c) { return c->id == L"purge"; })) {
        question += L"\n\n" + std::wstring(t(Text::setup_ask_purge)); // the one that has no undo
    }
    if (g.look) {
        info(g.main, tf<Text::setup_look>(names_of(choice.install), names_of(choice.remove)));
    } else if (confirm(g.main, question)) {
        begin(false);
        return;
    }
    for (installer::Mark& m : g.marks) { // not now: the ticks are the PC's again
        m.ticked = m.installed;
    }
    InvalidateRect(g.list, nullptr, FALSE);
}

void fill_languages() {
    const HWND box = item(kLanguage);
    SendMessageW(box, CB_RESETCONTENT, 0, 0);
    for (const Language& l : kLanguages) {
        const LRESULT at = SendMessageW(box, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(l.name));
        if (lang_from_code(l.code) == current_lang()) {
            SendMessageW(box, CB_SETCURSEL, static_cast<WPARAM>(at), 0);
        }
    }
}

void language_picked() {
    const LRESULT at = SendMessageW(item(kLanguage), CB_GETCURSEL, 0, 0);
    if (at < 0 || static_cast<std::size_t>(at) >= std::size(kLanguages)) {
        return;
    }
    const char* code = kLanguages[at].code;
    if (const auto lang = lang_from_code(code)) {
        set_lang(*lang);
    }
    // kept for every WinCpp program; a settings file of another version is left alone, the window still switches
    if (auto config = load_config(config_path())) {
        config.value().set("general", "language", code);
        if (save_config(config_path(), config.value())) {
            set_style(current_style()); // writes nothing new, but tells every WinCpp window to read the file again
        }
    }
    show_page(g.page);
}

// ---- the window around the list ----

struct Frame {
    int head, side, foot; // the band at the top, the steps at the left, the buttons at the bottom
};
Frame frame() {
    return {px(72), px(210), px(76)};
}

void layout() {
    const SIZE c = client(g.main);
    const Frame f = frame();
    const int high = px(34), y = c.cy - f.foot + (f.foot - high) / 2;
    place(g.list, f.side + px(8), f.head, c.cx - f.side - px(8), c.cy - f.head - f.foot);
    place(item(kLanguage), c.cx - px(24) - px(170), (f.head - px(32)) / 2, px(170), px(320));
    place(item(kNext), c.cx - px(24) - px(150), y, px(150), high);
    place(item(kBack), c.cx - px(24) - px(150) - px(8) - px(110), y, px(110), high);
    place(item(kRemove), f.side + px(24), y, px(190), high);
}

/// A line with a tick before it: what the installer has made sure of.
int sure_line(HDC dc, std::wstring_view s, int x, int y, int right) {
    glyph(dc, L"\uE73E", {x, y, x + px(18), y + px(22)}, palette().accent, 9);
    label(dc, s, {x + px(28), y, right, y + px(22)}, palette().dim, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
    return y + px(28);
}

int card(HDC dc, int which, Text title, Text about, int x, int y, int right) {
    const Palette& p = palette();
    const bool chosen = which == g.option;
    const std::wstring_view words = t(about);
    const int inner = right - x - px(58) - px(20);
    const auto old_font = wil::SelectObject(dc, ui_font());
    const RECT r = {x, y, right, y + px(50) + wrapped_height(dc, words, inner) + px(14)};
    g.cards[which] = r;
    round_rect(dc, r, px(8), chosen ? mix(p.bg, p.accent, 0.12f) : g.hot_card == which ? p.hover : mix(p.bg, p.hover, 0.5f), chosen ? p.accent : p.line);
    const RECT ring = {x + px(20), y + px(20), x + px(40), y + px(40)};
    round_rect(dc, ring, px(20), p.bg, chosen ? p.accent : p.dim);
    if (chosen) {
        round_rect(dc, {ring.left + px(5), ring.top + px(5), ring.right - px(5), ring.bottom - px(5)}, px(10), p.accent);
    }
    {
        const auto old = wil::SelectObject(dc, g.bold.get());
        label(dc, t(title), {x + px(58), y + px(16), right - px(20), y + px(44)}, p.text, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    wrapped(dc, words, {x + px(58), y + px(48), x + px(58) + inner, r.bottom}, p.dim);
    return r.bottom + px(7);
}

void paint_main() {
    paint_buffered(g.main, [](HDC dc, const RECT& r) {
        const Palette& p = palette();
        const Frame f = frame();
        const Colour band = strip_colour();
        fill(dc, r, p.bg);
        fill(dc, {0, 0, r.right, f.head}, band);
        fill(dc, {0, f.head, f.side, r.bottom}, band);
        fill(dc, {0, f.head - px(2), r.right, f.head}, p.accent);
        fill(dc, {f.side, r.bottom - f.foot, r.right, r.bottom - f.foot + 1}, p.line);

        // the band at the top: the program's picture and name
        DrawIconEx(dc, px(24), (f.head - px(32)) / 2, app_icon(), px(32), px(32), 0, nullptr, DI_NORMAL);
        {
            const auto old = wil::SelectObject(dc, g.title_font.get());
            const std::wstring_view name = L"WinCpp";
            label(dc, name, {px(68), 0, r.right, f.head - px(2)}, p.text, DT_LEFT | DT_NOPREFIX);
            const int after = px(68) + text_width(dc, name) + px(10);
            wil::SelectObject(dc, ui_font());
            label(dc, t(Text::setup_word), {after, px(4), r.right - px(210), f.head - px(2)}, p.dim, DT_LEFT | DT_NOPREFIX);
        }

        // the steps at the left
        const auto old = wil::SelectObject(dc, ui_font());
        int y = f.head + px(36);
        for (std::size_t i = 0; i < std::size(kSteps); ++i) {
            const bool now = i == static_cast<std::size_t>(g.page), past = i < static_cast<std::size_t>(g.page);
            if (now) {
                fill(dc, {0, y, f.side, y + px(46)}, mix(band, p.hover, 0.8f));
                fill(dc, {0, y, px(3), y + px(46)}, p.accent);
            }
            const RECT ring = {px(26), y + px(11), px(50), y + px(35)};
            round_rect(dc, ring, px(24), past ? p.accent : band, now || past ? p.accent : p.dim);
            if (past) {
                glyph(dc, L"\uE73E", ring, ink_on(p.accent), 8);
            } else {
                label(dc, std::to_wstring(i + 1), ring, now ? p.text : p.dim, DT_CENTER | DT_NOPREFIX);
            }
            const auto bold = wil::SelectObject(dc, now ? g.bold.get() : ui_font());
            label(dc, t(kSteps[i]), {px(66), y, f.side - px(8), y + px(46)}, now ? p.text : p.dim, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
            y += px(56);
        }
        label(dc, to_wide(WINCPP_SETUP_VERSION), {px(26), r.bottom - px(56), f.side, r.bottom - px(28)}, p.dim, DT_LEFT | DT_NOPREFIX);

        if (g.page != Page::options) {
            return; // the list covers the rest
        }
        const int x = f.side + px(40), right = r.right - px(32);
        y = f.head + px(20);
        {
            const auto title = wil::SelectObject(dc, g.title_font.get());
            label(dc, t(Text::setup_options_title), {x, y, right, y + px(40)}, p.text, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
        label(dc, t(Text::setup_options_sub), {x, y + px(40), right, y + px(66)}, p.dim, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        y += px(74);
        y = sure_line(dc, t(g.look ? Text::setup_is_look : Text::setup_is_admin), x, y, right);
        y = sure_line(dc, t(Text::setup_point_note), x, y, right) + px(2);
        y = card(dc, kFull, Text::setup_full, Text::setup_full_about, x, y, right);
        y = card(dc, kEverything, Text::setup_all, Text::setup_all_about, x, y, right);
        y = card(dc, kPrograms, Text::setup_programs_only, Text::setup_recommended_about, x, y, right);
        card(dc, kChoose, Text::setup_choose, Text::setup_choose_about, x, y, right);
    });
}

int card_at(LPARAM lp) {
    const POINT at = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    for (int i = 0; i < static_cast<int>(std::size(g.cards)); ++i) {
        if (g.page == Page::options && PtInRect(&g.cards[i], at)) {
            return i;
        }
    }
    return -1;
}

void choose_card(int option) {
    g.option = option;
    show_page(Page::options);
}

void make_fonts() {
    g.title_font = make_font(font_face(current_style()), 16, FW_SEMIBOLD);
    g.bold = make_font(font_face(current_style()), 10, FW_SEMIBOLD);
}

void create(HWND h) {
    g.main = h;
    paints_itself(h);
    make_fonts();
    WNDCLASSW wc = {};
    wc.lpfnWndProc = list_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"WinCppSetupList";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    g.list = ctl(h, L"WinCppSetupList", L"", WS_TABSTOP, 0, kList);
    ctl(h, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, kLanguage);
    set_kind(ctl(h, L"BUTTON", L"", WS_TABSTOP, 0, kRemove), Kind::flat);
    ctl(h, L"BUTTON", L"", WS_TABSTOP, 0, kBack);
    set_kind(ctl(h, L"BUTTON", L"", WS_TABSTOP, 0, kNext), Kind::accent);
    fill_languages();
    read_marks();
    layout();
    show_page(Page::options);
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == settings_message() && g.list != nullptr) {
        make_fonts();
        show_page(g.page);
    }
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_main();
        return 0;
    case WM_SIZE:
        if (g.list != nullptr) {
            layout();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO& limits = *reinterpret_cast<MINMAXINFO*>(lp);
        limits.ptMinTrackSize = {px(820), px(640)};
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.page == Page::components ? g.list : item(kNext));
        return 0;
    case WM_MOUSEWHEEL:
        return SendMessageW(g.list, msg, wp, lp);
    case WM_MOUSEMOVE:
        if (const int hot = card_at(lp); hot != g.hot_card) {
            g.hot_card = hot;
            InvalidateRect(h, nullptr, FALSE);
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
            TrackMouseEvent(&track);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (g.hot_card != -1) {
            g.hot_card = -1;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (const int hit = card_at(lp); hit != -1) {
            choose_card(hit);
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case kLanguage:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                language_picked();
            }
            break;
        case kNext:
            next();
            break;
        case kBack:
            if (g.page == Page::finish) {
                start_over();
            } else if (g.page == Page::components) {
                show_page(Page::options);
            }
            break;
        case kRemove:
            remove_all();
            break;
        default:
            break;
        }
        return 0;
    case kProgress:
        if (wp == 1) {
            g.worker = {}; // it has nothing left to do: this waits for its last lines
            read_marks();
            show_page(Page::finish);
        } else {
            show_lines();
        }
        return 0;
    case WM_CLOSE:
        if (g.page == Page::installing) {
            return 0; // half an install is worse than a window that waits
        }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR command_line, _In_ int) {
    apply_configured_language();
    g.look = std::wstring_view(command_line) == L"--look";
    if (!g.look && !is_elevated()) {
        // Windows asks the person at the screen; a "no" ends it here
        const std::wstring self = exe_path().native();
        SHELLEXECUTEINFOW start = {sizeof(start)};
        start.lpVerb = L"runas";
        start.lpFile = self.c_str();
        start.nShow = SW_SHOWNORMAL;
        return ShellExecuteExW(&start) ? 0 : 3;
    }
    g.layout = installer::system_layout();
    // In Program Files, as the journal is: a folder a user could write to would let them swap an exe before it is installed.
    g.layout.source = g.layout.root / L"setup-payload";
    return run(window(L"WinCppSetup", t(Text::setup_title), 980, 790, window_proc));
}
