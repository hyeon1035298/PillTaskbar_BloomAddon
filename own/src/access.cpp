// SPDX-License-Identifier: GPL-3.0-only
#include "access.h"

#include <uiautomation.h>
#include <unknwn.h>

#include <winrt/base.h>

#include <map>

#include "pill.h"

namespace own::access {

namespace {

// UIAutomationCore.dll's functions, asked for by name so that the library stays out until it is needed.
struct Library {
    decltype(&UiaReturnRawElementProvider) give;
    decltype(&UiaHostProviderFromHwnd) host;
    decltype(&UiaRaiseAutomationEvent) event;
    decltype(&UiaRaiseStructureChangedEvent) structure;
    decltype(&UiaClientsAreListening) listening;
};
Library g_library;
bool Load() {
    static const bool loaded = [] {
        HMODULE m = LoadLibraryExW(L"UIAutomationCore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto get = [&](auto& f, const char* name) {
            f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(GetProcAddress(m, name));
            return f;
        };
        return m && get(g_library.give, "UiaReturnRawElementProvider") &&
               get(g_library.host, "UiaHostProviderFromHwnd") && get(g_library.event, "UiaRaiseAutomationEvent") &&
               get(g_library.structure, "UiaRaiseStructureChangedEvent") &&
               get(g_library.listening, "UiaClientsAreListening");
    }();
    return loaded;
}

// A provider outlives its pill for as long as a client holds it; then its window has no entry here.
std::map<HWND, Pill*> g_pills;
Pill* PillOf(HWND window) {
    auto at = g_pills.find(window);
    return at == g_pills.end() ? nullptr : at->second;
}

constexpr int kRoot = -1;

// Runs on the pill's thread (ProviderOptions_UseComThreading), so it reads the items as they are.
struct Provider : winrt::implements<Provider,
                                    IRawElementProviderSimple,
                                    IRawElementProviderFragment,
                                    IRawElementProviderFragmentRoot,
                                    IInvokeProvider> {
    Provider(HWND window, int item) : window_(window), item_(item) {}

    STDMETHODIMP get_ProviderOptions(ProviderOptions* out) override {
        *out = ProviderOptions(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    STDMETHODIMP GetPatternProvider(PATTERNID id, IUnknown** out) override {
        *out = nullptr;
        if (id == UIA_InvokePatternId && item_ != kRoot)
            return QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(out));
        return S_OK;
    }
    STDMETHODIMP GetPropertyValue(PROPERTYID id, VARIANT* out) override {
        VariantInit(out);
        const Item* item = Get();
        if (item_ != kRoot && !item) return UIA_E_ELEMENTNOTAVAILABLE;
        auto text = [&](const std::wstring& s) {
            out->vt = VT_BSTR;
            out->bstrVal = SysAllocString(s.c_str());
        };
        auto flag = [&](bool b) {
            out->vt = VT_BOOL;
            out->boolVal = b ? VARIANT_TRUE : VARIANT_FALSE;
        };
        switch (id) {
            case UIA_NamePropertyId:
                text(item ? item->name : L"Taskbar");
                break;
            case UIA_AutomationIdPropertyId:
                if (item) {
                    constexpr const wchar_t* kIds[] = {L"Start",  L"App",  L"Usage",
                                                       L"System", L"Tray", L"Clock"};  // as in Part
                    text(kIds[int(item->part)]);
                }
                break;
            case UIA_ControlTypePropertyId:
                out->vt = VT_I4;
                out->lVal = item ? UIA_ButtonControlTypeId : UIA_ToolBarControlTypeId;
                break;
            case UIA_IsKeyboardFocusablePropertyId:
                flag(item != nullptr);
                break;
            case UIA_HasKeyboardFocusPropertyId:
                flag(item && PillOf(window_)->Focused() == item_);
                break;
            case UIA_IsControlElementPropertyId:
            case UIA_IsContentElementPropertyId:
            case UIA_IsEnabledPropertyId:
                flag(true);
                break;
        }
        return S_OK;
    }
    STDMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** out) override {
        *out = nullptr;
        return item_ == kRoot ? g_library.host(window_, out) : S_OK;
    }

    STDMETHODIMP Navigate(NavigateDirection way, IRawElementProviderFragment** out) override {
        *out = nullptr;
        Pill* pill = PillOf(window_);
        if (!pill) return UIA_E_ELEMENTNOTAVAILABLE;
        const int count = int(pill->Items().size());
        int to = count;
        if (item_ == kRoot) {
            if (way == NavigateDirection_FirstChild) to = 0;
            if (way == NavigateDirection_LastChild) to = count - 1;
        } else {
            if (way == NavigateDirection_Parent) to = kRoot;
            if (way == NavigateDirection_NextSibling) to = item_ + 1;
            if (way == NavigateDirection_PreviousSibling && item_ > 0) to = item_ - 1;
        }
        if (to < count && !(to == kRoot && item_ == kRoot)) Give(to, out);
        return S_OK;
    }
    STDMETHODIMP GetRuntimeId(SAFEARRAY** out) override {
        *out = nullptr;
        if (item_ == kRoot) return S_OK;
        *out = SafeArrayCreateVector(VT_I4, 0, 2);
        LONG values[] = {UiaAppendRuntimeId, item_ + 1};
        for (LONG i = 0; i < 2; i++) SafeArrayPutElement(*out, &i, &values[i]);
        return S_OK;
    }
    STDMETHODIMP get_BoundingRectangle(UiaRect* out) override {
        *out = {};
        RECT r;
        if (!GetWindowRect(window_, &r)) return UIA_E_ELEMENTNOTAVAILABLE;
        if (const Item* i = Get())
            *out = {r.left + i->box.x, r.top + i->box.y, i->box.w, i->box.h};
        else
            *out = {double(r.left), double(r.top), double(r.right - r.left), double(r.bottom - r.top)};
        return S_OK;
    }
    STDMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
        *out = nullptr;
        return S_OK;
    }
    STDMETHODIMP SetFocus() override { return S_OK; }
    STDMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {
        Give(kRoot, out);
        return S_OK;
    }

    STDMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override {
        *out = nullptr;
        Pill* pill = PillOf(window_);
        RECT r;
        if (!pill || !GetWindowRect(window_, &r)) return S_OK;
        for (size_t i = 0; i < pill->Items().size(); i++) {
            const Box& b = pill->Items()[i].box;
            if (x >= r.left + b.x && x < r.left + b.Right() && y >= r.top + b.y && y < r.top + b.Bottom()) {
                Give(int(i), out);
                break;
            }
        }
        return S_OK;
    }
    STDMETHODIMP GetFocus(IRawElementProviderFragment** out) override {
        *out = nullptr;
        Pill* pill = PillOf(window_);
        if (pill && pill->Focused() >= 0) Give(pill->Focused(), out);
        return S_OK;
    }

    // Posted: what it starts may take long, and the client waits for this.
    STDMETHODIMP Invoke() override {
        const Item* item = Get();
        if (!item) return UIA_E_ELEMENTNOTAVAILABLE;
        const Box& b = item->box;
        PostMessageW(window_, WM_LBUTTONUP, 0, MAKELPARAM(int(b.x + b.w / 2), int(b.y + b.h / 2)));
        return S_OK;
    }

private:
    // Handed out with a reference of the receiver's own.
    template <class T>
    void Give(int item, T** out) const {
        *out = winrt::make_self<Provider>(window_, item).as<T>().detach();
    }
    const Item* Get() const {
        Pill* pill = PillOf(window_);
        return pill && item_ >= 0 && item_ < int(pill->Items().size()) ? &pill->Items()[item_] : nullptr;
    }
    HWND window_;
    int item_;
};

bool Listening() {
    return !g_pills.empty() && g_library.listening && g_library.listening();
}

}  // namespace

LRESULT Give(Pill& pill, WPARAM w, LPARAM l) {
    if (LONG(l) != UiaRootObjectId || !Load()) return 0;
    g_pills[pill.Window()] = &pill;
    auto root = winrt::make_self<Provider>(pill.Window(), kRoot);
    return g_library.give(pill.Window(), w, l, root.as<IRawElementProviderSimple>().get());
}

void Changed(HWND window) {
    if (!Listening()) return;
    auto root = winrt::make_self<Provider>(window, kRoot);
    g_library.structure(root.as<IRawElementProviderSimple>().get(), StructureChangeType_ChildrenInvalidated, nullptr,
                        0);
}

void Focused(HWND window, int item) {
    if (!Listening()) return;
    auto at = winrt::make_self<Provider>(window, item);
    g_library.event(at.as<IRawElementProviderSimple>().get(), UIA_AutomationFocusChangedEventId);
}

void Gone(HWND window) {
    g_pills.erase(window);
}

}  // namespace own::access
