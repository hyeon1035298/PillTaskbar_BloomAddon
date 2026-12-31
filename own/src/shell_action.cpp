// SPDX-License-Identifier: GPL-3.0-only
#include "launcher.h"

#include <shldisp.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <memory>
#include <optional>

#include "edit_link.h"
#include "guard.h"
#include "names.h"
#include "process.h"
#include "settings.h"
#include "shell_taskbar.h"
#include "shell_signs.h"
#include "status_cell.h"
#include "system.h"
#include "windows_bar.h"

namespace own::launcher {
namespace {

using Microsoft::WRL::ComPtr;
constexpr DWORD kAnswerMs = 500, kSignReadMs = 250;

bool Refused(HRESULT hr) {
    return hr == E_NOTIMPL || hr == HRESULT(UIA_E_NOTSUPPORTED) || hr == HRESULT(UIA_E_ELEMENTNOTAVAILABLE) ||
           hr == HRESULT(UIA_E_ELEMENTNOTENABLED) || hr == HRESULT(UIA_E_INVALIDOPERATION);
}

DWORD Owner(HWND window) {
    DWORD pid = 0;
    return window && GetWindowThreadProcessId(window, &pid) ? pid : 0;
}

bool IsSign(Action action) {
    return action == Action::kSystem || action == Action::kSystemMenu || action == Action::kClockMenu;
}

bool IsButton(Action action) {
    return action == Action::kCheckSearch || action == Action::kSearch || action == Action::kTaskView ||
           action == Action::kWidgets;
}

shell_signs::Role Purpose(system_signs::Kind kind) {
    using Kind = system_signs::Kind;
    using Role = shell_signs::Role;
    switch (kind) {
        case Kind::kMicrophone:
            return Role::kMic;
        case Kind::kLocation:
            return Role::kLocation;
        case Kind::kStudio:
            return Role::kStudio;
        case Kind::kRecall:
            return Role::kRecall;
        case Kind::kCopilot:
            return Role::kCopilot;
        case Kind::kLanguage:
            return Role::kLanguage;
        case Kind::kMode:
            return Role::kMode;
        case Kind::kBell:
            return Role::kClock;
        case Kind::kVolume:
        case Kind::kNetwork:
        case Kind::kBattery:
            return Role::kQuick;
    }
    return Role::kUnknown;
}

shell_signs::Detail PartOf(Action action, system_signs::Kind kind) {
    using shell_signs::Detail;
    using system_signs::Kind;
    if (action == Action::kClockMenu) return Detail::kClock;
    switch (kind) {
        case Kind::kNetwork:
            return Detail::kNetwork;
        case Kind::kVolume:
            return Detail::kVolume;
        case Kind::kBattery:
            return Detail::kBattery;
        case Kind::kBell:
            return Detail::kBell;
        default:
            return Detail::kNone;
    }
}

void Alternative(Action action, UINT_PTR ticket) {
    if (!IsSign(action)) return;
    if (action == Action::kClockMenu) return Open(L"ms-settings:dateandtime");
    const auto kind = system_signs::Kind(ticket);
    const auto page = action == Action::kSystem ? system_signs::Opens(kind) : system_signs::Settings(kind);
    if (page && *page) Open(page);
}

struct Request {
    Action action;
    HWND bar, source;
    DWORD explorer;
    UINT_PTR ticket;
    ULONGLONG until, expires;
    std::shared_ptr<SignPress> press;
    HMONITOR monitor;

