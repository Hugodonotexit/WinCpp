// wincpp-terminal: a native command terminal backed by Windows Pseudo Console (ConPTY).
// PowerShell is the default; CMD is one click away. The shell runs as the user, in its own process,
// and is stopped when this window closes. Output is read away from the UI thread.
#include <algorithm>
#include <cstddef>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <windows.h>
#include <consoleapi3.h>
#include <commctrl.h>
#include <commdlg.h>
#include <richedit.h>
#include <shellapi.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/text.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

using namespace wincpp;
using namespace wincpp::ui;

namespace {
constexpr wchar_t kClass[] = L"WinCppTerminal";
constexpr UINT kOutput = WM_APP + 1;
constexpr UINT kPowerShell = 100, kCmd = 101, kClear = 102;
constexpr UINT kCopy = 103, kPaste = 104, kSelectAll = 105, kClearOutput = 106;
constexpr UINT kFindNext = 108;
constexpr UINT_PTR kInputSubclass = 1;
constexpr int kStrip = 42, kInputHeight = 38, kStatus = 24;

/// Owns the operating-system resources for one ConPTY shell. Keeping these together
/// is the first step toward independent tabs and split-pane sessions.
struct TerminalSession {
    HPCON pseudo = nullptr;
    wil::unique_handle input, output, process, process_thread, job;
    std::jthread reader;

