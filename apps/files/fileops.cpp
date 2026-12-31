#include "fileops.h"

#include <algorithm>
#include <filesystem>
#include <vector>

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>

#include <wrl/implements.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/ui/ui.h>
#include <wincpp/utf16.h>

#include "filecore.h"
#include "openers.h"

namespace wincpp::files::ops {

namespace {

wil::com_ptr<IFileOperation> operation(HWND owner, DWORD flags) {
    wil::com_ptr<IFileOperation> op;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op))) || FAILED(op->SetOwnerWindow(owner)) || FAILED(op->SetOperationFlags(flags))) {
        return nullptr;
    }
    return op;
}

wil::com_ptr<IShellItem> item_of(const std::wstring& path) {
    wil::com_ptr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
        return nullptr;
    }
    return item;
}

bool perform(IFileOperation& op) {
    BOOL aborted = FALSE;
    return SUCCEEDED(op.PerformOperations()) && SUCCEEDED(op.GetAnyOperationsAborted(&aborted)) && !aborted;
}

UINT drop_effect_format() {
    static const UINT format = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    return format;
}

} // namespace

bool remove(HWND owner, std::span<const std::wstring> paths, bool permanent) {
    // FOF_ALLOWUNDO sends to the Recycle Bin; without it Windows asks before it deletes for good
    const auto op = operation(owner, permanent ? FOF_WANTNUKEWARNING : FOF_ALLOWUNDO | FOFX_ADDUNDORECORD | FOFX_RECYCLEONDELETE | FOF_WANTNUKEWARNING);
    if (!op) {
        return false;
    }
    bool any = false;
    for (const std::wstring& path : paths) {
        const auto item = item_of(path);
        any = (item && SUCCEEDED(op->DeleteItem(item.get(), nullptr))) || any;
    }
    return any && perform(*op);
}

bool rename(HWND owner, const std::wstring& path, const std::wstring& new_name) {
    const auto op = operation(owner, FOF_ALLOWUNDO | FOFX_ADDUNDORECORD);
    const auto item = item_of(path);
    return op && item && SUCCEEDED(op->RenameItem(item.get(), new_name.c_str(), nullptr)) && perform(*op);
}

bool new_folder(HWND owner, const std::wstring& folder, const std::wstring& name) {
    const auto op = operation(owner, FOF_ALLOWUNDO | FOFX_ADDUNDORECORD);
    const auto into = item_of(folder);
    return op && into && SUCCEEDED(op->NewItem(into.get(), FILE_ATTRIBUTE_DIRECTORY, name.c_str(), nullptr, nullptr)) && perform(*op);
}

namespace {

/// The files as the shell's data object: what the clipboard and a drag both carry.
wil::com_ptr<IDataObject> data_of(std::span<const std::wstring> paths) {
    std::vector<PCIDLIST_ABSOLUTE> ids;
    const auto free_ids = wil::scope_exit([&ids] {
        for (const PCIDLIST_ABSOLUTE id : ids) {
            CoTaskMemFree(const_cast<PIDLIST_ABSOLUTE>(id));
        }
    });
    for (const std::wstring& path : paths) {
        PIDLIST_ABSOLUTE id = nullptr;
        if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &id, 0, nullptr)) && id != nullptr) {
            ids.push_back(id);
        }
    }
    wil::com_ptr<IShellItemArray> items;
    wil::com_ptr<IDataObject> data;
    if (ids.empty() || FAILED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(ids.size()), ids.data(), &items)) ||
        FAILED(items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)))) {
        return nullptr;
    }
    return data;
}

std::vector<std::wstring> files_of(HDROP drop) {
    std::vector<std::wstring> out;
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        std::wstring path(DragQueryFileW(drop, i, nullptr, 0) + std::size_t{1}, L'\0');
        path.resize(DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size())));
        out.push_back(std::move(path));
    }
    return out;
}

/// The files a data object holds; none for what a program would only make when it is dropped.
std::vector<std::wstring> files_in(IDataObject* data) {
    FORMATETC format = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium = {};
    if (data == nullptr || FAILED(data->GetData(&format, &medium))) {
        return {};
    }
    const auto free_medium = wil::scope_exit([&medium] { ReleaseStgMedium(&medium); });
    return files_of(static_cast<HDROP>(medium.hGlobal));
}

/// Hands every drop on to the drop target the shell has for the folder under the pointer.
class FolderDrop : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDropTarget> {
  public:
    explicit FolderDrop(DropSite site) : site_(std::move(site)) {}