    bool Source() const {
        return (!press || press->Active()) && Owner(source) == GetCurrentProcessId() && IsWindowVisible(source);
    }
    bool Allowed(ULONGLONG deadline) const {
        if (GetTickCount64() >= deadline) return false;
        if (IsButton(action) && (!press || !press->buttons || !press->Active() || guard::Stopping() || !monitor ||
                                 GetPropW(source, edit::kMonitor) != monitor))
            return false;
        if (action == Action::kCheckSearch ? Owner(source) != GetCurrentProcessId() : !Source()) return false;
        return explorer && Owner(bar) == explorer && Owner(GetShellWindow()) == explorer && windows_bar::Is(bar);
    }
    bool Current() const { return Allowed(until); }
};

constexpr auto kSearchBox = L"Taskbar.SearchBoxButton", kSearchList = L"Taskbar.SearchBoxLaunchListButton";
constexpr auto kSearchId = L"SearchButton", kViewId = L"TaskViewButton", kWidgetsId = L"WidgetsButton";

// A localized name (or an application button carrying that name) never identifies a shell action.
std::optional<Action> Role(std::wstring_view id, std::wstring_view cls) {
    if (cls == kSearchBox || cls == kSearchList) {
        if (id.empty() || id == kSearchId) return Action::kSearch;
        return {};
    }
    const bool button = cls == L"Button" || cls == L"ToggleButton";
    if (button || cls == L"Taskbar.ExperienceToggleButton") {
        if (id == kSearchId) return Action::kSearch;
        if (id == kViewId) return Action::kTaskView;
    }
    if (id == kWidgetsId && (button || cls == L"Taskbar.AugmentedEntryPointButton")) return Action::kWidgets;
    return {};
}

std::optional<Action> Identify(IUIAutomationElement* item, DWORD explorer) {
    int pid = 0;
    CONTROLTYPEID type = 0;
    if (FAILED(item->get_CurrentProcessId(&pid)) || DWORD(pid) != explorer ||
        FAILED(item->get_CurrentControlType(&type)) || type != UIA_ButtonControlTypeId)
        return {};
    BSTR id = nullptr, cls = nullptr;
    std::optional<Action> found;
    if (SUCCEEDED(item->get_CurrentAutomationId(&id)) && SUCCEEDED(item->get_CurrentClassName(&cls)) && cls)
        found = Role({id ? id : L"", SysStringLen(id)}, {cls, SysStringLen(cls)});
    SysFreeString(id);
    SysFreeString(cls);
    return found;
}

struct Button {
    Action action;
    shell_signs::Element item;
    HWND tree = nullptr;
    bool duplicate = false;
};

bool ReadButtons(IUIAutomation* uia, const Request& r, Button (&buttons)[3]) {
    using namespace shell_signs;
    const auto& settings = r.press->buttons->settings;
    Condition filter;
    auto include = [&](PROPERTYID property, PCWSTR value) {
        auto test = Match(uia, property, value);
        if (!test) return false;
        if (!filter) {
            filter = std::move(test);
            return true;
        }
        Condition either;
        if (FAILED(uia->CreateOrCondition(filter.Get(), test.Get(), &either)) || !either) return false;
        filter = std::move(either);
        return true;
    };
    const auto wanted = [&](Action a) { return r.action == Action::kCheckSearch || r.action == a; };
    if (settings.search && wanted(Action::kSearch) &&
        (!include(UIA_AutomationIdPropertyId, kSearchId) || !include(UIA_ClassNamePropertyId, kSearchBox) ||
         !include(UIA_ClassNamePropertyId, kSearchList)))
        return false;
    if (settings.taskView && wanted(Action::kTaskView) && !include(UIA_AutomationIdPropertyId, kViewId)) return false;
    if (settings.widgets && wanted(Action::kWidgets) && !include(UIA_AutomationIdPropertyId, kWidgetsId)) return false;
    filter = WithOwner(uia, r.explorer, filter);
    if (!filter) return false;
    auto trees = shell_tree::Trees(r.bar);
    trees.push_back(r.bar);
    for (HWND tree : trees) {
        if (!r.Current()) return false;
        if (shell_signs::Owner(tree) != r.explorer) continue;
        Element root;
        int pid = 0;
        if (FAILED(uia->ElementFromHandle(tree, &root)) || !root || FAILED(root->get_CurrentProcessId(&pid)) ||
            DWORD(pid) != r.explorer)
            continue;
        ComPtr<IUIAutomationElementArray> items;
        int count = 0;
        if (!r.Current() || FAILED(root->FindAll(TreeScope_Descendants, filter.Get(), &items)) || !items ||
            FAILED(items->get_Length(&count)) || count < 0 || count > 32)
            return false;
        for (int i = 0; i < count; ++i) {
            Element item;
            if (!r.Current() || FAILED(items->GetElement(i, &item)) || !item) return false;
            const auto role = Identify(item.Get(), r.explorer);
            for (auto& b : buttons) {
                if (role != b.action) continue;
                if (!b.item) {
                    b.item = item;
                    b.tree = tree;
                } else {
                    // A ContentBridge can also be visible below the top-level taskbar.
                    BOOL same = FALSE;
                    if (tree == b.tree || FAILED(uia->CompareElements(item.Get(), b.item.Get(), &same)) || !same)
                        b.duplicate = true;
                }
            }
        }
    }
    return r.Current();
}

bool ShellButtons(IUIAutomation* uia, const Request& r) {
    const bool probe = r.action == Action::kCheckSearch;
    auto& seen = *r.press->buttons;
    if ((r.action == Action::kSearch && !seen.search) || (r.action == Action::kTaskView && seen.taskView.empty()) ||
        (r.action == Action::kWidgets && seen.widgets.empty()))
        return false;
    shell_slots::Buttons result{seen.settings, r.bar, r.explorer};
    auto valid = [&] {
        return r.Current() && result.Here(r.monitor) &&
               shell_slots::Settings::Read(!seen.settings.search) == seen.settings && r.Current();
    };
    if ((!probe && (seen.bar != r.bar || seen.explorer != r.explorer)) || !bloom::shell_taskbar::Explorer(r.explorer) ||
        !valid())
        return false;
    Button buttons[] = {{Action::kSearch}, {Action::kTaskView}, {Action::kWidgets}};
    if (!ReadButtons(uia, r, buttons)) return false;
    for (const auto& b : buttons) {
        if (!b.item || b.duplicate || (!probe && r.action != b.action)) continue;
        if ((b.action == Action::kSearch && !seen.settings.search) ||
            (b.action == Action::kTaskView && !seen.settings.taskView) ||
            (b.action == Action::kWidgets && !seen.settings.widgets))
            continue;
        if (!r.Current()) return false;
        ComPtr<IUIAutomationInvokePattern> invoke;
        ComPtr<IUIAutomationTogglePattern> toggle;
        const auto hr = b.item->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke));
        if (FAILED(hr) && hr != HRESULT(UIA_E_NOTSUPPORTED) && hr != E_NOINTERFACE) continue;
        if (!r.Current()) return false;
        if (!invoke && (FAILED(b.item->GetCurrentPatternAs(UIA_TogglePatternId, IID_PPV_ARGS(&toggle))) || !toggle))
            continue;
        BOOL enabled = FALSE, offscreen = TRUE;
        RECT bounds{}, bar{}, inside{};
        if (FAILED(b.item->get_CurrentIsEnabled(&enabled)) || !enabled ||
            FAILED(b.item->get_CurrentIsOffscreen(&offscreen)) || offscreen ||
            FAILED(b.item->get_CurrentBoundingRectangle(&bounds)) || !GetWindowRect(r.bar, &bar) ||
            !IntersectRect(&inside, &bounds, &bar) || !r.Current() || Identify(b.item.Get(), r.explorer) != b.action ||
            Owner(b.tree) != r.explorer || (b.tree != r.bar && !IsChild(r.bar, b.tree)))
            continue;
        if (!probe) {
            if (!valid()) return false;
            AllowSetForegroundWindow(r.explorer);
            if (!r.Current()) return false;
            return SUCCEEDED(invoke ? invoke->Invoke() : toggle->Toggle());
        }
        if (b.action == Action::kSearch) {
            result.search = true;
        } else {
            BSTR name = nullptr;
            if (SUCCEEDED(b.item->get_CurrentName(&name)) && name && SysStringLen(name) <= 256) {
                std::wstring_view text{name, SysStringLen(name)};
                if (text.find_first_not_of(L" \t\r\n") != text.npos && text.find(L'\0') == text.npos)
                    (b.action == Action::kTaskView ? result.taskView : result.widgets) = text;
            }
            SysFreeString(name);
        }
    }
    if (!probe || !valid()) return false;
    seen = std::move(result);
    return true;
}