    TerminalSession() = default;
    TerminalSession(const TerminalSession&) = delete;
    TerminalSession& operator=(const TerminalSession&) = delete;
};

struct State {
    HWND main = nullptr, output_view = nullptr, input_view = nullptr, status = nullptr;
    HWND powershell = nullptr, cmd = nullptr, clear = nullptr;
    HWND search_view = nullptr, find_next_button = nullptr;
    bool search_visible = false;
    TerminalSession session;
    std::vector<std::wstring> history;
    std::size_t history_at = 0;
    bool escape = false, csi = false, osc = false, osc_escape = false;
    std::wstring csi_data;
    std::wstring osc_data;
    Colour foreground = palette().text;
    Colour background = palette().bg;
    bool bold = false;
    bool glass = false;
    int font_points = 10;
    std::wstring reverse_query;
    std::size_t reverse_at = 0;
    bool reverse_active = false;
    std::wstring completion_prefix;
    std::size_t completion_at = 0;
    bool completion_active = false;
} g;

std::wstring system_exe(std::wstring_view name) {
    std::wstring path(32768, L'\0');
    const UINT n = GetSystemDirectoryW(path.data(), static_cast<UINT>(path.size()));
    if (n == 0 || n >= static_cast<UINT>(path.size())) {
        return std::wstring(name);
    }
    path.resize(n);
    path += L'\\';
    path += name;
    return path;
}

/// ANSI SGR colours are kept as RichEdit character formatting; cursor-motion sequences are ignored.
Colour ansi_colour(int index) {
    static constexpr Colour basic[] = {
        rgb(0, 0, 0), rgb(205, 49, 49), rgb(13, 188, 121), rgb(229, 229, 16),
        rgb(36, 114, 200), rgb(188, 63, 188), rgb(17, 168, 205), rgb(229, 229, 229),
        rgb(102, 102, 102), rgb(241, 76, 76), rgb(35, 209, 139), rgb(245, 245, 67),
        rgb(59, 142, 234), rgb(214, 112, 214), rgb(41, 184, 219), rgb(255, 255, 255)
    };
    if (index < 0) return palette().text;
    if (index < 16) return basic[index];
    if (index < 232) {
        const int n = index - 16;
        const auto component = [](int v) { return v == 0 ? 0 : 55 + v * 40; };
        return rgb(component(n / 36), component((n / 6) % 6), component(n % 6));
    }
    if (index < 256) {
        const int v = 8 + (index - 232) * 10;
        return rgb(v, v, v);
    }
    return palette().text;
}

void set_ansi_colour(CHARFORMAT2W& format) {
    format = {};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_COLOR | CFM_BACKCOLOR | CFM_BOLD;
    format.dwEffects = g.bold ? CFE_BOLD : 0;
    format.crTextColor = g.foreground;
    format.crBackColor = g.background;
}

void sgr(std::wstring_view sequence) {
    std::vector<int> values;
    int number = 0;
    bool have_number = false;
    for (std::size_t i = 0; i <= sequence.size(); ++i) {
        const wchar_t ch = i < sequence.size() ? sequence[i] : L';';
        if (ch >= L'0' && ch <= L'9') {
            number = std::min(100000, number * 10 + static_cast<int>(ch - L'0'));
            have_number = true;
        } else if (ch == L';' || ch == L':') {
            values.push_back(have_number ? number : 0);
            number = 0;
            have_number = false;
        }
    }
    if (values.empty()) values.push_back(0);
    for (std::size_t i = 0; i < values.size(); ++i) {
        const int code = values[i];
        if (code == 0) {
            g.foreground = palette().text;
            g.background = palette().bg;
            g.bold = false;
        } else if (code == 1) {
            g.bold = true;
        } else if (code == 22) {
            g.bold = false;
        } else if (code >= 30 && code <= 37) {
            g.foreground = ansi_colour(code - 30);
        } else if (code == 39) {
            g.foreground = palette().text;
        } else if (code >= 40 && code <= 47) {
            g.background = ansi_colour(code - 40);
        } else if (code == 49) {
            g.background = palette().bg;
        } else if (code >= 90 && code <= 97) {
            g.foreground = ansi_colour(code - 90 + 8);
        } else if (code >= 100 && code <= 107) {
            g.background = ansi_colour(code - 100 + 8);
        } else if ((code == 38 || code == 48) && i + 1 < values.size()) {
            Colour colour = code == 38 ? g.foreground : g.background;
            if (values[i + 1] == 5 && i + 2 < values.size()) {
                colour = ansi_colour(values[i + 2]);
                i += 2;
            } else if (values[i + 1] == 2 && i + 4 < values.size()) {
                colour = rgb(std::clamp(values[i + 2], 0, 255), std::clamp(values[i + 3], 0, 255),
                             std::clamp(values[i + 4], 0, 255));
                i += 4;
            }
            if (code == 38) g.foreground = colour;
            else g.background = colour;
        }
    }
}

/// Keep the visible scrollback bounded so a long-running shell cannot grow RichEdit without limit.
void trim_scrollback() {
    constexpr LRESULT limit = 1024 * 1024;
    constexpr LRESULT inspect = 256 * 1024;
    const LRESULT length = SendMessageW(g.session.output_view, WM_GETTEXTLENGTH, 0, 0);
    if (length <= limit) return;

    std::wstring prefix(static_cast<std::size_t>(inspect) + 1, L'\0');
    TEXTRANGEW range{};
    range.chrg = {0, inspect};
    range.lpstrText = prefix.data();
    SendMessageW(g.session.output_view, EM_GETTEXTRANGE, 0, reinterpret_cast<LPARAM>(&range));
    prefix.resize(wcsnlen_s(prefix.c_str(), prefix.size()));

    const std::size_t boundary = prefix.find(L'\n', static_cast<std::size_t>(inspect * 3 / 4));
    const LRESULT remove = static_cast<LRESULT>(boundary == std::wstring::npos ? prefix.size() : boundary + 1);
    if (remove <= 0) return;
    SendMessageW(g.session.output_view, EM_SETSEL, 0, remove);
    SendMessageW(g.session.output_view, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
}

/// Output is appended in batches. The worker only reads ConPTY; RichEdit and theme work stay on the UI thread.
void append(std::wstring_view value) {
    if (g.session.output_view == nullptr || value.empty()) return;
    std::wstring run;
    run.reserve(value.size());
    const auto flush = [&] {
        if (run.empty()) return;
        const LRESULT end = SendMessageW(g.session.output_view, WM_GETTEXTLENGTH, 0, 0);
        SendMessageW(g.session.output_view, EM_SETSEL, static_cast<WPARAM>(end), static_cast<LPARAM>(end));
        CHARFORMAT2W format{};
        set_ansi_colour(format);
        SendMessageW(g.session.output_view, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&format));
        SendMessageW(g.session.output_view, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(run.c_str()));
        run.clear();
    };
    for (wchar_t ch : value) {
        if (g.osc) {
            const bool terminated = ch == 7 || (g.osc_escape && ch == L'\\');
            if (terminated) {
                g.osc = false;
                g.osc_escape = false;
                g.escape = false;
                const std::size_t separator = g.osc_data.find(L';');
                if (separator != std::wstring::npos &&
                    (g.osc_data.substr(0, separator) == L"0" || g.osc_data.substr(0, separator) == L"2")) {
                    std::wstring title;
                    for (wchar_t character : std::wstring_view(g.osc_data).substr(separator + 1)) {
                        if (character >= 0x20 && character != 0x7f && title.size() < 256) {
                            title += character;
                        }
                    }
                    if (!title.empty()) {
                        SetWindowTextW(g.main, (L"WinCpp Terminal — " + title).c_str());
                    }
                }
                g.osc_data.clear();
            } else {
                if (g.osc_escape) g.osc_escape = false;
                if (ch == 0x1b) {
                    g.osc_escape = true;
                } else if (g.osc_data.size() < 512) {
                    g.osc_data += ch;
                }
            }
            continue;
        }
        if (g.escape) {
            if (!g.csi && ch == L'[') {
                g.csi = true;
                g.csi_data.clear();
                continue;
            }
            if (!g.csi && ch == L']') {
                g.osc = true;
                g.osc_data.clear();
                continue;
            }
            g.escape = false;
            continue;
        }
        if (g.csi) {
            if (ch >= 0x40 && ch <= 0x7e) {
                if (ch == L'm') {
                    flush();
                    sgr(g.csi_data);
                }
                g.csi = false;
                g.csi_data.clear();
            } else if (g.csi_data.size() < 64) {
                g.csi_data += ch;
            }
            continue;
        }
        if (ch == 0x1b) {
            g.escape = true;
            continue;
        }
        if (ch == L'\n' && (run.empty() || run.back() != L'\r')) run += L'\r';
        run += ch;
    }
    flush();
    trim_scrollback();
    const LRESULT end = SendMessageW(g.session.output_view, WM_GETTEXTLENGTH, 0, 0);
    SendMessageW(g.session.output_view, EM_SETSEL, static_cast<WPARAM>(end), static_cast<LPARAM>(end));
    SendMessageW(g.session.output_view, EM_SCROLLCARET, 0, 0);
}

void stop_shell() {
    if (g.session.job) {
        TerminateJobObject(g.session.job.get(), 0);
    } else if (g.session.process) {
        TerminateProcess(g.session.process.get(), 0);
    }
    if (g.session.process) {
        WaitForSingleObject(g.session.process.get(), 1500);
    }
    if (g.session.pseudo != nullptr) {
        ClosePseudoConsole(g.session.pseudo);
        g.session.pseudo = nullptr;
    }
    if (g.session.reader.joinable()) {
        g.session.reader.join();
    }
    MSG queued{};
    while (g.main != nullptr && PeekMessageW(&queued, g.main, kOutput, kOutput, PM_REMOVE)) {
        delete reinterpret_cast<std::wstring*>(queued.lParam);
    }
    g.session.input.reset();
    g.session.output.reset();
    g.session.process_thread.reset();
    g.session.process.reset();
    g.session.job.reset();
}

bool start_shell(bool use_cmd) {
    stop_shell();
    g.escape = g.csi = g.osc = g.osc_escape = false;
    g.csi_data.clear();
    g.foreground = palette().text;
    g.background = palette().bg;
    g.bold = false;
    SendMessageW(g.session.output_view, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""));

