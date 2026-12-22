// wincpp-widgets: lightweight desktop information cards and small personal tools.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <windowsx.h>
#include <iphlpapi.h>
#include <winspool.h>
#include <shlobj.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

using namespace wincpp;
using namespace wincpp::ui;

namespace {
constexpr wchar_t kClass[] = L"WinCppWidgets";
enum : int { kClock = 100, kCalendar, kNetwork, kPrinter, kNote, kTodo, kJobs, kRefresh, kPause, kResume, kDelete, kViewClock = 300, kViewCalendar, kViewNetwork, kViewPrinter, kViewNote, kViewTodo };
struct Job { DWORD id = 0; std::wstring title; };
struct PrinterHandle {
    HANDLE value = nullptr;
    ~PrinterHandle() { if (value) ClosePrinter(value); }
    HANDLE get() const noexcept { return value; }
};
struct {
    HWND main = nullptr, clock = nullptr, calendar = nullptr, network = nullptr;
    HWND jobs = nullptr, note = nullptr, todo = nullptr, status = nullptr;
    bool desktop = false;
    std::vector<Job> queue;
    wil::unique_hfont heading;
} g;

HWND label(HWND parent, const wchar_t* text, int id) {
    HWND h = ctl(parent, L"STATIC", text, SS_LEFT | SS_NOPREFIX, 0, id);
    return h;
}
HWND button(HWND parent, const wchar_t* text, int id) {
    HWND h = ctl(parent, L"BUTTON", text, WS_TABSTOP, 0, id);
    set_kind(h, Kind::page);
    return h;
}
std::filesystem::path data_file() {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw))) return {};
    std::filesystem::path path(raw);
    CoTaskMemFree(raw);
    return path / L"WinCpp" / L"widgets.txt";
}
void load_text(HWND edit, std::size_t index) {
    const auto path = data_file();
    if (path.empty()) return;
    auto bytes = read_file(path);
    if (!bytes || !bytes.value()) return;
    const std::string& s = *bytes.value();
    const std::string marker = index == 0 ? "[note]\n" : "[todo]\n";
    const auto at = s.find(marker);
    if (at == std::string::npos) return;
    const auto end = s.find(index == 0 ? "[todo]\n" : "\n[", at + marker.size());
    const std::string_view part(s.data() + at + marker.size(), (end == std::string::npos ? s.size() : end) - at - marker.size());
    const int count = MultiByteToWideChar(CP_UTF8, 0, part.data(), static_cast<int>(part.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(std::max(0, count)), L'\0');
    if (count) MultiByteToWideChar(CP_UTF8, 0, part.data(), static_cast<int>(part.size()), wide.data(), count);
    SetWindowTextW(edit, wide.c_str());
}
void save_text() {
    const auto path = data_file();
    if (path.empty()) return;
    const auto read = [](HWND h) {
        const int n = GetWindowTextLengthW(h);
        std::wstring w(static_cast<std::size_t>(std::max(0, n)) + 1, L'\0');
        if (n) GetWindowTextW(h, w.data(), n + 1);
        w.resize(static_cast<std::size_t>(std::max(0, n)));
        return w;
    };
    const std::wstring note = read(g.note), todo = read(g.todo);
    const auto utf8 = [](const std::wstring& w) {
        if (w.empty()) return std::string();
        const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        std::string s(static_cast<std::size_t>(n), '\0');
        if (n) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
        return s;
    };
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    const std::string content = "[note]\n" + utf8(note) + "\n[todo]\n" + utf8(todo) + "\n";
    if (const auto saved = write_file_atomic(path, content); !saved) info(g.main, saved.error().message);
}
void update_clock() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t time[64]{}, date[128]{};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &now, nullptr, time, 64);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &now, nullptr, date, 128, nullptr);
    std::wstring value = time;
    value += L"   ·   ";
    value += date;
    SetWindowTextW(g.clock, value.c_str());

    static constexpr const wchar_t* days[] = {L"Sun",L"Mon",L"Tue",L"Wed",L"Thu",L"Fri",L"Sat"};
    wchar_t month[64]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &now, L"MMMM yyyy", month, 64, nullptr);
    SYSTEMTIME first = now;
    first.wDay = 1;
    FILETIME ft{};
    SystemTimeToFileTime(&first, &ft);
    SYSTEMTIME utc{};
    FileTimeToSystemTime(&ft, &utc);
    const int offset = static_cast<int>(utc.wDayOfWeek);
    SYSTEMTIME next = first;
    next.wMonth = now.wMonth == 12 ? 1 : now.wMonth + 1;
    if (now.wMonth == 12) ++next.wYear;
    FILETIME a_file{}, b_file{};
    SystemTimeToFileTime(&first, &a_file);
    SystemTimeToFileTime(&next, &b_file);
    ULARGE_INTEGER a{}, b{};
    a.LowPart = a_file.dwLowDateTime; a.HighPart = a_file.dwHighDateTime;
    b.LowPart = b_file.dwLowDateTime; b.HighPart = b_file.dwHighDateTime;
    const int count = static_cast<int>((b.QuadPart - a.QuadPart) / (24ULL * 60 * 60 * 10000000));
    std::wstring grid = month;
    grid += L"\r\n";
    for (auto day : days) { grid += day; grid += L"  "; }
    grid += L"\r\n";
    for (int i = 0; i < offset; ++i) grid += L"     ";
    for (int d = 1; d <= count; ++d) {
        wchar_t cell[16]{};
        swprintf_s(cell, L"%2d%s", d, d == now.wDay ? L"*" : L" ");
        grid += cell;
        grid += (offset + d) % 7 == 0 ? L"\r\n" : L"   ";
    }
    SetWindowTextW(g.calendar, grid.c_str());
}
void update_network() {
    ULONG size = 16 * 1024;
    std::vector<std::byte> memory(size);
    auto* list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(memory.data());
    ULONG result = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size);
    if (result == ERROR_BUFFER_OVERFLOW) {
        memory.resize(size);
        list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(memory.data());
        result = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size);
    }
    std::wstring text = L"Network interfaces\r\n";
    if (result == NO_ERROR) {
        for (auto* a = list; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            if (a->FriendlyName) {
                text += a->FriendlyName;
            } else if (a->AdapterName) {
                const int chars = MultiByteToWideChar(CP_ACP, 0, a->AdapterName, -1, nullptr, 0);
                std::wstring name(static_cast<std::size_t>(std::max(0, chars)), L'\0');
                if (chars > 0) MultiByteToWideChar(CP_ACP, 0, a->AdapterName, -1, name.data(), chars);
                if (chars > 0) name.resize(static_cast<std::size_t>(chars - 1));
                if (!name.empty()) text += name;
            }
            text += L"   •   ";
            text += a->IfType == IF_TYPE_IEEE80211 ? L"Wi-Fi" : L"Ethernet";
            text += L"\r\n";
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                wchar_t address[64]{};
                if (u->Address.lpSockaddr->sa_family == AF_INET) {
                    auto* v4 = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
                    InetNtopW(AF_INET, &v4->sin_addr, address, 64);
                } else if (u->Address.lpSockaddr->sa_family == AF_INET6) {
                    auto* v6 = reinterpret_cast<sockaddr_in6*>(u->Address.lpSockaddr);
                    InetNtopW(AF_INET6, &v6->sin6_addr, address, 64);
                }
                if (*address) { text += L"    "; text += address; text += L"\r\n"; }
            }
        }
    } else text += L"Network details unavailable.";
    SetWindowTextW(g.network, text.c_str());
}
void refresh_jobs() {
    SendMessageW(g.jobs, LB_RESETCONTENT, 0, 0);
    g.queue.clear();
    DWORD needed = 0, returned = 0;
    EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, nullptr, 2, nullptr, 0, &needed, &returned);
    if (!needed) { SetWindowTextW(g.status, L"No printers found."); return; }
    std::vector<std::byte> bytes(needed);
    if (!EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, nullptr, 2,
                       reinterpret_cast<BYTE*>(bytes.data()), needed, &needed, &returned)) {
        SetWindowTextW(g.status, L"Could not read printers.");
        return;
    }
    auto* printers = reinterpret_cast<PRINTER_INFO_2W*>(bytes.data());
    for (DWORD i = 0; i < returned; ++i) {
        HANDLE raw = nullptr;
        if (!OpenPrinterW(printers[i].pPrinterName, &raw, nullptr)) continue;
        PrinterHandle printer{raw};
        DWORD count = 0, required = 0;
        EnumJobsW(printer.get(), 0, 256, 1, nullptr, 0, &required, &count);
        if (!required) continue;
        std::vector<std::byte> job_bytes(required);
        if (!EnumJobsW(printer.get(), 0, 256, 1, reinterpret_cast<BYTE*>(job_bytes.data()), required, &required, &count)) continue;
        auto* jobs = reinterpret_cast<JOB_INFO_1W*>(job_bytes.data());
        for (DWORD j = 0; j < count; ++j) {
            std::wstring title = printers[i].pPrinterName;
            title += L"  —  ";
            title += jobs[j].pDocument ? jobs[j].pDocument : L"(untitled)";
            title += L"  (#";
            title += std::to_wstring(jobs[j].JobId);
            title += L")";
            const LRESULT row = SendMessageW(g.jobs, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(title.c_str()));
            SendMessageW(g.jobs, LB_SETITEMDATA, row, jobs[j].JobId);
            g.queue.push_back({jobs[j].JobId, printers[i].pPrinterName});
        }
    }
    SetWindowTextW(g.status, g.queue.empty() ? L"Print queue is clear." : L"Select a job to pause, resume or delete it.");
}
void job_action(DWORD command) {
    const LRESULT row = SendMessageW(g.jobs, LB_GETCURSEL, 0, 0);
    if (row == LB_ERR || static_cast<std::size_t>(row) >= g.queue.size()) return;
    const Job job = g.queue[static_cast<std::size_t>(row)];
    HANDLE raw = nullptr;
    if (!OpenPrinterW(const_cast<wchar_t*>(job.title.c_str()), &raw, nullptr)) {
        SetWindowTextW(g.status, L"Could not open the printer.");
        return;
    }
    PrinterHandle printer{raw};
    if (!SetJobW(printer.get(), job.id, 0, nullptr, command)) SetWindowTextW(g.status, L"Printer action failed.");
    refresh_jobs();
}
HWND desktop_anchor() {
    HWND current = FindWindowW(L"Progman", nullptr);
    if (!current) return HWND_BOTTOM;
    for (;;) {
        HWND above = GetWindow(current, GW_HWNDPREV);
        while (above && above == g.main) above = GetWindow(above, GW_HWNDPREV);
        if (!above) return HWND_BOTTOM;
        wchar_t name[32]{};
        if (!GetClassNameW(above, name, 32)) return above;
        if (std::wstring_view(name) == L"WorkerW") {
            current = above;
            continue;
        }
        return above;
    }
}

