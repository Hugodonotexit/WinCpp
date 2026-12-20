#include <wincpp/defender.h>

#include <windows.h>
#include <oleauto.h>
#include <wbemidl.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/text.h>
#include <wincpp/utf16.h>

#include "com_scope.h"

namespace wincpp::defender {

namespace {

constexpr wchar_t kClass[] = L"MSFT_MpPreference";

wil::unique_bstr bstr(std::wstring_view text) {
    return wil::unique_bstr(SysAllocStringLen(text.data(), static_cast<UINT>(text.size())));
}

Error failed(std::wstring_view what, HRESULT hr) {
    wchar_t code[16] = {};
    swprintf_s(code, L"0x%08X", static_cast<unsigned>(hr));
    return Error{tf<Text::defender_failed>(what, std::wstring_view(code))};
}

HRESULT connect(wil::com_ptr_nothrow<IWbemServices>& services) {
    wil::com_ptr_nothrow<IWbemLocator> locator;
    HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locator));
    if (FAILED(hr)) {
        return hr;
    }
    const wil::unique_bstr space = bstr(LR"(ROOT\Microsoft\Windows\Defender)");
    if (FAILED(hr = locator->ConnectServer(space.get(), nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services))) {
        return hr;
    }
    // the provider must see who is asking: it answers administrators only
    return CoSetProxyBlanket(services.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
}

/// A string-array property of a WMI object; empty when it is not set.
std::vector<std::wstring> strings(IWbemClassObject* object, const wchar_t* name) {
    std::vector<std::wstring> out;
    wil::unique_variant value;
    if (FAILED(object->Get(name, 0, &value, nullptr, nullptr)) || value.vt != (VT_ARRAY | VT_BSTR) || value.parray == nullptr) {
        return out;
    }
    LONG low = 0, high = -1;
    if (FAILED(SafeArrayGetLBound(value.parray, 1, &low)) || FAILED(SafeArrayGetUBound(value.parray, 1, &high))) {
        return out;
    }
    for (LONG i = low; i <= high; ++i) {
        wil::unique_bstr item;
        if (SUCCEEDED(SafeArrayGetElement(value.parray, &i, &item)) && item) {
            out.emplace_back(item.get());
        }
    }
    return out;
}

const wchar_t* property(Kind kind) noexcept {
    return kind == Kind::path ? L"ExclusionPath" : L"ExclusionProcess";
}

Result<void> change(const wchar_t* method, Kind kind, std::wstring_view value) {
    const ComScope com;
    wil::com_ptr_nothrow<IWbemServices> services;
    wil::com_ptr_nothrow<IWbemClassObject> type, signature, input, output;
    const wil::unique_bstr type_name = bstr(kClass), method_name = bstr(method);
    HRESULT hr = connect(services);
    if (FAILED(hr) || FAILED(hr = services->GetObject(type_name.get(), 0, nullptr, &type, nullptr)) ||
        FAILED(hr = type->GetMethod(method, 0, &signature, nullptr)) || !signature || FAILED(hr = signature->SpawnInstance(0, &input))) {
        return failed(value, FAILED(hr) ? hr : E_UNEXPECTED);
    }
    wil::unique_variant list;
    list.parray = SafeArrayCreateVector(VT_BSTR, 0, 1);
    if (list.parray == nullptr) {
        return failed(value, E_OUTOFMEMORY);
    }
    list.vt = VT_ARRAY | VT_BSTR;
    LONG index = 0;
    const wil::unique_bstr item = bstr(value);
    wil::unique_variant result;
    if (FAILED(hr = SafeArrayPutElement(list.parray, &index, item.get())) || FAILED(hr = input->Put(property(kind), 0, &list, 0)) ||
        FAILED(hr = services->ExecMethod(type_name.get(), method_name.get(), 0, nullptr, input.get(), &output, nullptr)) || !output ||
        FAILED(hr = output->Get(L"ReturnValue", 0, &result, nullptr, nullptr))) {
        return failed(value, FAILED(hr) ? hr : E_UNEXPECTED);
    }
    if ((result.vt == VT_I4 || result.vt == VT_UI4) && result.lVal != 0) {
        return failed(value, static_cast<HRESULT>(result.lVal));
    }
    return {};
}

} // namespace

Result<Exclusions> exclusions() {
    const ComScope com;
    wil::com_ptr_nothrow<IWbemServices> services;
    wil::com_ptr_nothrow<IEnumWbemClassObject> found;
    wil::com_ptr_nothrow<IWbemClassObject> preference;
    const wil::unique_bstr type_name = bstr(kClass);
    ULONG got = 0;
    if (FAILED(connect(services)) || FAILED(services->CreateInstanceEnum(type_name.get(), WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &found)) ||
        FAILED(CoSetProxyBlanket(found.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE)) ||
        found->Next(WBEM_INFINITE, 1, &preference, &got) != WBEM_S_NO_ERROR || got != 1) {
        return Error{std::wstring(t(Text::defender_unavailable))};
    }
    Exclusions out{strings(preference.get(), L"ExclusionPath"), strings(preference.get(), L"ExclusionProcess"), true};
    // to a user who may not see them Defender answers with one line of explanation in place of the list
    for (const auto* list : {&out.paths, &out.processes}) {
        for (const std::wstring& item : *list) {
            if (item.starts_with(L"N/A:")) {
                out.visible = false;
            }
        }
    }
    if (!out.visible) {
        out.paths.clear();
        out.processes.clear();
    }
    return out;
}

Result<void> add(Kind kind, std::wstring_view value) {
    return change(L"Add", kind, value);
}

Result<void> remove(Kind kind, std::wstring_view value) {
    return change(L"Remove", kind, value);
}

bool contains(const std::vector<std::wstring>& list, std::wstring_view value) {
    for (const std::wstring& item : list) {
        if (iequals(item, value)) {
            return true;
        }
    }
    return false;
}

} // namespace wincpp::defender