    wil::unique_handle child_input, parent_input, parent_output, child_output;
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE read_pipe = nullptr, write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
        append(L"Could not create the terminal input pipe.\r\n");
        return false;
    }
    child_input.reset(read_pipe);
    parent_input.reset(write_pipe);
    read_pipe = write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
        append(L"Could not create the terminal output pipe.\r\n");
        return false;
    }
    parent_output.reset(read_pipe);
    child_output.reset(write_pipe);
    SetHandleInformation(parent_input.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(parent_output.get(), HANDLE_FLAG_INHERIT, 0);

    RECT area{};
    GetClientRect(g.main, &area);
    COORD size{static_cast<SHORT>(std::clamp<LONG>((area.right - px(20)) / px(9), 40, 300)),
               static_cast<SHORT>(std::clamp<LONG>((area.bottom - px(110)) / px(19), 8, 120))};
    if (FAILED(CreatePseudoConsole(size, child_input.get(), child_output.get(), 0, &g.session.pseudo))) {
        append(L"Windows Pseudo Console (ConPTY) is not available on this version of Windows.\r\n");
        g.session.pseudo = nullptr;
        return false;
    }
    child_input.reset();
    child_output.reset();

    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<std::byte> storage(bytes);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &bytes)) {
        append(L"Could not prepare the terminal process.\r\n");
        stop_shell();
        return false;
    }
    const auto delete_attributes = wil::scope_exit([attributes] { DeleteProcThreadAttributeList(attributes); });
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, g.session.pseudo, sizeof(g.session.pseudo), nullptr, nullptr)) {
        append(L"Could not attach the terminal process.\r\n");
        stop_shell();
        return false;
    }

    const std::wstring exe = use_cmd ? system_exe(L"cmd.exe") : system_exe(L"WindowsPowerShell\\v1.0\\powershell.exe");
    std::wstring command = L"\"" + exe + L"\"" + (use_cmd ? L" /Q /K" : L" -NoLogo -NoProfile -NoExit");
    g.session.job.reset(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!g.session.job || !SetInformationJobObject(g.session.job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        append(L"Could not create a safe process group for the shell.\r\n");
        stop_shell();
        return false;
    }

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED, nullptr, nullptr,
                        &startup.StartupInfo, &process)) {
        append(L"Could not start the shell. Check that PowerShell or CMD is available.\r\n");
        stop_shell();
        return false;
    }
    g.session.process.reset(process.hProcess);
    g.session.process_thread.reset(process.hThread);
    if (!AssignProcessToJobObject(g.session.job.get(), g.session.process.get())) {
        append(L"Could not place the shell in its managed process group.\r\n");
        stop_shell();
        return false;
    }
    if (ResumeThread(g.session.process_thread.get()) == static_cast<DWORD>(-1)) {
        append(L"Could not start the shell process.\r\n");
        stop_shell();
        return false;
    }
    g.session.input = std::move(parent_input);
    g.session.output = std::move(parent_output);
    SetWindowTextW(g.status, use_cmd ? L"CMD  •  ConPTY" : L"PowerShell  •  ConPTY");

    const HWND target = g.main;
    const HANDLE output = g.session.output.get();
    g.session.reader = std::jthread([target, output](std::stop_token stop) {
        char bytes[8192];
        std::string pending;
        const auto publish = [target](std::string_view chunk) {
            if (chunk.empty()) return true;
            const int count = MultiByteToWideChar(CP_UTF8, 0, chunk.data(), static_cast<int>(chunk.size()), nullptr, 0);
            if (count <= 0) return true;
            auto* text = new (std::nothrow) std::wstring(static_cast<std::size_t>(count), L'\0');
            if (text == nullptr) return false;
            MultiByteToWideChar(CP_UTF8, 0, chunk.data(), static_cast<int>(chunk.size()), text->data(), count);
            if (!PostMessageW(target, kOutput, 0, reinterpret_cast<LPARAM>(text))) {
                delete text;
                return false;
            }
            return true;
        };
        while (!stop.stop_requested()) {
            DWORD read = 0;
            if (!ReadFile(output, bytes, sizeof(bytes), &read, nullptr) || read == 0) break;
            pending.append(bytes, read);

            // Keep an incomplete UTF-8 code point for the next pipe read instead of
            // decoding it as a replacement character at every buffer boundary.
            std::size_t complete = 0;
            while (complete < pending.size()) {
                const unsigned char lead = static_cast<unsigned char>(pending[complete]);
                const std::size_t width = lead < 0x80 ? 1 :
                    (lead >= 0xc2 && lead <= 0xdf) ? 2 :
                    (lead >= 0xe0 && lead <= 0xef) ? 3 :
                    (lead >= 0xf0 && lead <= 0xf4) ? 4 : 1;
                if (complete + width > pending.size()) break;
                complete += width;
            }
            if (complete != 0) {
                if (!publish(std::string_view(pending).substr(0, complete))) break;
                pending.erase(0, complete);
            }
        }
        if (!pending.empty()) publish(pending);
    });
    SetFocus(g.session.input_view);
    return true;
}

