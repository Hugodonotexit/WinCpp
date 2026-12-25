#include "newkinds.h"

#include <algorithm>

#include <windows.h>

#include <shlobj.h>
#include <shlwapi.h>

#include <wil/resource.h>

#include <wincpp/registry.h>
#include <wincpp/utf16.h>

namespace wincpp::files {

namespace {

std::wstring text_at(const std::wstring& key, std::wstring_view name) {
    const auto value = reg_read(key, name);
    return value && value.value() ? reg_as_string(*value.value()).value_or(std::wstring()) : std::wstring();
}

/// "FileName" is a full path, or a name in one of the folders for templates. Empty when the file is not there.
std::filesystem::path pattern_at(const std::wstring& said) {
    wchar_t whole[MAX_PATH * 2] = {};
    const DWORD n = ExpandEnvironmentStringsW(said.c_str(), whole, static_cast<DWORD>(std::size(whole)));
    const std::filesystem::path file = n > 0 && n <= std::size(whole) ? whole : said.c_str();
    std::vector<std::filesystem::path> places;
    if (file.is_absolute()) {
        places.push_back(file);
    } else {
        for (const KNOWNFOLDERID& id : {FOLDERID_Templates, FOLDERID_CommonTemplates}) {
            if (wil::unique_cotaskmem_string folder; SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &folder))) {
                places.push_back(std::filesystem::path(folder.get()) / file);
            }
        }
        wchar_t windows[MAX_PATH] = {};
        if (const UINT size = GetWindowsDirectoryW(windows, MAX_PATH); size > 0 && size < MAX_PATH) {
            places.push_back(std::filesystem::path(windows) / L"ShellNew" / file);
        }
    }
    std::error_code ec;
    const auto there = std::find_if(places.begin(), places.end(), [&ec](const std::filesystem::path& one) { return std::filesystem::is_regular_file(one, ec); });
    return there != places.end() ? *there : std::filesystem::path();
}

std::optional<ShellNew> shell_new_at(const std::wstring& key) {
    const auto names = reg_value_names(key);
    if (!names || names.value().empty()) {
        return std::nullopt;
    }
    ShellNew says;
    for (const std::wstring& name : names.value()) {
        if (iequals(name, L"NullFile")) {
            says.null_file = true;
        } else if (iequals(name, L"Command") || iequals(name, L"Handler")) {
            says.runs_program = true;
        } else if (iequals(name, L"FileName")) {
            says.file = pattern_at(text_at(key, name)).native();
        } else if (iequals(name, L"Data")) {
            if (const auto value = reg_read(key, name); value && value.value()) {
                says.data = value.value()->data;
            }
        }
    }
    return says;
}

/// What Windows calls files of this kind; the extension where it has no name for them.
std::wstring label_of(const std::wstring& extension) {
    wchar_t name[256] = {};
    DWORD size = static_cast<DWORD>(std::size(name));
    if (SUCCEEDED(AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_FRIENDLYDOCNAME, extension.c_str(), nullptr, name, &size)) && name[0] != 0) {
        return name;
    }
    return extension.substr(1);
}

} // namespace

std::optional<NewKind> kind_of(std::wstring_view extension, const ShellNew& says) {
    if (says.runs_program || extension.size() < 2 || extension.front() != L'.') {
        return std::nullopt;
    }
    NewKind kind;
    kind.extension = extension;
    if (!says.data.empty()) {
        kind.what = NewKind::What::data;
        kind.data = says.data;
    } else if (!says.file.empty()) {
        kind.what = NewKind::What::copy;
        kind.pattern = says.file;
    } else if (!says.null_file) {
        return std::nullopt;
    }
    return kind;
}

std::vector<NewKind> registered_kinds() {
    std::vector<NewKind> out;
    const auto classes = reg_subkeys(L"HKCR\\");
    if (!classes) {
        return out;
    }
    for (const std::wstring& extension : classes.value()) {
        if (extension.size() < 2 || extension.front() != L'.' || iequals(extension, L".txt")) {
            continue;
        }
        const std::wstring key = L"HKCR\\" + extension;
        auto says = shell_new_at(key + L"\\ShellNew");
        if (!says) {
            if (const std::wstring owner = text_at(key, L""); !owner.empty()) {
                says = shell_new_at(key + L'\\' + owner + L"\\ShellNew");
            }
        }
        if (auto kind = says ? kind_of(extension, *says) : std::nullopt) {
            kind->label = label_of(extension);
            out.push_back(std::move(*kind));
        }
    }
    std::sort(out.begin(), out.end(), [](const NewKind& a, const NewKind& b) { return StrCmpLogicalW(a.label.c_str(), b.label.c_str()) < 0; });
    return out;
}

std::wstring with_extension(std::wstring_view name, std::wstring_view extension) {
    std::wstring out(name);
    if (name.find(L'.') == std::wstring_view::npos) {
        out += extension;
    }
    return out;
}

std::wstring for_a_name(std::wstring_view label) {
    std::wstring out;
    std::copy_if(label.begin(), label.end(), std::back_inserter(out), [](wchar_t c) { return c >= L' ' && std::wstring_view(L"\\/:*?\"<>|").find(c) == std::wstring_view::npos; });
    return out;
}

} // namespace wincpp::files
