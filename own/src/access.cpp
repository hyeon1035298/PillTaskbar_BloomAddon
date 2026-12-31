// SPDX-License-Identifier: GPL-3.0-only
#include "access.h"

#include <uiautomation.h>
#include <unknwn.h>

#include <winrt/base.h>

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <utility>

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
std::map<HWND, Toolbar*> g_pills;
Toolbar* PillOf(HWND window) {
    auto at = g_pills.find(window);
    return at == g_pills.end() ? nullptr : at->second;
}

constexpr int kRoot = -1;

// The page buttons are pressed, never focused.
bool Focusable(const Item& item) {
    return item.part != Part::kSign || item.index >= 0;
}

std::wstring KeyOf(const Toolbar& pill, int item) {
    const Item& at = pill.Items()[item];
    const std::wstring own = pill.Identity(item);
    return std::to_wstring(int(at.part)) + L":" + (own.empty() ? std::to_wstring(at.index) : own);
}

// Where the item with this key is now, `slot` being where it was last.
int Find(const Toolbar& pill, const std::wstring& key, int slot) {
    const int count = int(pill.Items().size());
    if (slot >= 0 && slot < count && KeyOf(pill, slot) == key) return slot;
    for (int i = 0; i < count; ++i)
        if (KeyOf(pill, i) == key) return i;
    return -1;
}

// Pressed by a client, not yet carried out. The items can change before the message arrives.
struct Pending {
    HWND window;
    std::wstring key;
    int slot;
};
std::map<WPARAM, Pending> g_pending;
WPARAM g_request = 0;

// Runs on the pill's thread (ProviderOptions_UseComThreading), so it reads the items as they are.
struct Provider : winrt::implements<Provider,
                                    IRawElementProviderSimple,
                                    IRawElementProviderFragment,
                                    IRawElementProviderFragmentRoot,
                                    IInvokeProvider> {
    Provider(HWND window, int item) : window_(window), item_(item) {
        if (Toolbar* pill = PillOf(window); pill && item >= 0 && item < int(pill->Items().size()))
            key_ = KeyOf(*pill, item);
    }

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
                if (item)
                    text(item->name);
                else if (const auto* root = PillOf(window_))
                    text(root->Name());
                else
                    return UIA_E_ELEMENTNOTAVAILABLE;
                break;
            case UIA_AutomationIdPropertyId:
                if (item) {
                    constexpr const wchar_t* kIds[] = {L"Start", L"App",    L"Usage",       L"System",   L"Tray",
                                                       L"Clock", L"Song",   L"SongKey",     L"TrayMore", L"Discord",
                                                       L"Mic",   L"Search", L"ShowDesktop", L"TaskView", L"Widgets"};
                    static_assert(ARRAYSIZE(kIds) == int(Part::kWidgets) + 1);
                    text(kIds[int(item->part)]);
                }
                break;
            case UIA_ControlTypePropertyId:
                out->vt = VT_I4;
                out->lVal = item ? UIA_ButtonControlTypeId : UIA_ToolBarControlTypeId;
                break;
            case UIA_IsKeyboardFocusablePropertyId:
                flag(item && Focusable(*item));
                break;
            case UIA_HasKeyboardFocusPropertyId:
                flag(item && PillOf(window_)->Focused() == item_);
                break;
            case UIA_IsControlElementPropertyId:
            case UIA_IsContentElementPropertyId:
                flag(true);
                break;
            case UIA_IsEnabledPropertyId:
                flag(!item || item->enabled);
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
        Toolbar* pill = PillOf(window_);
        if (!pill) return UIA_E_ELEMENTNOTAVAILABLE;
        if (item_ != kRoot && way != NavigateDirection_Parent && !Get()) return UIA_E_ELEMENTNOTAVAILABLE;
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
        // Of the item, not of its slot, so a client does not take a neighbour that moved up for it.
        const uint64_t id = std::hash<std::wstring>{}(key_);
        LONG values[] = {UiaAppendRuntimeId, LONG(id >> 32), LONG(id)};
        *out = SafeArrayCreateVector(VT_I4, 0, ARRAYSIZE(values));
        if (!*out) return E_OUTOFMEMORY;
        for (LONG i = 0; i < LONG(ARRAYSIZE(values)); i++) SafeArrayPutElement(*out, &i, &values[i]);
        return S_OK;
    }
    STDMETHODIMP get_BoundingRectangle(UiaRect* out) override {
        *out = {};
        RECT r;
        const Item* i = Get();
        if ((item_ != kRoot && !i) || !GetWindowRect(window_, &r)) return UIA_E_ELEMENTNOTAVAILABLE;
        if (i) {
            const POINT from = PillOf(window_)->Source();
            const double x = r.left + i->box.x - from.x, y = r.top + i->box.y - from.y;
            const double left = std::max(x, double(r.left)), top = std::max(y, double(r.top));
            const double right = std::min(x + i->box.w, double(r.right)),
                         bottom = std::min(y + i->box.h, double(r.bottom));
            if (right > left && bottom > top) *out = {left, top, right - left, bottom - top};
        } else
            *out = {double(r.left), double(r.top), double(r.right - r.left), double(r.bottom - r.top)};
        return S_OK;
    }
    STDMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
        *out = nullptr;
        return S_OK;
    }
    STDMETHODIMP SetFocus() override {
        const Item* item = Get();
        if (item_ != kRoot && !item) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!item || !Focusable(*item)) return UIA_E_INVALIDOPERATION;
        return PillOf(window_)->Focus(item_) ? S_OK : UIA_E_INVALIDOPERATION;
    }
    STDMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {
        Give(kRoot, out);
        return S_OK;
    }

    STDMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override {
        *out = nullptr;
        Toolbar* pill = PillOf(window_);
        RECT r;
        if (!pill || !GetWindowRect(window_, &r) || x < r.left || y < r.top || x >= r.right || y >= r.bottom)
            return S_OK;
        const POINT from = pill->Source();
        x += from.x;
        y += from.y;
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
        Toolbar* pill = PillOf(window_);
        if (pill && pill->Focused() >= 0) Give(pill->Focused(), out);
        return S_OK;
    }

    // Posted: what it starts may take long, and the client waits for this.
    STDMETHODIMP Invoke() override {
        const Item* item = Get();
        if (!item) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!item->enabled) return UIA_E_ELEMENTNOTENABLED;
        const WPARAM request = ++g_request;
        g_pending[request] = {window_, key_, item_};
        if (PostMessageW(window_, kRequest, request, 0)) return S_OK;
        const DWORD error = GetLastError();
        g_pending.erase(request);
        return HRESULT_FROM_WIN32(error);
    }

