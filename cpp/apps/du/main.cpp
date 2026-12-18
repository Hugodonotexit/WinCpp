// wincpp-du [X:] [--top N] [--depth D] [--logical] [--json]
// Reads the NTFS MFT (common/mft.h), sums sizes up the parent chain, prints the biggest folders and files.
// Needs administrator rights (a raw volume handle).
// shortcut: no --clean / quarantine yet (WinRust's rs-du has them).
#include <algorithm>
#include <chrono>
#include <cwchar>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/mft.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

using namespace wincpp;

namespace {

struct Row {
    std::wstring path;
    std::uint64_t bytes = 0;
};

std::size_t number_after(const std::vector<std::wstring_view>& args, std::wstring_view flag, std::size_t fallback) {
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == flag) {
            std::size_t value = 0;
            for (const wchar_t c : args[i + 1]) {
                if (c < L'0' || c > L'9' || value > 100'000'000) {
                    return fallback;
                }
                value = value * 10 + static_cast<std::size_t>(c - L'0');
            }
            return args[i + 1].empty() ? fallback : value;
        }
    }
    return fallback;
}

/// A JSON string body: UTF-8 with quotes, backslashes and control characters escaped.
std::string json_text(std::wstring_view text) {
    std::string out;
    for (const char c : to_utf8(text)) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char escaped[8] = {};
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
            out += escaped;
        } else {
            out += c;
        }
    }
    return out;
}

std::string json_rows(const std::vector<Row>& rows) {
    std::string out;
    for (const Row& row : rows) {
        if (!out.empty()) {
            out += ',';
        }
        out += "{\"path\":\"" + json_text(row.path) + "\",\"bytes\":" + std::to_string(row.bytes) + "}";
    }
    return out;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    apply_configured_language();
    const std::vector<std::wstring_view> args(argv + (argc > 0 ? 1 : 0), argv + argc);
    const auto flag = [&](std::wstring_view f) { return std::find(args.begin(), args.end(), f) != args.end(); };
    if (flag(L"--help") || flag(L"-h") || flag(L"/?")) {
        write_out(std::wstring(t(Text::du_usage)) + L"\n");
        return 0;
    }
    wchar_t drive = L'C';
    if (!args.empty() && args[0].size() == 2 && args[0][1] == L':' && ((args[0][0] | 0x20) >= L'a' && (args[0][0] | 0x20) <= L'z')) {
        drive = static_cast<wchar_t>(args[0][0] & ~0x20); // upper case
    }
    const std::size_t top = number_after(args, L"--top", 20), depth = number_after(args, L"--depth", 2);
    const bool logical = flag(L"--logical"), json = flag(L"--json");

    const auto started = std::chrono::steady_clock::now();
    const auto scanned = mft::scan(drive);
    if (!scanned) {
        write_err(scanned.error().message + L"\n");
        return 1;
    }
    const mft::Records& records = scanned.value();
    const auto total = mft::totals(records, logical);

    std::vector<std::pair<std::uint32_t, std::uint64_t>> dirs, files;
    for (const auto& [id, bytes] : total) {
        const auto it = records.find(id);
        if (id == mft::kRoot || it == records.end()) {
            continue;
        }
        if (!it->second.dir) {
            files.emplace_back(id, bytes);
        } else if (mft::path_of(records, id, drive).depth <= depth) {
            dirs.emplace_back(id, bytes);
        }
    }
    const auto rows = [&](std::vector<std::pair<std::uint32_t, std::uint64_t>>& items) {
        // biggest first; the id breaks ties so that two runs print the same order
        std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
        std::vector<Row> out;
        for (std::size_t i = 0; i < items.size() && i < top; ++i) {
            out.push_back(Row{mft::path_of(records, items[i].first, drive).path, items[i].second});
        }
        return out;
    };
    const std::vector<Row> dir_rows = rows(dirs), file_rows = rows(files);

    if (json) {
        const std::string text = "{\"drive\":\"" + json_text(std::wstring(1, drive)) + "\",\"folders\":[" + json_rows(dir_rows) + "],\"files\":[" + json_rows(file_rows) + "]}\n";
        write_out(to_wide(text));
        return 0;
    }
    const auto root = total.find(mft::kRoot);
    wchar_t seconds[32] = {};
    std::swprintf(seconds, std::size(seconds), L"%.2f", std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    std::wstring out = tf<Text::du_summary>(drive, records.size(), mft::human_size(root == total.end() ? 0 : root->second),
                                            t(logical ? Text::size_logical : Text::size_on_disk), std::wstring_view(seconds));
    out += L"\n\n" + tf<Text::du_folders>(depth) + L"\n";
    const auto print = [&](const std::vector<Row>& list) {
        for (const Row& row : list) {
            const std::wstring size = mft::human_size(row.bytes);
            out += std::wstring(size.size() < 10 ? 10 - size.size() : 0, L' ') + size + L"  " + row.path + L"\n";
        }
    };
    print(dir_rows);
    out += L"\n" + std::wstring(t(Text::du_files)) + L"\n";
    print(file_rows);
    write_out(out);
    return 0;
}