ComPtr<IUIAutomationElement> Target(IUIAutomation* automation, const Request& r) {
    ComPtr<IUIAutomationElement> root;
    if (IsSign(r.action)) {
        const auto role = Purpose(system_signs::Kind(r.ticket));
        if (role == shell_signs::Role::kUnknown) return {};
        const auto row = shell_signs::Read(automation, r.bar, r.explorer, r.until);
        const auto part = PartOf(r.action, system_signs::Kind(r.ticket));
        if (r.action == Action::kSystem || part == shell_signs::Detail::kNone) {
            // A shared button can open the panel for several signs. Its menu is not shared.
            auto target = row.Find(role, part);
            return target ? target : row.FindPart(part);
        }
        auto target = row.FindPart(part);
        if (target || r.action != Action::kClockMenu || !r.Current()) return target;
        // Secondary bars can omit the clock. Only try the real primary clock in that case,
        // never when there are two possible local targets or after a call to ShowContextMenu.
        for (const auto& b : row.buttons)
            if (b.icon.role == shell_signs::Role::kClock) return {};
        HWND primary = shell_signs::Primary(r.explorer);
        if (!primary || primary == r.bar) return {};
        return shell_signs::Read(automation, primary, r.explorer, r.until).FindPart(part);
    }
    if (r.action == Action::kBarMenu) {
        automation->ElementFromHandle(r.bar, &root);
        return root;
    }
    VARIANT id{};
    id.vt = VT_BSTR;
    id.bstrVal = SysAllocString(L"StartButton");
    if (!id.bstrVal) return {};
    ComPtr<IUIAutomationCondition> match;
    const auto result = automation->CreatePropertyCondition(UIA_AutomationIdPropertyId, id, &match);
    VariantClear(&id);
    if (FAILED(result) || !match) return {};
    auto trees = shell_tree::Trees(r.bar);
    trees.push_back(r.bar);
    for (HWND tree : trees) {
        if (!r.Current() || Owner(tree) != r.explorer) continue;
        if (FAILED(automation->ElementFromHandle(tree, &root)) || !root) continue;
        ComPtr<IUIAutomationElement> item;
        if (SUCCEEDED(root->FindFirst(TreeScope_Descendants, match.Get(), &item)) && item) return item;
    }
    return {};
}