private:
    // Handed out with a reference of the receiver's own.
    template <class T>
    void Give(int item, T** out) const {
        *out = winrt::make_self<Provider>(window_, item).as<T>().detach();
    }
    // Follows its item to the slot it is in now; none while it is off the current page or gone.
    const Item* Get() const {
        Toolbar* pill = PillOf(window_);
        if (!pill || key_.empty()) return nullptr;
        const int at = Find(*pill, key_, item_);
        if (at < 0) return nullptr;
        item_ = at;
        return &pill->Items()[at];
    }
    HWND window_;
    mutable int item_;
    std::wstring key_;  // empty for the toolbar itself
};

bool Listening() {
    return !g_pills.empty() && g_library.listening && g_library.listening();
}

}  // namespace

LRESULT Give(Toolbar& pill, WPARAM w, LPARAM l) {
    if (LONG(l) != UiaRootObjectId || !Load()) return 0;
    g_pills[pill.Window()] = &pill;
    auto root = winrt::make_self<Provider>(pill.Window(), kRoot);
    return g_library.give(pill.Window(), w, l, root.as<IRawElementProviderSimple>().get());
}

void Came(Toolbar& pill) {
    g_pills[pill.Window()] = &pill;
}

void Act(Toolbar& pill, WPARAM request) {
    const auto at = g_pending.find(request);
    if (at == g_pending.end() || at->second.window != pill.Window()) return;
    const Pending press = std::move(at->second);
    g_pending.erase(at);
    if (const int item = Find(pill, press.key, press.slot); item >= 0 && pill.Items()[item].enabled) pill.Invoke(item);
}

void Changed(HWND window) {
    if (!Listening()) return;
    auto root = winrt::make_self<Provider>(window, kRoot);
    g_library.structure(root.as<IRawElementProviderSimple>().get(), StructureChangeType_ChildrenInvalidated, nullptr,
                        0);
}

void Focused(HWND window, int item) {
    if (!Listening() || !PillOf(window)) return;
    auto at = winrt::make_self<Provider>(window, item);
    g_library.event(at.as<IRawElementProviderSimple>().get(), UIA_AutomationFocusChangedEventId);
}

void Gone(HWND window) {
    g_pills.erase(window);
    std::erase_if(g_pending, [&](const auto& press) { return press.second.window == window; });
}

}  // namespace own::access