void write_input(std::wstring_view text) {
    if (!g.session.input || text.empty()) {
        return;
    }
    const int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (count <= 0) {
        return;
    }
    std::string bytes(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), bytes.data(), count, nullptr, nullptr);
    DWORD written = 0;
    WriteFile(g.session.input.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
}

std::wstring history_file() {
    wchar_t local_app_data[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local_app_data, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    std::wstring directory(local_app_data, length);
    directory += L"\\WinCpp";
    if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return {};
    directory += L"\\Terminal";
    if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return {};
    return directory + L"\\history.txt";
}

void load_history() {
    const std::wstring path = history_file();
    if (path.empty()) return;
    wil::unique_handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) return;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.get(), &size) || size.QuadPart <= 0 || size.QuadPart > 2 * 1024 * 1024) return;
    std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    if (!ReadFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) || read == 0) return;
    bytes.resize(read);
    const int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (chars <= 0) return;
    std::wstring contents(static_cast<std::size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), contents.data(), chars);
    std::size_t start = 0;
    while (start < contents.size()) {
        const std::size_t end = contents.find_first_of(L"\r\n", start);
        std::wstring line = contents.substr(start, end == std::wstring::npos ? end : end - start);
        if (!line.empty() && (g.history.empty() || g.history.back() != line)) {
            g.history.push_back(std::move(line));
            if (g.history.size() > 500) g.history.erase(g.history.begin());
        }
        if (end == std::wstring::npos) break;
        start = end + 1;
        if (contents[end] == L'\r' && start < contents.size() && contents[start] == L'\n') ++start;
    }
    g.history_at = g.history.size();
}