enum class DesktopResult { kUnavailable, kStopped, kInvoked };

bool DesktopCurrent(const Request& r) {
    return r.monitor && GetPropW(r.source, edit::kMonitor) == r.monitor && !guard::Stopping() &&
           settings::DesktopCorner() && r.Current();
}

DesktopResult DesktopButton(const Request& r) {
    // Show Desktop is global. Use the primary Explorer tray, not the first window of its class.
    const HWND primary = shell_signs::Primary(r.explorer);
    if (!primary || !windows_bar::Is(primary)) return DesktopResult::kStopped;
    ComPtr<IUIAutomation2> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation))) ||
        !automation || FAILED(automation->put_ConnectionTimeout(kAnswerMs)) ||
        FAILED(automation->put_TransactionTimeout(kAnswerMs)))
        return DesktopResult::kUnavailable;

    shell_signs::Query query;
    const auto cls = shell_signs::Match(automation.Get(), UIA_ClassNamePropertyId, L"SystemTray.ShowDesktopButton");
    shell_signs::Condition match;
    shell_signs::Element root;
    ComPtr<IUIAutomationElementArray> items;
    int count = 0;
    // The tray query restricts this class to SystemTrayIcon elements owned by Explorer.
    int pid = 0;
    if (!cls || !query.Prepare(automation.Get(), r.explorer) ||
        FAILED(automation->CreateAndCondition(query.buttons.Get(), cls.Get(), &match)) || !match || !r.Current() ||
        FAILED(automation->ElementFromHandleBuildCache(primary, query.controls.Get(), &root)) || !root ||
        FAILED(root->get_CachedProcessId(&pid)) || DWORD(pid) != r.explorer || !r.Current() ||
        FAILED(root->FindAllBuildCache(TreeScope_Descendants, match.Get(), query.controls.Get(), &items)) || !items ||
        FAILED(items->get_Length(&count)))
        return DesktopResult::kStopped;
    if (!count) return DesktopResult::kUnavailable;
    if (count != 1) return DesktopResult::kStopped;
    const auto item = query.Get(items.Get(), 0, r.explorer);
    BOOL enabled = FALSE;
    if (!item || FAILED(item->get_CurrentProcessId(&pid)) || DWORD(pid) != r.explorer ||
        FAILED(item->get_CurrentIsEnabled(&enabled)) || !enabled || !r.Current())
        return DesktopResult::kStopped;
    ComPtr<IUIAutomationInvokePattern> invoke;
    const HRESULT hr = item->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke));
    if (FAILED(hr) && hr != HRESULT(UIA_E_NOTSUPPORTED) && hr != E_NOINTERFACE) return DesktopResult::kStopped;
    if (FAILED(hr) || !invoke) return DesktopResult::kUnavailable;
    if (!DesktopCurrent(r) || Owner(primary) != r.explorer || !windows_bar::Is(primary)) return DesktopResult::kStopped;
    // Even an error or a timeout can follow a completed toggle. Never issue a second one.
    return SUCCEEDED(invoke->Invoke()) ? DesktopResult::kInvoked : DesktopResult::kStopped;
}

