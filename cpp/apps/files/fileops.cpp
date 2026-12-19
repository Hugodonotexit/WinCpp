#include "fileops.h"

#include <vector>

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <wil/com.h>
#include <wil/resource.h>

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

bool to_clipboard(std::span<const std::wstring> paths, bool cut) {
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
    if (ids.empty()) {
        return false;
    }
    wil::com_ptr<IShellItemArray> items;
    wil::com_ptr<IDataObject> data;
    if (FAILED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(ids.size()), ids.data(), &items)) || FAILED(items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)))) {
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

bool paste(HWND owner, const std::wstring& folder) {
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
    // a copy into the folder it came from gets "name - Copy" instead of a question
    const auto op = operation(owner, FOF_ALLOWUNDO | FOFX_ADDUNDORECORD | FOF_RENAMEONCOLLISION);
    const auto into = item_of(folder);
    if (!op || !into) {
        return false;
    }
    const HRESULT queued = move ? op->MoveItems(data.get(), into.get()) : op->CopyItems(data.get(), into.get());
    if (FAILED(queued) || !perform(*op)) {
        return false;
    }
    if (move) {
        OleSetClipboard(nullptr); // cut files are pasted once
    }
    return true;
}

void properties(HWND owner, const std::wstring& path) {
    SHObjectProperties(owner, SHOP_FILEPATH, path.c_str(), nullptr);
}

} // namespace wincpp::files::ops
