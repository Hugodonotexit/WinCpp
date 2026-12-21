#include "docfilter.h"

#include <cwchar>
#include <thread>
#include <vector>

#include <windows.h>

#include <objbase.h>
#include <ole2.h>

#include <filter.h>
#include <filterr.h>
#include <ntquery.h>
#include <propsys.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/doctext.h>
#include <wincpp/utf16.h>

namespace wincpp::search {

namespace {

constexpr std::chrono::seconds kFilterTime{20};

/// Windows' own PDF filter takes a stream only, so LoadIFilter, which hands over a path, fails for it.
wil::com_ptr<IFilter> pdf_filter(const std::wstring& path) {
    static constexpr CLSID kPdfFilter = {0x6c337b26, 0x3e38, 0x4f98, {0x81, 0x3b, 0xfb, 0xa1, 0x8b, 0xab, 0x64, 0xf5}};
    wil::com_ptr<IUnknown> object;
    if (FAILED(CoCreateInstance(kPdfFilter, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&object)))) {
        return nullptr;
    }
    const auto with_stream = object.try_query<IInitializeWithStream>();
    wil::com_ptr<IStream> stream;
    if (!with_stream || FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &stream)) || FAILED(with_stream->Initialize(stream.get(), STGM_READ))) {
        return nullptr;
    }
    return object.try_query<IFilter>();
}

std::optional<std::wstring> filtered(const std::wstring& path) {
    wil::com_ptr<IFilter> filter;
#pragma warning(suppress : 6387) // no outer object: the header marks it as required, the documentation as optional
    if (FAILED(LoadIFilter(path.c_str(), nullptr, reinterpret_cast<void**>(filter.put()))) || !filter) {
        filter = pdf_filter(path);
        if (!filter) {
            return std::nullopt;
        }
    }
    ULONG flags = 0;
    if (FAILED(filter->Init(IFILTER_INIT_CANON_PARAGRAPHS | IFILTER_INIT_HARD_LINE_BREAKS | IFILTER_INIT_CANON_HYPHENS | IFILTER_INIT_CANON_SPACES | IFILTER_INIT_APPLY_INDEX_ATTRIBUTES, 0,
            nullptr, &flags))) {
        return std::nullopt;
    }
    std::wstring out;
    std::vector<wchar_t> buffer(4096);
    while (out.size() < doctext::kMaxText / 2) {
        STAT_CHUNK chunk = {};
        const SCODE got = filter->GetChunk(&chunk);
        if (got == FILTER_E_EMBEDDING_UNAVAILABLE || got == FILTER_E_LINK_UNAVAILABLE) {
            continue; // that chunk only
        }
        if (FAILED(got)) {
            break;
        }
        if ((chunk.flags & CHUNK_TEXT) == 0) {
            continue;
        }
        if (chunk.breakType != CHUNK_NO_BREAK) {
            out += L'\n';
        }
        for (;;) {
            ULONG n = static_cast<ULONG>(buffer.size());
            if (FAILED(filter->GetText(&n, buffer.data())) || n == 0 || out.size() >= doctext::kMaxText / 2) {
                break;
            }
            out.append(buffer.data(), std::min<std::size_t>(n, buffer.size()));
        }
    }
    return out;
}

} // namespace

std::optional<int> serve_filter() {
    // looked for in the plain text first: taking the command line apart loads shell32.dll and all it stands on,
    // some milliseconds that every search from the command line would wait for nothing
    if (std::wcsstr(GetCommandLineW(), kFilterArgument.data()) == nullptr) {
        return std::nullopt;
    }
    int argc = 0;
    const wil::unique_hlocal_ptr<wchar_t*[]> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
    if (!argv || argc < 2 || argv[1] != kFilterArgument) {
        return std::nullopt;
    }
    if (argc != 3) {
        return 1;
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // no crash dialog for a broken file
    const auto com = wil::CoInitializeEx_failfast(COINIT_MULTITHREADED);
    const auto text = filtered(argv[2]);
    if (!text) {
        return 1;
    }
    const std::string bytes = to_utf8(*text);
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    for (std::size_t at = 0; at < bytes.size();) {
        DWORD wrote = 0;
        if (!WriteFile(out, bytes.data() + at, static_cast<DWORD>(std::min<std::size_t>(bytes.size() - at, 1U << 20)), &wrote, nullptr) || wrote == 0) {
            break; // the asker has gone
        }
        at += wrote;
    }
    return 0;
}

std::optional<std::string> run_apart(const std::wstring& exe, std::wstring command, std::chrono::milliseconds limit) {
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), nullptr, TRUE};
    wil::unique_handle read, write;
    if (!CreatePipe(&read, &write, &inherit, 0) || !SetHandleInformation(read.get(), HANDLE_FLAG_INHERIT, 0)) {
        return std::nullopt;
    }
    const wil::unique_hfile nothing(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));
    // only these three handles reach the child, whatever else this process holds open on other threads
    HANDLE passed[] = {nothing.get(), write.get()};
    SIZE_T room = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &room);
    std::vector<char> list_bytes(room);
    const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list_bytes.data());
    if (!nothing || list == nullptr || !InitializeProcThreadAttributeList(list, 1, 0, &room)) {
        return std::nullopt;
    }
    const auto free_list = wil::scope_exit([list] { DeleteProcThreadAttributeList(list); });
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, passed, sizeof(passed), nullptr, nullptr)) {
        return std::nullopt;
    }
    STARTUPINFOEXW startup = {};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = nothing.get();
    startup.StartupInfo.hStdOutput = write.get();
    startup.StartupInfo.hStdError = nothing.get();
    startup.lpAttributeList = list;
    wil::unique_process_information process;
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo, &process)) {
        return std::nullopt;
    }
    write.reset(); // ours; the pipe ends when the child closes its own
    std::string out;
    {
        // read while it runs: a long text would fill the pipe and stall the child
        const std::jthread reader([&] {
            std::vector<char> buffer(1 << 16);
            DWORD got = 0;
            while (ReadFile(read.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) && got != 0) {
                if (out.size() < doctext::kMaxText) {
                    out.append(buffer.data(), got);
                }
            }
        });
        if (WaitForSingleObject(process.hProcess, static_cast<DWORD>(limit.count())) != WAIT_OBJECT_0) {
            TerminateProcess(process.hProcess, 9);
            WaitForSingleObject(process.hProcess, 5000);
        }
    } // the reader ends with the child: its end of the pipe is closed
    DWORD code = 9;
    GetExitCodeProcess(process.hProcess, &code);
    if (code == 0) {
        return out;
    }
    if (code == 1) {
        return std::nullopt;
    }
    return std::string(); // crashed or cut off: a file without text
}

std::optional<std::string> filtered_text(const std::wstring& path) {
    if (path.find(L'"') != std::wstring::npos) {
        return std::nullopt; // no file name holds one; nothing odd goes into a command line
    }
    wchar_t exe[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (n == 0 || n >= std::size(exe)) {
        return std::nullopt;
    }
    return run_apart(exe, L"\"" + std::wstring(exe) + L"\" " + std::wstring(kFilterArgument) + L" \"" + path + L"\"", kFilterTime);
}

} // namespace wincpp::search