void persist_history() {
    const std::wstring path = history_file();
    if (path.empty()) return;
    const std::wstring temporary = path + L".tmp";
    wil::unique_handle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
                                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) return;
    for (const auto& line : g.history) {
        if (line.empty() || line.find_first_of(L"\r\n") != std::wstring::npos) continue;
        const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, line.data(),
            static_cast<int>(line.size()), nullptr, 0, nullptr, nullptr);
        if (count <= 0) continue;
        std::string bytes(static_cast<std::size_t>(count), '\0');
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, line.data(), static_cast<int>(line.size()),
                                bytes.data(), count, nullptr, nullptr) <= 0) continue;
        bytes += "\r\n";
        DWORD written = 0;
        if (!WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
            written != static_cast<DWORD>(bytes.size())) return;
    }
    if (!FlushFileBuffers(file.get())) return;
    file.reset();
    MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

void layout();

void zoom_output(int delta) {
    g.font_points = std::clamp(g.font_points + delta, 7, 28);
    CHARFORMAT2W format{};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_BACKCOLOR;
    wcscpy_s(format.szFaceName, L"Cascadia Mono");
    format.yHeight = g.font_points * 20;
    format.crTextColor = palette().text;
    format.crBackColor = palette().bg;
    SendMessageW(g.session.output_view, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format));
    SetWindowTextW(g.status, (L"Terminal zoom: " + std::to_wstring(g.font_points * 10) + L"%").c_str());
}

void find_next() {
    if (g.search_view == nullptr || g.session.output_view == nullptr) return;
    const int length = GetWindowTextLengthW(g.search_view);
    if (length <= 0) return;
    std::wstring query(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(g.search_view, query.data(), length + 1);
    query.resize(static_cast<std::size_t>(length));
    CHARRANGE selection{};
    SendMessageW(g.session.output_view, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    FINDTEXTEXW find{};
    find.chrg.cpMin = selection.cpMax;
    find.chrg.cpMax = -1;
    find.lpstrText = query.data();
    LRESULT result = SendMessageW(g.session.output_view, EM_FINDTEXTEXW, FR_DOWN, reinterpret_cast<LPARAM>(&find));
    if (result < 0) {
        find.chrg.cpMin = 0;
        find.chrg.cpMax = selection.cpMin;
        result = SendMessageW(g.session.output_view, EM_FINDTEXTEXW, FR_DOWN, reinterpret_cast<LPARAM>(&find));
    }
    if (result >= 0) {
        SendMessageW(g.session.output_view, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&find.chrgText));
        SendMessageW(g.session.output_view, EM_SCROLLCARET, 0, 0);
        SetFocus(g.search_view);
    } else SetWindowTextW(g.status, L"No matching text");
}

void show_find() {
    if (g.search_view == nullptr) return;
    g.search_visible = true;
    ShowWindow(g.search_view, SW_SHOW);
    ShowWindow(g.find_next_button, SW_SHOW);
    layout();
    SetFocus(g.search_view);
    SendMessageW(g.search_view, EM_SETSEL, 0, -1);
}

void show_context_menu(HWND target, LPARAM position) {
    POINT point{GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    if (point.x == -1 && point.y == -1) {
        GetCursorPos(&point);
    }
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) return;
    const bool output = target == g.session.output_view;
    if (output) {
        AppendMenuW(menu, MF_STRING, kCopy, L"Copy");
        AppendMenuW(menu, MF_STRING, kSelectAll, L"Select all");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kClearOutput, L"Clear output");
    } else {
        AppendMenuW(menu, MF_STRING, kPaste, L"Paste");
        AppendMenuW(menu, MF_STRING, kSelectAll, L"Select all");
    }
    SetForegroundWindow(g.main);
    const UINT command = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD, point.x, point.y, 0, g.main, nullptr);
    DestroyMenu(menu);
    if (command != 0) SendMessageW(g.main, WM_COMMAND, MAKEWPARAM(command, 0), 0);
}