    IFACEMETHODIMP DragEnter(IDataObject* data, DWORD keys, POINTL at, DWORD* effect) override {
        data_ = data;
        folder_.clear();
        inner_.reset();
        return follow(keys, at, effect);
    }
    IFACEMETHODIMP DragOver(DWORD keys, POINTL at, DWORD* effect) override { return follow(keys, at, effect); }
    IFACEMETHODIMP DragLeave() override {
        leave();
        data_.reset();
        site_.left();
        return S_OK;
    }
    IFACEMETHODIMP Drop(IDataObject* data, DWORD keys, POINTL at, DWORD* effect) override {
        const DWORD buttons = keys_; // none is down any more: the last move says which it was
        DWORD last = *effect;
        if (at.x != at_.x || at.y != at_.y) { // else it goes where the mark was: asking again could scroll
            follow(keys_, at, &last);
        }
        const wil::com_ptr<IDropTarget> inner = std::move(inner_);
        const std::wstring folder = std::move(folder_);
        folder_.clear();
        data_.reset();
        site_.left();
        if (!inner) {
            *effect = DROPEFFECT_NONE;
            return S_OK;
        }
        const std::vector<std::wstring> paths = files_in(data);
        // with Ctrl it is a copy beside the first, with Alt a shortcut, and the right button asks
        const bool stays = (keys & (MK_CONTROL | kAltKey)) == 0 && (buttons & MK_RBUTTON) == 0 && drop_stays(paths, folder);
        site_.dropped(paths, folder, {at.x, at.y}, stays);
        if (stays) {
            *effect = DROPEFFECT_NONE;
            return inner->DragLeave();
        }
        return inner->Drop(data, keys, at, effect);
    }

  private:
    HRESULT follow(DWORD keys, POINTL at, DWORD* effect) {
        keys_ = keys;
        at_ = at;
        std::wstring folder = site_.folder({at.x, at.y});
        if (folder == folder_ && inner_) {
            return inner_->DragOver(keys, at, effect);
        }
        if (folder != folder_) {
            leave();
            folder_ = std::move(folder);
            wil::com_ptr<IShellItem> item;
            if (!folder_.empty() && SUCCEEDED(SHCreateItemFromParsingName(folder_.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
                SUCCEEDED(item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&inner_)))) {
                return inner_->DragEnter(data_.get(), keys, at, effect);
            }
            inner_.reset();
        }
        *effect = DROPEFFECT_NONE;
        return S_OK;
    }
    void leave() {
        if (const wil::com_ptr<IDropTarget> inner = std::move(inner_)) {
            inner->DragLeave();
        }
        inner_.reset();
        folder_.clear();
    }

    static constexpr DWORD kAltKey = 0x20; // of the OLE headers of old
    DropSite site_;
    wil::com_ptr<IDataObject> data_;
    std::wstring folder_; // inner_ is the target of this one
    wil::com_ptr<IDropTarget> inner_;
    DWORD keys_ = 0; // of the last move, and where it was
    POINTL at_ = {};
};

} // namespace

