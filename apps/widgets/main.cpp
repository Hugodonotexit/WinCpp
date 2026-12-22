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
    std::array<HWND, 6> panels{};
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
constexpr std::array<const wchar_t*, 6> kPanelKeys{L"clock",L"calendar",L"network",L"printer",L"note",L"todo"};
std::filesystem::path layout_file() {
    auto path=data_file();
    if(path.empty()) return {};
    path += L".layout.ini";
    return path;
}
void save_panel_state(std::size_t i) {
    if(i>=g.panels.size() || !g.panels[i] || !IsWindow(g.panels[i])) return;
    RECT r{}; if(!GetWindowRect(g.panels[i],&r)) return;
    const auto path=layout_file(); if(path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(),ec);
    const auto file=path.wstring();
    wchar_t rect[96]{};
    swprintf_s(rect,L"%ld,%ld,%ld,%ld",r.left,r.top,r.right-r.left,r.bottom-r.top);
    WritePrivateProfileStringW(kPanelKeys[i],L"rect",rect,file.c_str());
    WritePrivateProfileStringW(kPanelKeys[i],L"visible",IsWindowVisible(g.panels[i])?L"1":L"0",file.c_str());
}
void restore_panel_state(std::size_t i,int x,int y,int w,int h) {
    if(i>=g.panels.size() || !g.panels[i]) return;
    const auto path=layout_file(); if(path.empty()) return;
    const auto file=path.wstring(); wchar_t rect[96]{};
    GetPrivateProfileStringW(kPanelKeys[i],L"rect",L"",rect,96,file.c_str());
    int rx=x,ry=y,rw=w,rh=h;
    if(swscanf_s(rect,L"%d,%d,%d,%d",&rx,&ry,&rw,&rh)!=4) {rx=x;ry=y;rw=w;rh=h;}
    const int sw=GetSystemMetrics(SM_CXSCREEN), sh=GetSystemMetrics(SM_CYSCREEN);
    rw=std::clamp(rw,px(240),std::max(px(240),sw)); rh=std::clamp(rh,px(140),std::max(px(140),sh));
    rx=std::clamp(rx,0,std::max(0,sw-rw)); ry=std::clamp(ry,0,std::max(0,sh-rh));
    SetWindowPos(g.panels[i],nullptr,rx,ry,rw,rh,SWP_NOZORDER|SWP_NOACTIVATE);
    ShowWindow(g.panels[i],GetPrivateProfileIntW(kPanelKeys[i],L"visible",1,file.c_str())?SW_SHOWNOACTIVATE:SW_HIDE);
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

void show_widget_group(int command,bool visible) {
    if(command<kViewClock || command>kViewTodo) return;
    const std::size_t i=static_cast<std::size_t>(command-kViewClock);
    ShowWindow(g.panels[i],visible?SW_SHOW:SW_HIDE);
    save_panel_state(i);
}
void show_widget_menu(HWND owner) {
    HMENU menu=CreatePopupMenu(); if(!menu) return;
    const std::array<std::pair<int,const wchar_t*>,6> entries{{
        {kViewClock,L"Clock"},{kViewCalendar,L"Calendar"},{kViewNetwork,L"Network"},
        {kViewPrinter,L"Printer queue"},{kViewNote,L"Sticky note"},{kViewTodo,L"To-do list"}
    }};
    for(const auto& [id,name]:entries) {
        const auto i=static_cast<std::size_t>(id-kViewClock);
        AppendMenuW(menu,MF_STRING|(IsWindowVisible(g.panels[i])?MF_CHECKED:MF_UNCHECKED),id,name);
    }
    POINT p{}; GetCursorPos(&p);
    const int selected=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,p.x,p.y,0,owner,nullptr);
    DestroyMenu(menu);
    if(selected>=kViewClock && selected<=kViewTodo) {
        const auto i=static_cast<std::size_t>(selected-kViewClock);
        show_widget_group(selected,!IsWindowVisible(g.panels[i]));
    }
}
void layout_widgets() {
    for(std::size_t i=0;i<g.panels.size();++i) {
        HWND p=g.panels[i]; if(!p) continue;
        RECT r{}; GetClientRect(p,&r);
        const int w=std::max(0,r.right-r.left),h=std::max(0,r.bottom-r.top),pad=px(12);
        switch(i) {
        case 0: place(g.clock,pad,pad,std::max(0,w-2*pad),std::max(px(28),h-2*pad)); break;
        case 1: place(g.calendar,pad,pad,std::max(0,w-2*pad),std::max(0,h-2*pad)); break;
        case 2: place(g.network,pad,pad,std::max(0,w-2*pad),std::max(0,h-2*pad)); break;
        case 3: {
            const int gap=px(5), row=px(30), bw=std::max(px(48),(w-2*pad-3*gap)/4);
            place(g.jobs,pad,pad,std::max(0,w-2*pad),std::max(0,h-2*pad- row-px(28)-gap*2));
            const int y=std::max(pad,h-pad-row-px(28)-gap);
            place(GetDlgItem(p,kRefresh),pad,y,bw,row);
            place(GetDlgItem(p,kPause),pad+bw+gap,y,bw,row);
            place(GetDlgItem(p,kResume),pad+2*(bw+gap),y,bw,row);
            place(GetDlgItem(p,kDelete),pad+3*(bw+gap),y,bw,row);
            place(g.status,pad,h-pad-px(24),std::max(0,w-2*pad),px(22));
            break;
        }
        case 4: place(g.note,pad,pad,std::max(0,w-2*pad),std::max(0,h-2*pad)); break;
        case 5: place(g.todo,pad,pad,std::max(0,w-2*pad),std::max(0,h-2*pad)); break;
        }
    }
}
LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_TIMER:
        if(wp==2){KillTimer(h,2);save_text();return 0;}
        if(wp==1) update_clock();
        else if(wp==3) update_network();
        return 0;
    case WM_CONTEXTMENU: show_widget_menu(h); return 0;
    case WM_SIZE: layout_widgets(); return 0;
    case WM_MOVE:
        for(std::size_t i=0;i<g.panels.size();++i) if(g.panels[i]==h){save_panel_state(i);break;}
        return 0;
    case WM_COMMAND:
        if(HIWORD(wp)==EN_CHANGE && (LOWORD(wp)==kNote || LOWORD(wp)==kTodo)) {
            KillTimer(h,2); SetTimer(h,2,800,nullptr); return 0;
        }
        switch(LOWORD(wp)) {
        case kRefresh: refresh_jobs(); return 0;
        case kPause: job_action(JOB_CONTROL_PAUSE); return 0;
        case kResume: job_action(JOB_CONTROL_RESUME); return 0;
        case kDelete: job_action(JOB_CONTROL_DELETE); return 0;
        }
        break;
    case WM_CLOSE:
        if(h==g.main) {
            save_text();
            for(std::size_t i=0;i<g.panels.size();++i) if(g.panels[i]) {save_panel_state(i);DestroyWindow(g.panels[i]);}
            DestroyWindow(g.main);
        } else {
            for(std::size_t i=0;i<g.panels.size();++i) if(g.panels[i]==h){save_panel_state(i);ShowWindow(h,SW_HIDE);break;}
        }
        return 0;
    case WM_DESTROY:
        if(h==g.main) PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h,msg,wp,lp);
}
} // namespace