void reverse_search() {
    if (g.history.empty()) return;
    if (!g.reverse_active) {
        const int length = GetWindowTextLengthW(g.session.input_view);
        g.reverse_query.resize(static_cast<std::size_t>(length) + 1);
        if (length > 0) GetWindowTextW(g.session.input_view, g.reverse_query.data(), length + 1);
        g.reverse_query.resize(static_cast<std::size_t>(length));
        g.reverse_at = std::min(g.history_at, g.history.size());
        g.reverse_active = true;
    }
    for (std::size_t n = 0; n < g.history.size(); ++n) {
        if (g.reverse_at == 0) g.reverse_at = g.history.size();
        --g.reverse_at;
        const auto& candidate = g.history[g.reverse_at];
        if (g.reverse_query.empty() || candidate.find(g.reverse_query) != std::wstring::npos) {
            SetWindowTextW(g.session.input_view, candidate.c_str());
            SendMessageW(g.session.input_view, EM_SETSEL, -1, -1);
            return;
        }
    }
}

void complete_history() {
    if (g.history.empty()) return;
    if (!g.completion_active) {
        const int length = GetWindowTextLengthW(g.session.input_view);
        g.completion_prefix.resize(static_cast<std::size_t>(length) + 1, L'\0');
        if (length > 0) GetWindowTextW(g.session.input_view, g.completion_prefix.data(), length + 1);
        g.completion_prefix.resize(static_cast<std::size_t>(length));
        g.completion_at = g.history.size();
        g.completion_active = true;
    }
    for (std::size_t n = 0; n < g.history.size(); ++n) {
        if (g.completion_at == 0) g.completion_at = g.history.size();
        --g.completion_at;
        const auto& candidate = g.history[g.completion_at];
        if (!g.completion_prefix.empty() && candidate.starts_with(g.completion_prefix)) {
            SetWindowTextW(g.session.input_view, candidate.c_str());
            SendMessageW(g.session.input_view, EM_SETSEL, static_cast<WPARAM>(g.completion_prefix.size()), -1);
            return;
        }
    }
    SetWindowTextW(g.status, L"No matching command in history");
}

void submit() {
    const int length = GetWindowTextLengthW(g.session.input_view);
    std::wstring line(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(g.session.input_view, line.data(), length + 1);
    line.resize(static_cast<std::size_t>(length));
    write_input(line + L"\r");
    if (!line.empty() && (g.history.empty() || g.history.back() != line)) {
        g.history.push_back(line);
        if (g.history.size() > 500) {
            g.history.erase(g.history.begin());
        }
        persist_history();
    }
    g.history_at = g.history.size();
    SetWindowTextW(g.session.input_view, L"");
}

LRESULT CALLBACK input_proc(HWND h, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (message == WM_CHAR) { g.reverse_active = false; g.completion_active = false; }
    if (message == WM_KEYDOWN) {
        if (wp == VK_ESCAPE) {
            g.reverse_active = false;
            return 0;
        }
        if (wp == 'F' && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            show_find();
            return 0;
        }
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 &&
            (wp == VK_OEM_PLUS || wp == VK_ADD || wp == VK_OEM_MINUS || wp == VK_SUBTRACT || wp == '0')) {
            zoom_output(wp == '0' ? 10 - g.font_points : ((wp == VK_OEM_PLUS || wp == VK_ADD) ? 1 : -1));
            return 0;
        }
        if (wp == 'R' && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            reverse_search();
            return 0;
        }
        if (wp == 'V' && (GetKeyState(VK_CONTROL) & 0x8000) != 0 &&
            (GetKeyState(VK_SHIFT) & 0x8000) != 0) {
            SendMessageW(h, WM_PASTE, 0, 0);
            return 0;
        }
        if (wp == VK_TAB) {
            complete_history();
            return 0;
        }
        if (wp == VK_RETURN) {
            g.reverse_active = false;
            g.completion_active = false;
            submit();
            return 0;
        }
        if (wp == VK_UP && !g.history.empty()) {
            if (g.history_at > 0) {
                --g.history_at;
            }
            SetWindowTextW(h, g.history[g.history_at].c_str());
            SendMessageW(h, EM_SETSEL, -1, -1);
            return 0;
        }
        if (wp == VK_DOWN && g.history_at < g.history.size()) {
            ++g.history_at;
            SetWindowTextW(h, g.history_at < g.history.size() ? g.history[g.history_at].c_str() : L"");
            SendMessageW(h, EM_SETSEL, -1, -1);
            return 0;
        }
        if (wp == 'C' && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            write_input(L"\x03");
            return 0;
        }
    }
    if (message == WM_CONTEXTMENU) {
        show_context_menu(h, lp);
        return 0;
    }
    return DefSubclassProc(h, message, wp, lp);
}