void show_widget_group(int command, bool visible) {
    HWND card = nullptr;
    std::array<HWND, 5> controls{};
    switch (command) {
    case kViewClock: card = GetDlgItem(g.main, 205); controls[0] = g.clock; break;
    case kViewCalendar: card = GetDlgItem(g.main, 200); controls[0] = g.calendar; break;
    case kViewNetwork: card = GetDlgItem(g.main, 201); controls[0] = g.network; break;
    case kViewPrinter:
        card = GetDlgItem(g.main, 202);
        controls = {g.jobs, GetDlgItem(g.main, kRefresh), GetDlgItem(g.main, kPause),
                    GetDlgItem(g.main, kResume), GetDlgItem(g.main, kDelete)};
        if (g.status) ShowWindow(g.status, visible ? SW_SHOW : SW_HIDE);
        break;
    case kViewNote: card = GetDlgItem(g.main, 203); controls[0] = g.note; break;
    case kViewTodo: card = GetDlgItem(g.main, 204); controls[0] = g.todo; break;
    default: return;
    }
    if (card) ShowWindow(card, visible ? SW_SHOW : SW_HIDE);
    for (HWND control : controls) if (control) ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
}
void show_widget_menu(HWND owner) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const std::array<std::pair<int, const wchar_t*>, 6> entries{{
        {kViewClock, L"Clock"}, {kViewCalendar, L"Calendar"},
        {kViewNetwork, L"Network"}, {kViewPrinter, L"Printer queue"},
        {kViewNote, L"Sticky note"}, {kViewTodo, L"To-do list"}
    }};
    for (const auto& [id, name] : entries) {
        HWND target = id == kViewClock ? g.clock : id == kViewCalendar ? g.calendar :
            id == kViewNetwork ? g.network : id == kViewPrinter ? g.jobs :
            id == kViewNote ? g.note : g.todo;
        AppendMenuW(menu, MF_STRING | (IsWindowVisible(target) ? MF_CHECKED : MF_UNCHECKED), id, name);
    }
    POINT point{};
    GetCursorPos(&point);
    const int selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                        point.x, point.y, 0, owner, nullptr);
    DestroyMenu(menu);
    if (selected >= kViewClock && selected <= kViewTodo) {
        HWND target = selected == kViewClock ? g.clock : selected == kViewCalendar ? g.calendar :
            selected == kViewNetwork ? g.network : selected == kViewPrinter ? g.jobs :
            selected == kViewNote ? g.note : g.todo;
        show_widget_group(selected, !IsWindowVisible(target));
    }
}

