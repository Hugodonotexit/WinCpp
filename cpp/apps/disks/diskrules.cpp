#include "diskrules.h"

namespace wincpp::disks {

namespace {

std::wstring_view trim(std::wstring_view s) {
    const std::size_t first = s.find_first_not_of(L" \t");
    if (first == std::wstring_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(L" \t") - first + 1);
}

wchar_t upper(wchar_t c) noexcept {
    return c >= L'a' && c <= L'z' ? static_cast<wchar_t>(c - L'a' + L'A') : c;
}

/// Does the path start with this drive letter and a colon?
bool on_drive(std::wstring_view path, wchar_t letter) noexcept {
    return path.size() >= 2 && upper(path[0]) == letter && path[1] == L':';
}

} // namespace

std::optional<std::wstring> mount_point(std::wstring_view typed) {
    std::wstring_view s = trim(typed);
    while (!s.empty() && (s.back() == L'\\' || s.back() == L':')) {
        s.remove_suffix(1);
    }
    if (s.size() != 1) {
        return std::nullopt;
    }
    const wchar_t c = upper(s[0]);
    if (c < L'C' || c > L'Z') {
        return std::nullopt;
    }
    return std::wstring(1, c) + L":\\";
}

std::optional<wchar_t> destructible(std::wstring_view mount, std::wstring_view system, std::wstring_view exe) {
    if (mount.size() != 3 || mount[1] != L':' || mount[2] != L'\\') {
        return std::nullopt; // no letter, or mounted in a folder
    }
    const auto point = mount_point(mount.substr(0, 1));
    if (!point) {
        return std::nullopt;
    }
    const wchar_t letter = (*point)[0];
    if (on_drive(system, letter) || on_drive(exe, letter)) {
        return std::nullopt;
    }
    return letter;
}

std::optional<std::uint64_t> gigabytes(std::wstring_view typed) {
    const std::wstring_view s = trim(typed);
    double value = 0, scale = 1;
    bool fraction = false, digits = false;
    for (const wchar_t c : s) {
        if (c >= L'0' && c <= L'9') {
            digits = true;
            if (fraction) {
                scale /= 10;
                value += (c - L'0') * scale;
            } else {
                value = value * 10 + (c - L'0');
                if (value > 1e9) {
                    return std::nullopt;
                }
            }
        } else if ((c == L'.' || c == L',') && !fraction) {
            fraction = true;
        } else {
            return std::nullopt;
        }
    }
    if (!digits || value < 0.01 || value >= 1e7) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(value * static_cast<double>(1ULL << 30));
}

bool confirms(std::wstring_view typed, wchar_t letter) noexcept {
    const std::wstring_view s = trim(typed);
    return s.size() == 1 && upper(s[0]) == upper(letter);
}

std::wstring remove_command(wchar_t letter) {
    return L"Remove-Partition -DriveLetter " + std::wstring(1, letter) + L" -Confirm:$false";
}

std::wstring resize_command(wchar_t letter, std::uint64_t bytes) {
    return L"Resize-Partition -DriveLetter " + std::wstring(1, letter) + L" -Size " + std::to_wstring(bytes);
}

std::wstring create_command(unsigned disk, std::optional<std::uint64_t> bytes) {
    // only the partition made here is formatted
    return L"New-Partition -DiskNumber " + std::to_wstring(disk) + (bytes ? L" -Size " + std::to_wstring(*bytes) : std::wstring(L" -UseMaximumSize")) +
           L" -AssignDriveLetter | Format-Volume -FileSystem NTFS -Confirm:$false";
}

std::wstring powershell_arguments(std::wstring_view command) {
    // the reason Windows gives is printed as UTF-8 for failure_reason()
    return L"-NoProfile -NonInteractive -Command \"$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[Text.Encoding]::UTF8; try { " + std::wstring(command) +
           L" | Out-Null } catch { [Console]::Out.Write($_.Exception.Message); exit 1 }\"";
}

std::wstring failure_reason(std::wstring_view printed) {
    std::wstring out;
    for (const wchar_t c : trim(printed)) {
        const bool space = c == L'\r' || c == L'\n' || c == L'\t' || c == L' ';
        if (space && (out.empty() || out.back() == L' ')) {
            continue; // line breaks and runs of spaces become one space
        }
        if (!space && c < 0x20) {
            continue;
        }
        out += space ? L' ' : c;
        if (out.size() >= 400) {
            return out + L"\x2026";
        }
    }
    while (!out.empty() && out.back() == L' ') {
        out.pop_back();
    }
    return out;
}

} // namespace wincpp::disks