void layout() {
    const SIZE size = client(g.main);
    const int strip = px(kStrip), input = px(kInputHeight), status = px(kStatus);
    place(g.powershell, px(10), px(6), px(116), strip - px(12));
    place(g.cmd, px(132), px(6), px(72), strip - px(12));
    place(g.clear, px(210), px(6), px(72), strip - px(12));
    if (g.search_view != nullptr) {
        place(g.search_view, px(300), px(7), px(210), strip - px(14));
        place(g.find_next_button, px(516), px(6), px(76), strip - px(12));
        ShowWindow(g.search_view, g.search_visible ? SW_SHOW : SW_HIDE);
        ShowWindow(g.find_next_button, g.search_visible ? SW_SHOW : SW_HIDE);
    }
    place(g.session.output_view, px(10), strip, size.cx - px(20), size.cy - strip - input - status - px(6));
    place(g.session.input_view, px(10), size.cy - input - status, size.cx - px(20), input - px(4));
    place(g.status, px(10), size.cy - status, size.cx - px(20), status);
    if (g.session.pseudo != nullptr) {
        COORD cells{static_cast<SHORT>(std::clamp<LONG>((size.cx - px(20)) / px(9), 40, 300)),
                    static_cast<SHORT>(std::clamp<LONG>((size.cy - strip - input - status) / px(19), 8, 120))};
        ResizePseudoConsole(g.session.pseudo, cells);
    }
}

LRESULT CALLBACK search_proc(HWND h, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (message == WM_KEYDOWN && wp == VK_RETURN) { find_next(); return 0; }
    if (message == WM_KEYDOWN && wp == VK_ESCAPE) {
        g.search_visible = false;
        ShowWindow(g.search_view, SW_HIDE);
        ShowWindow(g.find_next_button, SW_HIDE);
        layout();
        SetFocus(g.session.input_view);
        return 0;
    }
    return DefSubclassProc(h, message, wp, lp);
}

LRESULT CALLBACK output_proc(HWND h, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (message == WM_CONTEXTMENU) {
        show_context_menu(h, lp);
        return 0;
    }
    if (message == WM_KEYDOWN) {
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 &&
            (wp == VK_OEM_PLUS || wp == VK_ADD || wp == VK_OEM_MINUS || wp == VK_SUBTRACT || wp == '0')) {
            zoom_output(wp == '0' ? 10 - g.font_points : ((wp == VK_OEM_PLUS || wp == VK_ADD) ? 1 : -1));
            return 0;
        }
        if (wp == 'F' && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            show_find();
            return 0;
        }
        if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            SendMessageW(h, EM_SETSEL, 0, -1);
            return 0;
        }
        if (wp == 'L' && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            SendMessageW(h, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""));
            return 0;
        }
        if (wp == 'C' && (GetKeyState(VK_CONTROL) & 0x8000) != 0 &&
            (GetKeyState(VK_SHIFT) & 0x8000) != 0) {
            SendMessageW(h, WM_COPY, 0, 0);
            return 0;
        }
    }
    return DefSubclassProc(h, message, wp, lp);
}