bool ShowDesktop(const Request& r) {
    if (!r.Current() || !bloom::shell_taskbar::Explorer(r.explorer) || !DesktopCurrent(r)) return false;
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        const auto result = DesktopButton(r);
        CoUninitialize();
        if (result != DesktopResult::kUnavailable) return result == DesktopResult::kInvoked;
    }
    // Older shells may not expose the button. Keep the Shell object in its own STA.
    if (!r.Current() || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return false;
    ComPtr<IShellDispatch4> shell;
    const auto hr = CoCreateInstance(__uuidof(::Shell), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell));
    const DWORD first = Owner(FindWindowExW(nullptr, nullptr, kTrayClass, nullptr));
    const bool ok = SUCCEEDED(hr) && shell && (first == r.explorer || first == GetCurrentProcessId()) &&
                    DesktopCurrent(r) && SUCCEEDED(shell->ToggleDesktop());
    shell.Reset();
    CoUninitialize();
    return ok;
}

// Use only the pattern advertised by Explorer for the selected button. In particular, a missing
// context menu is not a reason to send keyboard input or a right click elsewhere.
bool Perform(const Request& r, bool& issued) {
    if (!r.Current()) return false;
    ComPtr<IUIAutomation2> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation))) ||
        !automation)
        return false;
    const auto timeout = IsSign(r.action) ? kSignReadMs : kAnswerMs;
    const auto connection = automation->put_ConnectionTimeout(timeout);
    const auto transaction = automation->put_TransactionTimeout(timeout);
    if (IsButton(r.action)) return SUCCEEDED(connection) && SUCCEEDED(transaction) && ShellButtons(automation.Get(), r);
    auto item = Target(automation.Get(), r);
    int process = 0;
    BOOL enabled = FALSE;
    if (!item || FAILED(item->get_CurrentProcessId(&process)) || DWORD(process) != r.explorer ||
        FAILED(item->get_CurrentIsEnabled(&enabled)) || !enabled)
        return false;
    if (r.action == Action::kStartMenu || r.action == Action::kBarMenu || r.action == Action::kSystemMenu ||
        r.action == Action::kClockMenu) {
        ComPtr<IUIAutomationElement3> context;
        if (FAILED(item.As(&context)) || !context || !r.Current()) return false;
        const HRESULT hr = context->ShowContextMenu();
        issued = !Refused(hr);
        return SUCCEEDED(hr);
    }
    ComPtr<IUIAutomationInvokePattern> invoke;
    if (SUCCEEDED(item->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) && invoke) {
        if (!r.Current()) return false;
        const HRESULT hr = invoke->Invoke();
        issued = !Refused(hr);
        return SUCCEEDED(hr);
    }
    return false;
}