void layout_widgets() {
    if (!g.main || !g.clock) return;
    const SIZE area = client(g.main);
    const int pad = px(16), gap = px(12);
    const int width = std::max(px(300), static_cast<int>(area.cx) - pad * 2);
    const int left = std::max(px(300), (width - gap) / 2);
    const int right = std::max(px(260), width - left - gap);
    const int x2 = pad + left + gap;
    const int top = px(74), half = px(190), lower = top + px(252);
    const int card_height = std::max(px(170), static_cast<int>(area.cy) - lower - pad);
    place(g.clock, pad, pad, width, px(40));
    place(g.calendar, pad, top, left, half);
    place(g.network, pad, top + half + gap, left, px(180));
    place(g.jobs, x2, top, right, px(170));
    place(g.status, x2, top + px(214), right, px(26));
    place(g.note, pad, lower, left, card_height);
    place(g.todo, x2, lower, right, card_height);
    for (const auto [id, x, y, w, h] : std::array<std::array<int,5>,6>{{
        {{205,pad - px(4),pad - px(8),width + px(8),px(56)}},
        {{200,pad,top - px(8),left,half + px(16)}},
        {{201,pad,top + half + gap - px(8),left,px(196)}},
        {{202,x2,top - px(8),right,px(250)}},
        {{203,pad,lower - px(8),left,card_height + px(16)}},
        {{204,x2,lower - px(8),right,card_height + px(16)}}
    }}) {
        HWND card = GetDlgItem(g.main, id);
        if (card) place(card, x, y, w, h);
    }
    const int action_y = top + px(176), action_w = std::max(px(72), (right - px(18)) / 4), action_gap = px(6);
    place(GetDlgItem(g.main, kRefresh), x2, action_y, action_w, px(32));
    place(GetDlgItem(g.main, kPause), x2 + action_w + action_gap, action_y, action_w, px(32));
    place(GetDlgItem(g.main, kResume), x2 + 2 * (action_w + action_gap), action_y, action_w, px(32));
    place(GetDlgItem(g.main, kDelete), x2 + 3 * (action_w + action_gap), action_y, action_w, px(32));
}
LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TIMER:
        if (wp == 2) { KillTimer(h, 2); save_text(); return 0; }
        if (wp == 1) update_clock();
        else if (wp == 3) update_network();
        return 0;
    case WM_CONTEXTMENU:
        show_widget_menu(h);
        return 0;
    case WM_SIZE:
        layout_widgets();
        return 0;
    case WM_NCHITTEST:
        if (g.desktop) {
            const LRESULT hit = DefWindowProcW(h, msg, wp, lp);
            RECT bounds{};
            if (hit == HTCLIENT && GetWindowRect(h, &bounds) && GET_Y_LPARAM(lp) < bounds.top + px(42)) return HTCAPTION;
            return hit;
        }
        break;
    case WM_ACTIVATE:
        if (g.desktop && LOWORD(wp) != WA_INACTIVE) {
            SetWindowPos(h, desktop_anchor(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        break;
    case WM_COMMAND:
        if ((HIWORD(wp) == EN_CHANGE) && (LOWORD(wp) == kNote || LOWORD(wp) == kTodo)) {
            KillTimer(h, 2);
            SetTimer(h, 2, 900, nullptr);
            return 0;
        }
        switch (LOWORD(wp)) {
        case kRefresh: refresh_jobs(); return 0;
        case kPause: job_action(JOB_CONTROL_PAUSE); return 0;
        case kResume: job_action(JOB_CONTROL_RESUME); return 0;
        case kDelete: job_action(JOB_CONTROL_DELETE); return 0;
        }
        break;
    case WM_CLOSE:
        save_text();
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        KillTimer(h, 1);
        KillTimer(h, 2);
        KillTimer(h, 3);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR command, _In_ int) {
    apply_configured_language();
    g.desktop = command && std::wstring_view(command).find(L"--desktop") != std::wstring_view::npos;
    const DWORD style = g.desktop ? WS_POPUP | WS_CLIPCHILDREN : WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    const DWORD ex = g.desktop ? WS_EX_TOOLWINDOW : 0;
    g.main = window(kClass, L"WinCpp Widgets", 900, 700, proc, style, ex);
    if (!g.main) return 1;
    const int pad = px(16), gap = px(12), left = px(430), right = px(410);
    const int top = px(74), half = px(190);
    const int lower = top + px(252);
    HWND clock_card = ctl(g.main, L"BUTTON", L"Clock", BS_GROUPBOX, 0, 205);
    place(clock_card, pad - px(4), pad - px(8), px(868), px(56));
    HWND calendar_card = ctl(g.main, L"BUTTON", L"Calendar", BS_GROUPBOX, 0, 200);
    HWND network_card = ctl(g.main, L"BUTTON", L"Network", BS_GROUPBOX, 0, 201);
    HWND printer_card = ctl(g.main, L"BUTTON", L"Printer queue", BS_GROUPBOX, 0, 202);
    HWND note_card = ctl(g.main, L"BUTTON", L"Sticky note", BS_GROUPBOX, 0, 203);
    HWND todo_card = ctl(g.main, L"BUTTON", L"To-do list", BS_GROUPBOX, 0, 204);
    place(calendar_card, pad, top - px(8), left, half + px(16));
    place(network_card, pad, top + half + gap - px(8), left, px(196));
    place(printer_card, pad + left + gap, top - px(8), right, px(250));
    place(note_card, pad, lower - px(8), left, px(246));
    place(todo_card, pad + left + gap, lower - px(8), right, px(246));
    g.clock = label(g.main, L"", kClock);
    place(g.clock, pad, pad, client(g.main).cx - 2 * pad, px(40));
    g.calendar = label(g.main, L"", kCalendar);
    place(g.calendar, pad, top, left, half);
    g.network = label(g.main, L"", kNetwork);
    place(g.network, pad, top + half + gap, left, px(180));
    g.jobs = ctl(g.main, L"LISTBOX", L"", WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, WS_EX_CLIENTEDGE, kJobs);
    place(g.jobs, pad + left + gap, top, right, px(170));
    HWND refresh = button(g.main, L"Refresh", kRefresh);
    HWND pause = button(g.main, L"Pause", kPause);
    HWND resume = button(g.main, L"Resume", kResume);
    HWND del = button(g.main, L"Delete", kDelete);
    const int action_w = std::max(px(72), (right - px(18)) / 4), action_gap = px(6);
    place(refresh, pad + left + gap, top + px(176), action_w, px(32));
    place(pause, pad + left + gap + action_w + action_gap, top + px(176), action_w, px(32));
    place(resume, pad + left + gap + 2 * (action_w + action_gap), top + px(176), action_w, px(32));
    place(del, pad + left + gap + 3 * (action_w + action_gap), top + px(176), action_w, px(32));
    g.status = label(g.main, L"", 0);
    place(g.status, pad + left + gap, top + px(214), right, px(26));
    label(g.main, L"Sticky note", kNote);
    g.note = ctl(g.main, L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, WS_EX_CLIENTEDGE, kNote);
    place(g.note, pad, lower, left, px(230));
    label(g.main, L"To-do list", kTodo);
    g.todo = ctl(g.main, L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, WS_EX_CLIENTEDGE, kTodo);
    place(g.todo, pad + left + gap, lower, right, px(230));
    load_text(g.note, 0);
    load_text(g.todo, 1);
    update_clock();
    update_network();
    refresh_jobs();
    layout_widgets();
    SetTimer(g.main, 1, 1000, nullptr);
    SetTimer(g.main, 3, 15000, nullptr);
    if (g.desktop) {
        const int x = std::max(0, GetSystemMetrics(SM_CXSCREEN) - px(924));
        const int y = std::max(0, GetSystemMetrics(SM_CYSCREEN) - px(724));
        SetWindowPos(g.main, desktop_anchor(), x, y, px(900), px(700), SWP_NOACTIVATE);
        ShowWindow(g.main, SW_SHOWNOACTIVATE);
    } else {
        ShowWindow(g.main, SW_SHOW);
    }
    if (g.desktop) {
        attach_theme(g.main);
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return static_cast<int>(message.wParam);
    }
    return ui::run(g.main);
}
