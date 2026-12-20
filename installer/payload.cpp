#include "payload.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>

#include <wincpp/text.h>

#include <windows.h>

namespace wincpp::installer {

namespace {

Result<void> write_resource(int id, const std::filesystem::path& target) {
    const HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    const HGLOBAL loaded = found != nullptr ? LoadResource(nullptr, found) : nullptr;
    const void* bytes = loaded != nullptr ? LockResource(loaded) : nullptr;
    if (bytes == nullptr) {
        return Error{tf<Text::io_failed>(target.filename().native(), GetLastError())};
    }
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char*>(bytes), static_cast<std::streamsize>(SizeofResource(nullptr, found)));
    out.close();
    if (!out) {
        return Error{tf<Text::io_failed>(target.native(), static_cast<unsigned long>(ERROR_WRITE_FAULT))};
    }
    return {};
}

} // namespace

Result<void> unpack(std::span<const Embedded> table, std::span<const std::wstring_view> names, const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return Error{tf<Text::io_failed>(dir.native(), static_cast<unsigned long>(ec.value()))};
    }
    for (const std::wstring_view name : names) {
        const auto entry = std::find_if(table.begin(), table.end(), [name](const Embedded& e) { return e.name == name; });
        if (entry == table.end()) {
            return Error{tf<Text::inst_missing_source>(name)};
        }
        if (const auto written = write_resource(entry->id, dir / name); !written) {
            return written;
        }
    }
    return {};
}

bool carried_differs(std::span<const Embedded> table, std::wstring_view name, const std::filesystem::path& installed) {
    const auto entry = std::find_if(table.begin(), table.end(), [name](const Embedded& e) { return e.name == name; });
    if (entry == table.end()) {
        return false;
    }
    const HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(entry->id), RT_RCDATA);
    const HGLOBAL loaded = found != nullptr ? LoadResource(nullptr, found) : nullptr;
    const void* bytes = loaded != nullptr ? LockResource(loaded) : nullptr;
    if (bytes == nullptr) {
        return false;
    }
    const std::string_view carried(static_cast<const char*>(bytes), SizeofResource(nullptr, found));
    std::error_code ec;
    if (std::filesystem::file_size(installed, ec) != carried.size() || ec) {
        return true;
    }
    std::ifstream in(installed, std::ios::binary);
    const std::string have((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return have != carried;
}

} // namespace wincpp::installer