namespace {

/// The programs registered for the file's kind: the ones Windows recommends, or all that say they can open it.
std::vector<Opener> handlers_of(const std::wstring& path, ASSOC_FILTER filter) {
    std::vector<Opener> out;
    const wchar_t* extension = PathFindExtensionW(path.c_str());
    wil::com_ptr<IEnumAssocHandlers> all;
    if (FAILED(SHAssocEnumHandlers(*extension != 0 ? extension : L".", filter, &all))) {
        return out;
    }
    for (;;) {
        wil::com_ptr<IAssocHandler> one;
        ULONG got = 0;
        if (all->Next(1, &one, &got) != S_OK || got == 0) {
            break;
        }
        wil::unique_cotaskmem_string name;
        if (SUCCEEDED(one->GetUIName(&name)) && name && name.get()[0] != 0) {
            out.push_back({name.get(), std::move(one)});
        }
    }
    return out;
}

/// wincpp-files: this program, the one beside it, or the one in its installed folder.
std::filesystem::path files_exe() {
    const std::filesystem::path own = exe_path();
    std::error_code ec;
    for (const std::filesystem::path& candidate : {own.parent_path() / L"wincpp-files.exe", own.parent_path().parent_path() / L"files" / L"wincpp-files.exe"}) {
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

} // namespace

std::optional<std::wstring> pick_program(HWND owner) {
    const std::filesystem::path exe = files_exe();
    wchar_t temp[MAX_PATH] = {};
    if (exe.empty() || GetTempPathW(MAX_PATH, temp) == 0) {
        return std::nullopt;
    }
    const std::filesystem::path result = std::filesystem::path(temp) / (L"wincpp-pick-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".txt");
    std::wstring line = L"\"" + exe.native() + L"\" " + std::wstring(kPickOption) + L"\"" + result.native() + L"\"";
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information made;
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &made)) {
        return std::nullopt;
    }
    EnableWindow(owner, FALSE);
    for (;;) {
        const HANDLE ended = made.hProcess;
        if (MsgWaitForMultipleObjects(1, &ended, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0 + 1) {
            break; // the window was closed, with a pick or without
        }
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) {
                PostQuitMessage(static_cast<int>(m.wParam)); // ours to end as well, once this is through
                EnableWindow(owner, TRUE);
                return std::nullopt;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    const auto picked = read_file(result);
    DeleteFileW(result.c_str());
    if (!picked || !picked.value() || picked.value()->empty()) {
        return std::nullopt;
    }
    std::wstring program = to_wide(*picked.value());
    return GetFileAttributesW(program.c_str()) != INVALID_FILE_ATTRIBUTES ? std::optional<std::wstring>(std::move(program)) : std::nullopt;
}

Openers openers_of(const std::wstring& path) {
    Openers out{handlers_of(path, ASSOC_FILTER_RECOMMENDED), handlers_of(path, ASSOC_FILTER_NONE)};
    std::erase_if(out.others, [&out](const Opener& other) {
        return std::any_of(out.recommended.begin(), out.recommended.end(), [&other](const Opener& known) { return known.name == other.name; });
    });
    std::sort(out.others.begin(), out.others.end(), [](const Opener& a, const Opener& b) { return CompareStringOrdinal(a.name.c_str(), -1, b.name.c_str(), -1, TRUE) == CSTR_LESS_THAN; });
    out.others.erase(std::unique(out.others.begin(), out.others.end(), [](const Opener& a, const Opener& b) { return a.name == b.name; }), out.others.end());
    return out;
}

bool open_file(const Opener& opener, const std::wstring& path) {
    const std::wstring one[] = {path};
    const wil::com_ptr<IDataObject> data = data_of(one);
    return data && SUCCEEDED(opener.handler->Invoke(data.get()));
}

bool open_file(HWND owner, const std::wstring& program, const std::wstring& path) {
    const std::wstring argument = L"\"" + path + L"\"";
    SHELLEXECUTEINFOW run = {sizeof(run)};
    run.hwnd = owner;
    run.lpFile = program.c_str();
    run.lpParameters = argument.c_str();
    run.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&run) != FALSE;
}

void open_with(HWND owner, const std::wstring& path) {
    constexpr UINT kOther = 10'000;
    constexpr std::size_t kMost = 40; // a menu, not a catalogue
    auto [recommended, others] = openers_of(path);
    if (others.size() > kMost) {
        others.resize(kMost);
    }
    // ids: 1.. the recommended ones, then the others
    std::vector<ui::MenuLine> lines;
    UINT id = 0;
    for (const Opener& one : recommended) {
        lines.push_back({one.name, ++id, false, {}});
    }
    if (!others.empty()) {
        ui::MenuLine more{std::wstring(t(Text::fm_open_with_more)), 0, false, {}};
        for (const Opener& one : others) {
            more.more.push_back({one.name, ++id, false, {}});
        }
        lines.push_back(std::move(more));
    }
    if (!lines.empty()) {
        lines.push_back({});
    }
    lines.push_back({std::wstring(t(Text::fm_open_with_other)), kOther, false, {}});
    POINT at{};
    GetCursorPos(&at);
    const UINT chosen = ui::choose(owner, lines, at.x, at.y);
    if (chosen == 0) {
        return;
    }
    if (chosen == kOther) {
        if (const auto program = pick_program(owner)) {
            (void)open_file(owner, *program, path);
        }
        return;
    }
    const std::size_t index = chosen - 1;
    (void)open_file(index < recommended.size() ? recommended[index] : others[index - recommended.size()], path);
}

void drag(HWND owner, std::span<const std::wstring> paths) {
    if (const wil::com_ptr<IDataObject> data = data_of(paths)) {
        DWORD effect = DROPEFFECT_NONE;
        SHDoDragDrop(owner, data.get(), nullptr, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
    }
}

void accept_drops(HWND window, DropSite site) {
    const auto target = Microsoft::WRL::Make<FolderDrop>(std::move(site));
    if (target) {
        RegisterDragDrop(window, target.Get()); // the window keeps it alive until refuse_drops
    }
}

void refuse_drops(HWND window) {
    RevokeDragDrop(window);
}

bool to_clipboard(std::span<const std::wstring> paths, bool cut) {
    const wil::com_ptr<IDataObject> data = data_of(paths);
    if (!data) {
        return false;
    }
    // what a paste should do with them: Explorer reads this to tell a cut from a copy
    wil::unique_hglobal effect(GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD)));
    if (!effect) {
        return false;
    }
    if (auto* value = static_cast<DWORD*>(GlobalLock(effect.get()))) {
        *value = cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        GlobalUnlock(effect.get());
    }
    FORMATETC format = {static_cast<CLIPFORMAT>(drop_effect_format()), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium = {};
    medium.tymed = TYMED_HGLOBAL;
    medium.hGlobal = effect.get();
    if (SUCCEEDED(data->SetData(&format, &medium, TRUE))) {
        effect.release(); // the data object owns it now
    }
    if (FAILED(OleSetClipboard(data.get()))) {
        return false;
    }
    OleFlushClipboard(); // stays on the clipboard after this window closes
    return true;
}

bool can_paste() {
    return IsClipboardFormatAvailable(CF_HDROP) != FALSE;
}

std::optional<std::vector<std::wstring>> cut_files() {
    std::vector<std::wstring> out;
    if (!IsClipboardFormatAvailable(drop_effect_format()) || !can_paste()) {
        return out;
    }
    if (!OpenClipboard(nullptr)) {
        return std::nullopt;
    }
    const auto close = wil::scope_exit([] { CloseClipboard(); });
    // both belong to the clipboard: they are only read
    const HANDLE effect = GetClipboardData(drop_effect_format());
    if (effect == nullptr || GlobalSize(effect) < sizeof(DWORD)) {
        return out;
    }
    const auto* value = static_cast<const DWORD*>(GlobalLock(effect));
    const bool cut = value != nullptr && (*value & DROPEFFECT_MOVE) != 0;
    GlobalUnlock(effect);
    if (const HANDLE files = cut ? GetClipboardData(CF_HDROP) : nullptr) {
        out = files_of(static_cast<HDROP>(files));
    }
    return out;
}

void forget_cut() {
    OleSetClipboard(nullptr);
}

namespace {

std::wstring path_of(IShellItem* item) {
    wil::unique_cotaskmem_string path;
    return item != nullptr && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) ? std::wstring(path.get()) : std::wstring();
}

/// Writes down where each pasted item came from and what it is now.
class Arrivals : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IFileOperationProgressSink> {
  public:
    std::vector<Pasted> seen;

    IFACEMETHODIMP StartOperations() override { return S_OK; }
    IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    IFACEMETHODIMP PreRenameItem(DWORD, IShellItem*, PCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostRenameItem(DWORD, IShellItem*, PCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, PCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostMoveItem(DWORD, IShellItem* item, IShellItem*, PCWSTR, HRESULT result, IShellItem* now) override { return note(item, result, now, true); }
    IFACEMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, PCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostCopyItem(DWORD, IShellItem* item, IShellItem*, PCWSTR, HRESULT result, IShellItem* now) override { return note(item, result, now, false); }
    IFACEMETHODIMP PreDeleteItem(DWORD, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreNewItem(DWORD, IShellItem*, PCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostNewItem(DWORD, IShellItem*, PCWSTR, PCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
    IFACEMETHODIMP ResetTimer() override { return S_OK; }
    IFACEMETHODIMP PauseTimer() override { return S_OK; }
    IFACEMETHODIMP ResumeTimer() override { return S_OK; }

  private:
    HRESULT note(IShellItem* item, HRESULT result, IShellItem* now, bool moved) {
        if (SUCCEEDED(result) && seen.size() < 10000) {
            try {
                Pasted one{path_of(item), path_of(now), moved, false};
                if (!one.from.empty() && !one.to.empty()) {
                    seen.push_back(std::move(one));
                }
            } catch (...) { // out of memory: the paste goes on, only its undo knows less
            }
        }
        return S_OK;
    }
};

} // namespace

bool move_into(HWND owner, const std::wstring& path, const std::wstring& folder) {
    const auto op = operation(owner, FOF_ALLOWUNDO | FOFX_ADDUNDORECORD);
    const auto item = item_of(path);
    const auto into = item_of(folder);
    return op && item && into && SUCCEEDED(op->MoveItem(item.get(), into.get(), nullptr, nullptr)) && perform(*op);
}

namespace {

enum class Clash : std::size_t { rename, overwrite, skip }; // in the order of the buttons

/// Whether `folder` holds something else called `name` that `path` could take the place of: a file for a file, a folder
/// for a folder. The very same one under another path (a mapped drive) is not something else.
bool clashes(const std::wstring& folder, const std::wstring& path, const std::wstring& name) {
    const std::wstring there = join(folder, name);
    const DWORD old = GetFileAttributesW(there.c_str()), fresh = GetFileAttributesW(path.c_str());
    std::error_code ec;
    return old != INVALID_FILE_ATTRIBUTES && fresh != INVALID_FILE_ATTRIBUTES && ((old ^ fresh) & FILE_ATTRIBUTE_DIRECTORY) == 0 && !std::filesystem::equivalent(there, path, ec);
}

/// What to do with the files whose names are taken; nothing when the paste was called off.
std::optional<Clash> ask_clash(HWND owner, std::span<const std::wstring> taken) {
    constexpr std::size_t kNamed = 5;
    std::wstring names;
    for (std::size_t i = 0; i < std::min(taken.size(), kNamed); ++i) {
        names += L"\n" + std::wstring(leaf_of(taken[i]));
    }
    if (taken.size() > kNamed) {
        names += L"\n\x2026";
    }
    const bool one = taken.size() == 1;
    const bool folders = std::any_of(taken.begin(), taken.end(), [](const std::wstring& path) { return (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_DIRECTORY) != 0; });
    const std::wstring answers[] = {std::wstring(t(Text::fm_clash_rename)), std::wstring(t(folders ? Text::fm_clash_merge : Text::fm_clash_overwrite)), std::wstring(t(Text::fm_clash_skip))};
    const auto picked = ui::ask(owner, t(Text::fm_clash_title), one ? tf<Text::fm_clash_one>(leaf_of(taken.front())) : tf<Text::fm_clash_many>(taken.size()) + names, answers);
    return picked ? std::optional(static_cast<Clash>(*picked)) : std::nullopt;
}

/// One run of the shell's copying or moving.
bool put(HWND owner, IDataObject* data, IShellItem* into, bool move, bool over, std::vector<Pasted>* done) {
    // over: the user has just said so, for these files. Otherwise nothing is written over, whatever comes up meanwhile
    const auto op = operation(owner, FOF_ALLOWUNDO | FOFX_ADDUNDORECORD | static_cast<DWORD>(over ? FOF_NOCONFIRMATION : FOF_RENAMEONCOLLISION));
    if (!op || data == nullptr) {
        return false;
    }
    const auto arrivals = done != nullptr ? Microsoft::WRL::Make<Arrivals>() : nullptr;
    DWORD cookie = 0;
    const bool watched = arrivals && SUCCEEDED(op->Advise(arrivals.Get(), &cookie));
    const HRESULT queued = move ? op->MoveItems(data, into) : op->CopyItems(data, into);
    const bool ok = SUCCEEDED(queued) && perform(*op);
    if (watched) {
        op->Unadvise(cookie);
        // what arrived is told even when the user stopped half way: that half can be undone too
        for (Pasted& one : arrivals->seen) {
            one.over = over;
            done->push_back(std::move(one));
        }
    }
    return ok;
}

} // namespace

bool paste(HWND owner, const std::wstring& folder, std::vector<Pasted>* done) {
    wil::com_ptr<IDataObject> data;
    if (FAILED(OleGetClipboard(&data))) {
        return false;
    }
    FORMATETC files = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    if (data->QueryGetData(&files) != S_OK) {
        return false;
    }
    bool move = false;
    FORMATETC format = {static_cast<CLIPFORMAT>(drop_effect_format()), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium = {};
    if (SUCCEEDED(data->GetData(&format, &medium))) {
        if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal != nullptr && GlobalSize(medium.hGlobal) >= sizeof(DWORD)) {
            if (const auto* value = static_cast<const DWORD*>(GlobalLock(medium.hGlobal))) {
                move = (*value & DROPEFFECT_MOVE) != 0;
                GlobalUnlock(medium.hGlobal);
            }
        }
        ReleaseStgMedium(&medium);
    }
    const auto into = item_of(folder);
    if (!into) {
        return false;
    }
    const std::vector<std::wstring> paths = files_in(data.get());
    PasteSort sorted = sort_paste(paths, folder, move, [&folder](const std::wstring& path, const std::wstring& name) { return clashes(folder, path, name); });
    if (sorted.free.size() == paths.size()) {
        // as the clipboard has them: files of the Recycle Bin get their names back that way
        if (!put(owner, data.get(), into.get(), move, false, done)) {
            return false;
        }
    } else {
        bool over = false;
        if (!sorted.taken.empty()) {
            const auto answer = ask_clash(owner, sorted.taken);
            if (!answer) {
                return false;
            }
            over = *answer == Clash::overwrite;
            if (*answer == Clash::rename) {
                sorted.free.insert(sorted.free.end(), sorted.taken.begin(), sorted.taken.end());
            }
        }
        if (!over && sorted.free.empty()) {
            return false; // all skipped, or cut and pasted where they are: they stay on the clipboard
        }
        if ((over && !put(owner, data_of(sorted.taken).get(), into.get(), move, true, done)) || (!sorted.free.empty() && !put(owner, data_of(sorted.free).get(), into.get(), move, false, done))) {
            return false;
        }
    }
    if (move) {
        OleSetClipboard(nullptr); // cut files are pasted once
    }
    return true;
}

void properties(HWND owner, const std::wstring& path) {
    SHObjectProperties(owner, SHOP_FILEPATH, path.c_str(), nullptr);
}

std::vector<NewKind> new_kinds() {
    using enum NewKind::What;
    std::vector<NewKind> out;
    out.push_back({folder, {}, std::wstring(t(Text::fm_new_folder)), {}, {}});
    out.push_back({shortcut, L".lnk", std::wstring(t(Text::fm_new_shortcut)), {}, {}});
    out.push_back({empty, L".txt", std::wstring(t(Text::desk_new_text)), {}, {}});
    std::vector<NewKind> registered = registered_kinds();
    std::move(registered.begin(), registered.end(), std::back_inserter(out));
    return out;
}

std::vector<ui::MenuLine> new_lines(std::span<const NewKind> kinds, UINT first) {
    std::vector<ui::MenuLine> out;
    for (const NewKind& kind : kinds) {
        if (kind.what != NewKind::What::folder && kind.what != NewKind::What::shortcut && out.size() == 2) {
            out.push_back({}); // a line between those two and the files
        }
        out.push_back({kind.label, first++, false, {}});
    }
    return out;
}

namespace {

/// Through the shell: it asks for administrator rights where the folder needs them, and Explorer can undo it.
/// `pattern`: the file the new one begins as; empty for an empty one.
HRESULT new_file(HWND owner, const std::wstring& folder, const std::wstring& name, const std::wstring& pattern) {
    const auto op = operation(owner, FOF_ALLOWUNDO | FOFX_ADDUNDORECORD);
    const auto into = item_of(folder);
    if (!op || !into) {
        return E_FAIL;
    }
    HRESULT hr = op->NewItem(into.get(), FILE_ATTRIBUTE_NORMAL, name.c_str(), pattern.empty() ? nullptr : pattern.c_str(), nullptr);
    if (SUCCEEDED(hr)) {
        hr = op->PerformOperations();
    }
    return hr;
}

/// What the new file begins with, as a file of its own for as long as it is copied.
class Beginning {
public:
    explicit Beginning(const std::vector<std::uint8_t>& data) {
        wchar_t folder[MAX_PATH + 1] = {}, file[MAX_PATH] = {};
        if (GetTempPathW(static_cast<DWORD>(std::size(folder)), folder) == 0 || GetTempFileNameW(folder, L"wcn", 0, file) == 0) {
            return;
        }
        path_ = file;
        const wil::unique_hfile to(CreateFileW(file, GENERIC_WRITE, 0, nullptr, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        DWORD wrote = 0;
        good_ = to && WriteFile(to.get(), data.data(), static_cast<DWORD>(data.size()), &wrote, nullptr) && wrote == data.size();
    }
    ~Beginning() {
        if (!path_.empty()) {
            DeleteFileW(path_.c_str());
        }
    }
    Beginning(const Beginning&) = delete;
    Beginning& operator=(const Beginning&) = delete;
    [[nodiscard]] bool good() const noexcept { return good_; }
    [[nodiscard]] const std::wstring& path() const noexcept { return path_; }

private:
    std::wstring path_;
    bool good_ = false;
};

/// Windows' assistant for shortcuts: it wants an empty one, fills it, names it, and deletes it when it is cancelled.
void new_shortcut(HWND owner, const std::wstring& folder, const std::wstring& name) {
    const std::wstring path = join(folder, name);
    if (const HRESULT hr = new_file(owner, folder, name, {}); GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (FAILED(hr) && hr != COPYENGINE_E_USER_CANCELLED) {
            ui::info(owner, io_error(path, static_cast<unsigned long>(hr)).message);
        }
        return;
    }
    wchar_t system[MAX_PATH] = {};
    const UINT size = GetSystemDirectoryW(system, MAX_PATH);
    if (size == 0 || size >= MAX_PATH || reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", (std::wstring(system) + L"\\rundll32.exe").c_str(), (L"appwiz.cpl,NewLinkHere " + path).c_str(), folder.c_str(), SW_SHOWNORMAL)) <= 32) {
        DeleteFileW(path.c_str()); // the empty one just made
    }
}

} // namespace

std::optional<std::wstring> make_new(HWND owner, const std::wstring& folder, const NewKind& kind, bool ask) {
    if (folder.empty()) {
        return std::nullopt;
    }
    const auto taken = [&folder](const std::wstring& name) { return GetFileAttributesW(join(folder, name).c_str()) != INVALID_FILE_ATTRIBUTES; };
    const bool is_folder = kind.what == NewKind::What::folder;
    const std::wstring wanted = is_folder ? std::wstring(t(Text::fm_new_folder)) :
        (iequals(kind.extension, L".txt") ? std::wstring(t(Text::desk_new_text_name)) : for_a_name(tf<Text::fm_new_of>(kind.label))) + kind.extension;
    if (kind.what == NewKind::What::shortcut) {
        new_shortcut(owner, folder, free_name(wanted, taken));
        return std::nullopt;
    }
    auto name = ask ? ui::prompt(owner, is_folder ? t(Text::fm_m_new_folder) : std::wstring_view(kind.label), free_name(wanted, taken)) : std::optional(free_name(wanted, taken));
    if (!name) {
        return std::nullopt;
    }
    if (const auto problem = name_problem(*name)) {
        ui::info(owner, t(*problem));
        return std::nullopt;
    }
    if (is_folder) {
        return new_folder(owner, folder, *name) ? std::optional(join(folder, *name)) : std::nullopt;
    }
    *name = free_name(with_extension(*name, kind.extension), taken); // a file that is there is never written over
    std::optional<Beginning> beginning;
    if (kind.what == NewKind::What::data) {
        beginning.emplace(kind.data);
    }
    const HRESULT hr = beginning && !beginning->good() ? E_FAIL : new_file(owner, folder, *name, beginning ? beginning->path() : kind.pattern.native());
    if (taken(*name)) {
        return join(folder, *name);
    }
    if (FAILED(hr) && hr != COPYENGINE_E_USER_CANCELLED) {
        ui::info(owner, io_error(join(folder, *name), static_cast<unsigned long>(hr)).message);
    }
    return std::nullopt;
}

LetFinish::LetFinish() {
    if (SUCCEEDED(SHCreateThreadRef(&count_, &ours_))) {
        SHSetThreadRef(ours_);
        SHSetInstanceExplorer(ours_);
    }
}

LetFinish::~LetFinish() {
    if (ours_ == nullptr) {
        return;
    }
    SHSetThreadRef(nullptr);
    SHSetInstanceExplorer(nullptr);
    ours_->Release();
    while (InterlockedCompareExchange(&count_, 0, 0) > 0) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT);
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
}

void open_terminal(HWND owner, const std::wstring& folder) {
    const std::wstring there = L"-d \"" + folder + (folder.ends_with(L'\\') ? L"\\\"" : L"\""); // a last backslash would take the quote along
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", L"wt.exe", there.c_str(), folder.c_str(), SW_SHOWNORMAL)) <= 32) {
        ShellExecuteW(owner, L"open", L"cmd.exe", nullptr, folder.c_str(), SW_SHOWNORMAL); // no Windows Terminal on this PC
    }
}

namespace {

// the shell's menu that is open now: what programs added to it draws itself and fills its submenus through these
IContextMenu2* g_menu2 = nullptr;
IContextMenu3* g_menu3 = nullptr;

LRESULT CALLBACK menu_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MENUCHAR:
        if (LRESULT result = 0; g_menu3 != nullptr && SUCCEEDED(g_menu3->HandleMenuMsg2(msg, wp, lp, &result))) {
            return result;
        }
        break;
    case WM_INITMENUPOPUP:
    case WM_DRAWITEM:
    case WM_MEASUREITEM:
        if (LRESULT result = 0; g_menu3 != nullptr && SUCCEEDED(g_menu3->HandleMenuMsg2(msg, wp, lp, &result))) {
            return msg == WM_INITMENUPOPUP ? 0 : TRUE;
        }
        if (g_menu2 != nullptr && SUCCEEDED(g_menu2->HandleMenuMsg(msg, wp, lp))) {
            return msg == WM_INITMENUPOPUP ? 0 : TRUE;
        }
        break;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

bool show(HWND owner, IContextMenu& entries, POINT at) {
    static constexpr wchar_t kClass[] = L"WinCppShellMenu";
    static constexpr UINT kFirst = 1, kLast = 0x7FFF;
    WNDCLASSW kind{};
    kind.lpfnWndProc = menu_proc;
    kind.hInstance = GetModuleHandleW(nullptr);
    kind.lpszClassName = kClass;
    RegisterClassW(&kind); // a second time fails, and that is fine
    const wil::unique_hwnd host(CreateWindowExW(WS_EX_TOOLWINDOW, kClass, L"", WS_POPUP, at.x, at.y, 0, 0, owner, nullptr, kind.hInstance, nullptr));
    const wil::unique_hmenu menu(CreatePopupMenu());
    if (!host || !menu) {
        return false;
    }
    const UINT shift = GetKeyState(VK_SHIFT) < 0 ? CMF_EXTENDEDVERBS : 0U; // with Shift: the entries Windows hides
    if (FAILED(entries.QueryContextMenu(menu.get(), 0, kFirst, kLast, CMF_NORMAL | CMF_EXPLORE | shift))) {
        return false;
    }
    wil::com_ptr<IContextMenu2> two;
    wil::com_ptr<IContextMenu3> three;
    (void)entries.QueryInterface(IID_PPV_ARGS(&two)); // older menus have neither: their entries are plain text
    (void)entries.QueryInterface(IID_PPV_ARGS(&three));
    g_menu2 = two.get();
    g_menu3 = three.get();
    SetForegroundWindow(host.get()); // or a click beside the menu would not close it
    const UINT picked = static_cast<UINT>(TrackPopupMenu(menu.get(), TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, host.get(), nullptr));
    g_menu2 = nullptr;
    g_menu3 = nullptr;
    if (picked < kFirst) {
        return false;
    }
    CMINVOKECOMMANDINFOEX run{};
    run.cbSize = sizeof(run);
    run.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE | (shift != 0 ? CMIC_MASK_SHIFT_DOWN : 0U);
    run.hwnd = owner;
    run.lpVerb = MAKEINTRESOURCEA(picked - kFirst);
    run.lpVerbW = MAKEINTRESOURCEW(picked - kFirst);
    run.nShow = SW_SHOWNORMAL;
    run.ptInvoke = at;
    return SUCCEEDED(entries.InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&run)));
}

} // namespace

bool shell_menu(HWND owner, std::span<const std::wstring> paths, POINT at) {
    std::vector<PCIDLIST_ABSOLUTE> plain;
    const auto freed = wil::scope_exit([&plain] {
        for (const PCIDLIST_ABSOLUTE name : plain) {
            CoTaskMemFree(const_cast<PIDLIST_ABSOLUTE>(name));
        }
    });
    for (const std::wstring& path : paths) {
        PIDLIST_ABSOLUTE name = nullptr;
        if (FAILED(SHParseDisplayName(path.c_str(), nullptr, &name, 0, nullptr))) {
            return false;
        }
        plain.push_back(name);
    }
    wil::com_ptr<IShellItemArray> items;
    wil::com_ptr<IContextMenu> entries;
    if (plain.empty() || FAILED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(plain.size()), plain.data(), &items))
        || FAILED(items->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&entries)))) {
        return false;
    }
    return show(owner, *entries, at);
}

bool folder_menu(HWND owner, const std::wstring& folder, POINT at) {
    wil::unique_cotaskmem_ptr<ITEMIDLIST_ABSOLUTE> name;
    wil::com_ptr<IShellFolder> inside;
    wil::com_ptr<IContextMenu> entries;
    if (FAILED(SHParseDisplayName(folder.c_str(), nullptr, wil::out_param(name), 0, nullptr)) || FAILED(SHBindToObject(nullptr, name.get(), nullptr, IID_PPV_ARGS(&inside)))
        || FAILED(inside->CreateViewObject(owner, IID_PPV_ARGS(&entries)))) {
        return false;
    }
    return show(owner, *entries, at);
}

} // namespace wincpp::files::ops