LRESULT CALLBACK proc(HWND h, UINT message, WPARAM wp, LPARAM lp) {
    switch (message) {
    case WM_SIZE:
        layout();
        return 0;
    case WM_PAINT:
        if (g.glass) {
            paint_glass(h, palette().bg, [](HDC dc, const RECT& area) {
                const HBRUSH brush = CreateSolidBrush(palette().bg);
                FillRect(dc, &area, brush);
                DeleteObject(brush);
            });
            return 0;
        }
        break;
    case WM_NOTIFY: {
        const auto* header = reinterpret_cast<const NMHDR*>(lp);
        if (header != nullptr && header->idFrom == 1 && header->code == EN_LINK) {
            const auto* link = reinterpret_cast<const ENLINK*>(lp);
            if (link->msg == WM_LBUTTONUP) {
                std::wstring target(static_cast<std::size_t>(link->chrg.cpMax - link->chrg.cpMin) + 1, L'\0');
                TEXTRANGEW range{};
                range.chrg = link->chrg;
                range.lpstrText = target.data();
                SendMessageW(g.session.output_view, EM_GETTEXTRANGE, 0, reinterpret_cast<LPARAM>(&range));
                target.resize(wcsnlen_s(target.c_str(), target.size()));
                while (!target.empty() && (target.back() == L'.' || target.back() == L',' || target.back() == L')' || target.back() == L']')) target.pop_back();
                if (target.starts_with(L"https://") || target.starts_with(L"http://")) {
                    ShellExecuteW(h, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
            }
            return 0;
        }
        break;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == kPowerShell) {
            start_shell(false);
        } else if (LOWORD(wp) == kCmd) {
            start_shell(true);
        } else if (LOWORD(wp) == kFindNext) {
            find_next();
        } else if (LOWORD(wp) == kClear || LOWORD(wp) == kClearOutput) {
            SendMessageW(g.session.output_view, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""));
            SetFocus(g.session.input_view);
        } else if (LOWORD(wp) == kCopy) {
            SendMessageW(g.session.output_view, WM_COPY, 0, 0);
        } else if (LOWORD(wp) == kPaste) {
            SetFocus(g.session.input_view);
            SendMessageW(g.session.input_view, WM_PASTE, 0, 0);
        } else if (LOWORD(wp) == kSelectAll) {
            HWND focus = GetFocus();
            if (focus != g.session.input_view) focus = g.session.output_view;
            SetFocus(focus);
            SendMessageW(focus, EM_SETSEL, 0, -1);
        }
        return 0;
    case kOutput: {
        std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lp));
        append(*text);
        return 0;
    }
    case WM_CLOSE:
        stop_shell();
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        RemoveWindowSubclass(g.session.input_view, input_proc, kInputSubclass);
        RemoveWindowSubclass(g.session.output_view, output_proc, kInputSubclass);
        RemoveWindowSubclass(g.search_view, search_proc, kInputSubclass);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, message, wp, lp);
    }
}
} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR command_line, _In_ int) {
    apply_configured_language();
    LoadLibraryW(L"Msftedit.dll");
    g.main = window(kClass, t(Text::terminal_title), 920, 620, proc, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN);
    if (g.main == nullptr) {
        return 1;
    }
    g.session.output_view = ctl(g.main, L"RICHEDIT50W", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, 1);
    g.session.input_view = ctl(g.main, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, 2);
    g.status = ctl(g.main, L"STATIC", L"", SS_CENTERIMAGE, 0, 3);
    g.powershell = ctl(g.main, L"BUTTON", t(Text::terminal_power_shell), WS_TABSTOP, 0, kPowerShell);
    g.cmd = ctl(g.main, L"BUTTON", t(Text::terminal_cmd), WS_TABSTOP, 0, kCmd);
    g.clear = ctl(g.main, L"BUTTON", t(Text::terminal_clear), WS_TABSTOP, 0, kClear);
    g.search_view = ctl(g.main, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, 4);
    g.find_next_button = ctl(g.main, L"BUTTON", L"Find next", WS_TABSTOP, 0, kFindNext);
    if (g.session.output_view == nullptr || g.session.input_view == nullptr || g.status == nullptr) {
        return 1;
    }
    set_kind(g.powershell, Kind::page);
    set_kind(g.cmd, Kind::page);
    set_kind(g.clear, Kind::page);
    SendMessageW(g.session.output_view, EM_SETBKGNDCOLOR, 0, static_cast<LPARAM>(palette().bg));
    CHARFORMAT2W format{};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_BACKCOLOR;
    wcscpy_s(format.szFaceName, L"Cascadia Mono");
    format.yHeight = g.font_points * 20;
    format.crTextColor = palette().text;
    format.crBackColor = palette().bg;
    SendMessageW(g.session.output_view, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
    SendMessageW(g.session.output_view, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format));
    SendMessageW(g.session.input_view, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font()), TRUE);
    // Reuse WinCpp's shared acrylic/glass implementation and keep native controls legible above it.
    const Look look = current_look();
    g.glass = blur_behind(g.main, true, palette().bg, look.tint);
    if (g.glass) {
        paints_itself(g.main);
        see_through(g.session.output_view, true, look.tint);
        see_through(g.session.input_view, true, look.tint);
    }
    SendMessageW(g.session.output_view, EM_SETLIMITTEXT, 4 * 1024 * 1024, 0);
    SendMessageW(g.session.output_view, EM_AUTOURLDETECT, AURL_ENABLEURL, 0);
    SendMessageW(g.session.output_view, EM_SETEVENTMASK, 0, ENM_LINK);
    SetWindowSubclass(g.session.input_view, input_proc, kInputSubclass, 0);
    SetWindowSubclass(g.session.output_view, output_proc, kInputSubclass, 0);
    SetWindowSubclass(g.search_view, search_proc, kInputSubclass, 0);
    load_history();
    layout();
    ShowWindow(g.main, SW_SHOW);
    UpdateWindow(g.main);
    const bool cmd = command_line != nullptr && std::wstring_view(command_line).find(L"--cmd") != std::wstring_view::npos;
    start_shell(cmd);
    return ui::run(g.main);
}