DWORD WINAPI RunRequest(void* argument) {
    std::unique_ptr<Request> request(static_cast<Request*>(argument));
    const auto& press = request->press;
    // The other process can take up to 200 ms to answer. The UI thread must stay free to
    // paint, cancel on a monitor change, and service accessibility while it answers.
    const bool taken = IsSign(request->action) && press && !IsRectEmpty(&press->cells) && request->Source() &&
                       status_cell::Open(press->cells, press->pressed);
    bool ok = taken;
    if (!taken && request->action == Action::kDesktop) {
        ok = ShowDesktop(*request);
    } else if (!taken && SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        bool issued = false;
        ok = Perform(*request, issued);
        // The read budget may have expired. A known refusal can still open the right page,
        // but an indeterminate Invoke/ShowContextMenu timeout must never toggle it twice.
        if (!ok && !issued && IsSign(request->action) &&
            (request->bar ? request->Allowed(request->expires) : request->Source()))
            Alternative(request->action, request->ticket);
        CoUninitialize();
    }
    if (press) press->pending = false;
    if (request->action == Action::kCheckSearch && Owner(request->source) == GetCurrentProcessId())
        PostMessageW(request->source, kSearchReady, request->ticket, ok);
    return 0;
}

}  // namespace

void Shell(Action action, HMONITOR monitor, HWND source, UINT_PTR ticket, std::shared_ptr<SignPress> press) {
    const DWORD explorer = Owner(GetShellWindow());
    const bool desktop = DesktopName() == kDesktop;
    HWND bar = nullptr;
    if (explorer && explorer != GetCurrentProcessId() && desktop) {
        for (const auto& p : windows_bar::Positions()) {
            if (p.monitor == monitor && Owner(p.bar) == explorer) {
                bar = p.bar;
                break;
            }
        }
        if (IsSign(action) && (!bar || system_signs::Kind(ticket) != system_signs::Kind::kBell))
            bar = shell_signs::Primary(explorer);
    }
    if (bar || (desktop && press && IsSign(action))) {
        if (bar && !IsButton(action)) AllowSetForegroundWindow(explorer);
        const auto now = GetTickCount64();
        auto request = new Request{action,
                                   bar,
                                   source,
                                   explorer,
                                   ticket,
                                   now + (IsSign(action) ? kAnswerMs : 2 * kAnswerMs),
                                   press ? press->until : now + 2000,
                                   press,
                                   monitor};
        if (HANDLE thread = CreateThread(nullptr, 0, RunRequest, request, 0, nullptr)) {
            CloseHandle(thread);
            return;
        }
        delete request;
    }
    if (press) press->pending = false;
    if (action == Action::kCheckSearch) PostMessageW(source, kSearchReady, ticket, FALSE);
    if (IsSign(action) && desktop && Owner(source) == GetCurrentProcessId() && IsWindowVisible(source))
        Alternative(action, ticket);
}

}  // namespace own::launcher