int WINAPI wWinMain(_In_ HINSTANCE,_In_opt_ HINSTANCE,_In_ PWSTR command,_In_ int) {
    apply_configured_language();
    g.desktop=command && std::wstring_view(command).find(L"--desktop")!=std::wstring_view::npos;
    g.main=window(kClass,L"WinCpp Widgets — Dashboard",px(360),px(190),proc,WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,0);
    if(!g.main) return 1;
    const std::array<const wchar_t*,6> titles{L"Clock",L"Calendar",L"Network",L"Printer queue",L"Sticky note",L"To-do list"};
    const std::array<std::array<int,4>,6> defaults{{
        {{px(900),px(40),px(340),px(110)}},{{px(900),px(170),px(340),px(260)}},
        {{px(900),px(450),px(420),px(240)}},{{px(500),px(170),px(380),px(300)}},
        {{px(500),px(490),px(380),px(300)}},{{px(900),px(710),px(380),px(300)}}
    }};
    for(std::size_t i=0;i<g.panels.size();++i) {
        g.panels[i]=window(kClass,titles[i],defaults[i][2],defaults[i][3],proc,WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,0);
        if(!g.panels[i]) return 2;
    }
    g.clock=label(g.panels[0],L"",kClock);
    g.calendar=label(g.panels[1],L"",kCalendar);
    g.network=label(g.panels[2],L"",kNetwork);
    g.jobs=ctl(g.panels[3],L"LISTBOX",L"",WS_VSCROLL|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,WS_EX_CLIENTEDGE,kJobs);
    button(g.panels[3],L"Refresh",kRefresh); button(g.panels[3],L"Pause",kPause);
    button(g.panels[3],L"Resume",kResume); button(g.panels[3],L"Delete",kDelete);
    g.status=label(g.panels[3],L"",0);
    g.note=ctl(g.panels[4],L"EDIT",L"",WS_BORDER|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL,WS_EX_CLIENTEDGE,kNote);
    g.todo=ctl(g.panels[5],L"EDIT",L"",WS_BORDER|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL,WS_EX_CLIENTEDGE,kTodo);
    load_text(g.note,0); load_text(g.todo,1);
    update_clock(); update_network(); refresh_jobs(); layout_widgets();
    SetTimer(g.main,1,1000,nullptr); SetTimer(g.main,3,15000,nullptr);
    for(std::size_t i=0;i<g.panels.size();++i) restore_panel_state(i,defaults[i][0],defaults[i][1],defaults[i][2],defaults[i][3]);
    ShowWindow(g.main,SW_SHOW); UpdateWindow(g.main);
    for(HWND p:g.panels) if(p && IsWindowVisible(p)) UpdateWindow(p);
    MSG message{};
    while(GetMessageW(&message,nullptr,0,0)>0){TranslateMessage(&message);DispatchMessageW(&message);}
    return static_cast<int>(message.wParam);
}
