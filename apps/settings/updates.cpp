#include "updates.h"

#include <algorithm>
#include <cwchar>

#include <windows.h>

#include <wuapi.h>

#include <wil/com.h>
#include <wil/resource.h>

namespace wincpp::settings {

namespace {

std::wstring code_text(HRESULT code) {
    wchar_t text[16] = {};
    swprintf_s(text, L"0x%08X", static_cast<unsigned>(code));
    return text;
}

struct Session {
    wil::unique_couninitialize_call com{false};
    wil::com_ptr_nothrow<IUpdateSession> session;
    HRESULT code = E_FAIL;

    Session() {
        if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
            com = wil::unique_couninitialize_call(true);
        }
        code = CoCreateInstance(CLSID_UpdateSession, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&session));
    }
};

HRESULT search(IUpdateSession* session, wil::com_ptr_nothrow<IUpdateCollection>& updates) {
    wil::com_ptr_nothrow<IUpdateSearcher> searcher;
    wil::com_ptr_nothrow<ISearchResult> result;
    const wil::unique_bstr criteria(SysAllocString(L"IsInstalled=0 and IsHidden=0")); // no Type filter: drivers and firmware too
    RETURN_IF_FAILED(session->CreateUpdateSearcher(&searcher));
    RETURN_IF_FAILED(searcher->Search(criteria.get(), &result));
    return result->get_Updates(&updates);
}

/// Nothing when the update does not say who it is.
bool describe(IUpdate* update, Update& out) {
    wil::com_ptr_nothrow<IUpdateIdentity> identity;
    wil::unique_bstr id, title;
    if (FAILED(update->get_Identity(&identity)) || !identity || FAILED(identity->get_UpdateID(&id)) || !id || FAILED(update->get_Title(&title))) {
        return false;
    }
    out.id = id.get();
    out.title = title ? title.get() : L"";
    // optional: Windows would not install it by itself. It is not selected automatically (driver offers, previews)
    // or is offered only to someone who browses for it.
    VARIANT_BOOL automatic = VARIANT_TRUE, browse_only = VARIANT_FALSE;
    const bool auto_known = SUCCEEDED(update->get_AutoSelectOnWebSites(&automatic));
    if (const auto newer = wil::com_ptr_nothrow<IUpdate>(update).try_query<IUpdate3>()) {
        (void)newer->get_BrowseOnly(&browse_only);
    }
    out.optional = browse_only != VARIANT_FALSE || (auto_known && automatic == VARIANT_FALSE);
    UpdateType type = utSoftware;
    out.driver = SUCCEEDED(update->get_Type(&type)) && type == utDriver;
    return true;
}

HRESULT install(IUpdateSession* session, bool picked, const std::vector<std::wstring>& picks, InstallRun& run) {
    wil::com_ptr_nothrow<IUpdateCollection> all, chosen;
    RETURN_IF_FAILED(search(session, all));
    RETURN_IF_FAILED(CoCreateInstance(CLSID_UpdateCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&chosen)));
    LONG count = 0;
    RETURN_IF_FAILED(all->get_Count(&count));
    for (LONG i = 0; i < count; ++i) {
        wil::com_ptr_nothrow<IUpdate> update;
        Update found;
        if (FAILED(all->get_Item(i, &update)) || !update || !describe(update.get(), found) || !wanted(found, picked, picks)) {
            continue;
        }
        VARIANT_BOOL accepted = VARIANT_FALSE;
        RETURN_IF_FAILED(update->get_EulaAccepted(&accepted));
        if (accepted == VARIANT_FALSE) {
            RETURN_IF_FAILED(update->AcceptEula());
        }
        LONG index = 0;
        RETURN_IF_FAILED(chosen->Add(update.get(), &index));
        run.ids.push_back(found.id);
    }
    if (run.ids.empty()) {
        run.outcome = Installed::nothing_to_do;
        return S_OK;
    }
    wil::com_ptr_nothrow<IUpdateDownloader> downloader;
    wil::com_ptr_nothrow<IDownloadResult> downloaded;
    RETURN_IF_FAILED(session->CreateUpdateDownloader(&downloader));
    RETURN_IF_FAILED(downloader->put_Updates(chosen.get()));
    RETURN_IF_FAILED(downloader->Download(&downloaded));
    wil::com_ptr_nothrow<IUpdateInstaller> installer;
    wil::com_ptr_nothrow<IInstallationResult> installed;
    RETURN_IF_FAILED(session->CreateUpdateInstaller(&installer));
    RETURN_IF_FAILED(installer->put_Updates(chosen.get()));
    RETURN_IF_FAILED(installer->Install(&installed));
    VARIANT_BOOL restart = VARIANT_FALSE;
    RETURN_IF_FAILED(installed->get_RebootRequired(&restart));
    run.outcome = restart != VARIANT_FALSE ? Installed::restart_needed : Installed::done;
    return S_OK;
}

} // namespace

UpdateCheck check_updates() {
    UpdateCheck out;
    const Session session;
    wil::com_ptr_nothrow<IUpdateCollection> updates;
    const HRESULT code = session.session ? search(session.session.get(), updates) : session.code;
    if (FAILED(code) || !updates) {
        out.denied = code == E_ACCESSDENIED;
        out.error = code_text(code);
        return out;
    }
    LONG count = 0;
    (void)updates->get_Count(&count);
    for (LONG i = 0; i < count; ++i) {
        wil::com_ptr_nothrow<IUpdate> update;
        Update found;
        if (SUCCEEDED(updates->get_Item(i, &update)) && update && describe(update.get(), found)) {
            out.found.push_back(std::move(found));
        }
    }
    out.ok = true;
    return out;
}

InstallRun install_updates(bool picked, const std::vector<std::wstring>& picks) {
    InstallRun run;
    const Session session;
    const HRESULT code = session.session ? install(session.session.get(), picked, picks, run) : session.code;
    if (FAILED(code)) {
        run.outcome = Installed::failed;
        run.denied = code == E_ACCESSDENIED;
        run.error = code_text(code);
        run.ids.clear();
    }
    return run;
}

std::vector<PastUpdate> past_updates(long most) {
    std::vector<PastUpdate> out;
    const Session session;
    wil::com_ptr_nothrow<IUpdateSearcher> searcher;
    wil::com_ptr_nothrow<IUpdateHistoryEntryCollection> entries;
    LONG count = 0;
    if (!session.session || FAILED(session.session->CreateUpdateSearcher(&searcher)) || FAILED(searcher->GetTotalHistoryCount(&count)) || count <= 0 ||
        FAILED(searcher->QueryHistory(0, std::min(count, static_cast<LONG>(most)), &entries)) || FAILED(entries->get_Count(&count))) {
        return out;
    }
    for (LONG i = 0; i < count; ++i) {
        wil::com_ptr_nothrow<IUpdateHistoryEntry> entry;
        wil::unique_bstr title;
        DATE when = 0;
        OperationResultCode result = orcNotStarted;
        SYSTEMTIME utc = {}, local = {};
        wchar_t date[64] = {};
        if (FAILED(entries->get_Item(i, &entry)) || !entry || FAILED(entry->get_Title(&title)) || !title || title.get()[0] == L'\0') {
            continue;
        }
        (void)entry->get_ResultCode(&result);
        if (SUCCEEDED(entry->get_Date(&when)) && VariantTimeToSystemTime(when, &utc) && SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) {
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
        }
        out.push_back({title.get(), date, result == orcSucceeded || result == orcSucceededWithErrors});
    }
    return out;
}

} // namespace wincpp::settings
