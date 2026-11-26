#include "ui/Accessibility.h"
#include <ole2.h>
#include <uiautomation.h>

namespace Wincast::UI::Accessibility {

namespace {

using PFN_ReturnRaw = LRESULT(WINAPI*)(HWND, WPARAM, LPARAM, IRawElementProviderSimple*);
using PFN_HostFromHwnd = HRESULT(WINAPI*)(HWND, IRawElementProviderSimple**);
using PFN_RaiseNotification = HRESULT(WINAPI*)(IRawElementProviderSimple*, NotificationKind, NotificationProcessing, BSTR, BSTR);
using PFN_ClientsListening = BOOL(WINAPI*)();
using PFN_Disconnect = HRESULT(WINAPI*)(IRawElementProviderSimple*);

struct Api {
    HMODULE dll = nullptr;
    PFN_ReturnRaw returnRaw = nullptr;
    PFN_HostFromHwnd hostFromHwnd = nullptr;
    PFN_RaiseNotification raiseNotification = nullptr;
    PFN_ClientsListening clientsListening = nullptr;
    PFN_Disconnect disconnect = nullptr;
};
Api g_api;

bool LoadApi() {
    if (g_api.dll) return g_api.returnRaw != nullptr;
    g_api.dll = LoadLibraryExW(L"uiautomationcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!g_api.dll) return false;
    g_api.returnRaw = reinterpret_cast<PFN_ReturnRaw>(GetProcAddress(g_api.dll, "UiaReturnRawElementProvider"));
    g_api.hostFromHwnd = reinterpret_cast<PFN_HostFromHwnd>(GetProcAddress(g_api.dll, "UiaHostProviderFromHwnd"));
    g_api.raiseNotification = reinterpret_cast<PFN_RaiseNotification>(GetProcAddress(g_api.dll, "UiaRaiseNotificationEvent"));
    g_api.clientsListening = reinterpret_cast<PFN_ClientsListening>(GetProcAddress(g_api.dll, "UiaClientsAreListening"));
    g_api.disconnect = reinterpret_cast<PFN_Disconnect>(GetProcAddress(g_api.dll, "UiaDisconnectProvider"));
    return g_api.returnRaw != nullptr;
}

class Provider final : public IRawElementProviderSimple, public IValueProvider {
public:
    Provider(HWND hwnd, std::function<std::wstring()> value) : m_hwnd(hwnd), m_value(std::move(value)) {}

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) *out = static_cast<IRawElementProviderSimple*>(this);
        else if (riid == __uuidof(IValueProvider)) *out = static_cast<IValueProvider*>(this);
        else { *out = nullptr; return E_NOINTERFACE; }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&m_ref);
        if (n == 0) delete this;
        return static_cast<ULONG>(n);
    }

    // IRawElementProviderSimple
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* ret) override {
        if (!ret) return E_POINTER;
        *ret = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID id, IUnknown** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        if (id == UIA_ValuePatternId) {
            *ret = static_cast<IValueProvider*>(this);
            AddRef();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID id, VARIANT* ret) override {
        if (!ret) return E_POINTER;
        VariantInit(ret);
        switch (id) {
            case UIA_NamePropertyId: ret->vt = VT_BSTR; ret->bstrVal = SysAllocString(L"Wincast"); break;
            case UIA_AutomationIdPropertyId: ret->vt = VT_BSTR; ret->bstrVal = SysAllocString(L"WincastSearch"); break;
            case UIA_ControlTypePropertyId: ret->vt = VT_I4; ret->lVal = UIA_EditControlTypeId; break;
            case UIA_LocalizedControlTypePropertyId: ret->vt = VT_BSTR; ret->bstrVal = SysAllocString(L"search box"); break;
            case UIA_HelpTextPropertyId:
                ret->vt = VT_BSTR;
                ret->bstrVal = SysAllocString(L"Type to search. Up and down move through the results, Enter opens, Escape closes.");
                break;
            case UIA_IsKeyboardFocusablePropertyId:
            case UIA_HasKeyboardFocusPropertyId:
            case UIA_IsEnabledPropertyId:
                ret->vt = VT_BOOL;
                ret->boolVal = VARIANT_TRUE;
                break;
            default: break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        return g_api.hostFromHwnd && IsWindow(m_hwnd) ? g_api.hostFromHwnd(m_hwnd, ret) : S_OK;
    }

    // IValueProvider: what was typed (typing itself goes through the keyboard)
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* ret) override {
        if (!ret) return E_POINTER;
        *ret = SysAllocString(m_value ? m_value().c_str() : L"");
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* ret) override {
        if (!ret) return E_POINTER;
        *ret = FALSE;
        return S_OK;
    }

private:
    LONG m_ref = 1;
    HWND m_hwnd;
    std::function<std::wstring()> m_value;
};

Provider* g_provider = nullptr;
std::wstring g_lastSaid;

} // namespace

bool OnGetObject(HWND hwnd, WPARAM wp, LPARAM lp, LRESULT& result, std::function<std::wstring()> value) {
    if (static_cast<long>(lp) != static_cast<long>(UiaRootObjectId)) return false;
    if (!LoadApi()) return false;
    if (!g_provider) g_provider = new Provider(hwnd, std::move(value));
    result = g_api.returnRaw(hwnd, wp, lp, g_provider);
    return true;
}

void Announce(const std::wstring& text) {
    if (!g_provider || !g_api.raiseNotification || text.empty() || text == g_lastSaid) return;
    if (g_api.clientsListening && !g_api.clientsListening()) return;
    g_lastSaid = text;
    BSTR said = SysAllocString(text.c_str());
    BSTR activity = SysAllocString(L"WincastSelection");
    g_api.raiseNotification(g_provider, NotificationKind_ActionCompleted, NotificationProcessing_MostRecent, said, activity);
    SysFreeString(said);
    SysFreeString(activity);
}

void Shutdown(HWND hwnd) {
    if (!g_provider) return;
    if (g_api.returnRaw) g_api.returnRaw(hwnd, 0, 0, nullptr);
    if (g_api.disconnect) g_api.disconnect(g_provider);
    g_provider->Release();
    g_provider = nullptr;
}

} // namespace Wincast::UI::Accessibility
