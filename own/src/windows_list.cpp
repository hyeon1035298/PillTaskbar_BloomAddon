// SPDX-License-Identifier: GPL-3.0-only
#include "windows_list.h"

#include <appmodel.h>
#include <dwmapi.h>
#include <propkey.h>
#include <propsys.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <map>

#include "folder_windows.h"
#include "names.h"

namespace own::windows_list {

namespace {

constexpr UINT32 kMostId = 130;  // APPLICATION_USER_MODEL_ID_MAX_LENGTH
constexpr WPARAM kFlash = HSHELL_REDRAW | 0x8000;
constexpr UINT_PTR kRecheck = 0x415050;
constexpr ULONGLONG kInitialMs = 300, kSettledMs = 2000, kMaxAgeMs = 5000;

HWND g_host;
void (*g_retire)(HWND);
bool g_com;
UINT g_shellHook;
std::vector<HWINEVENTHOOK> g_always, g_standIn;
HWINEVENTHOOK g_locations;
std::map<HWND, HWND> g_flashing;  // source -> task, so a sibling's redraw cannot clear it
HWND g_active;
LONGLONG g_activation = 0;

struct Known {
    DWORD process;
    std::wstring app, path;
    ULONGLONG first, next;
    UINT_PTR arrival = 0;
    LONGLONG rank = 0;
    HMONITOR monitor = nullptr;
};
std::map<HWND, Known> g_known;  // reading an ID asks other processes
folder_windows::Arrivals g_arrivals;

void Acknowledge(HWND task) {
    std::erase_if(g_flashing, [task](const auto& entry) { return entry.second == task; });
}

void Activated(HWND window) {
    Acknowledge(window);
    if (auto it = g_known.find(window); it != g_known.end()) it->second.rank = ++g_activation;
}

void Forget(HWND window) {
    if (g_active == window) g_active = nullptr;
    g_known.extract(window);
    g_arrivals.Forget(window);
    g_flashing.extract(window);
    Acknowledge(window);
    if (g_retire) g_retire(window);
}

void CALLBACK OnEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!g_host) return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE) {
        // Moves without a foreground change may not reach the shell. Only a display
        // crossing by a listed task needs a new projection, not every pixel of a resize.
        if (object != OBJID_WINDOW || child != CHILDID_SELF) return;
        auto it = g_known.find(window);
        if (it == g_known.end()) return;
        const auto display = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        if (display && display != it->second.monitor && PostMessageW(g_host, kMsgRefresh, 0, 0))
            it->second.monitor = display;
        return;
    }
    if (event == EVENT_SYSTEM_FOREGROUND && window) Activated(TaskOf(window));
    if (event == EVENT_OBJECT_DESTROY && window && object == OBJID_WINDOW && child == CHILDID_SELF) {
        // A hidden window can still own a badge, but only a listed window needs a redraw.
        const bool listed = g_known.contains(window) || g_flashing.contains(window);
        Forget(window);
        if (listed) PostMessageW(g_host, kMsgRefresh, 0, 0);
        return;
    }
    if (window && object == OBJID_WINDOW && child == CHILDID_SELF &&
        GetAncestor(window, GA_PARENT) == GetDesktopWindow())
        PostMessageW(g_host, kMsgRefresh, 0, event == EVENT_SYSTEM_FOREGROUND ? LPARAM(window) : 0);
}

HWINEVENTHOOK Hook(DWORD first, DWORD last) {
    return SetWinEventHook(first, last, nullptr, OnEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}

// Windows writes the path of a program without an ID with the known folder it is in as a GUID.
std::wstring PathId(const std::wstring& path) {
    static const std::pair<std::wstring, std::wstring>* folders = [] {
        static std::pair<std::wstring, std::wstring> list[4];
        const KNOWNFOLDERID ids[] = {FOLDERID_ProgramFilesX64, FOLDERID_ProgramFilesX86, FOLDERID_System,
                                     FOLDERID_Windows};
        for (int i = 0; i < 4; i++) {
            PWSTR at = nullptr;
            wchar_t guid[40];
            if (SUCCEEDED(SHGetKnownFolderPath(ids[i], KF_FLAG_DONT_VERIFY, nullptr, &at)))
                list[i].first = std::wstring(at) + L"\\";
            CoTaskMemFree(at);
            StringFromGUID2(ids[i], guid, ARRAYSIZE(guid));
            list[i].second = std::wstring(guid) + L"\\";
        }
        return list;
    }();
    for (int i = 0; i < 4; i++) {
        const std::wstring& at = folders[i].first;
        if (!at.empty() && !_wcsnicmp(path.c_str(), at.c_str(), at.size()))
            return folders[i].second + path.substr(at.size());
    }
    return path;
}

Known Identify(HWND window, DWORD process, ULONGLONG first, ULONGLONG now) {
    Known k{};
    k.process = process;
    k.first = first;
    // Some apps publish the window property after showing their first frame. Retry twice, then
    // revalidate on an existing refresh (including the clock wake), not on a permanent poll.
    k.next = now < first + kInitialMs   ? first + kInitialMs
             : now < first + kSettledMs ? first + kSettledMs
                                        : now + kMaxAgeMs;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, k.process)) {
        wchar_t path[1024];
        DWORD n = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(p, 0, path, &n)) k.path.assign(path, n);
        wchar_t id[kMostId];
        UINT32 length = ARRAYSIZE(id);
        if (GetApplicationUserModelId(p, &length, id) == ERROR_SUCCESS) k.app = id;
        CloseHandle(p);
    }
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&store)))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &v)) && v.vt == VT_LPWSTR && v.pwszVal && *v.pwszVal)
            k.app = v.pwszVal;
        PropVariantClear(&v);
        store->Release();
    }
    if (k.app.empty()) k.app = PathId(k.path);
    return k;
}

bool Cloaked(HWND window) {
    DWORD cloaked = 0;
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return cloaked != 0;
}

bool Shown(HWND window) {
    if (!IsWindowVisible(window) || window == GetShellWindow()) return false;
    const LONG_PTR ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!(ex & WS_EX_APPWINDOW)) {
        if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
        HWND owner = GetWindow(window, GW_OWNER);
        if (owner && IsWindowVisible(owner)) return false;
    }
    return !Cloaked(window);
}

bool DialogOf(HWND task, HWND popup) {
    return popup && popup != task && IsWindowVisible(popup) && IsWindowEnabled(popup) &&
           !(GetWindowLongPtrW(popup, GWL_EXSTYLE) & WS_EX_NOACTIVATE) && TaskOf(popup) == task && !Cloaked(popup);
}

HWND DialogFor(HWND task) {
    const HWND root = GetAncestor(task, GA_ROOTOWNER);
    const HWND popup = root ? GetLastActivePopup(root) : nullptr;
    if (DialogOf(task, popup)) return popup;
    if (IsWindowEnabled(task)) return nullptr;
    const HWND enabled = GetWindow(task, GW_ENABLEDPOPUP);
    return DialogOf(task, enabled) ? enabled : nullptr;
}

}  // namespace

void Watch(HWND host, void (*retire)(HWND)) {
    // Reading a per-window property must not depend on whether a volume or network button enabled COM.
    g_com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    g_host = host;
    g_retire = retire;
    g_shellHook = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(host);
    // A window that goes to another virtual desktop is cloaked, which no shell hook message tells.
    g_always = {Hook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND),
                Hook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED)};
}

void Unwatch() {
    KillTimer(g_host, kRecheck);
    DeregisterShellHookWindow(g_host);
    ExplorerIs(true);
    for (HWINEVENTHOOK h : g_always) UnhookWinEvent(h);
    g_always.clear();
    if (g_locations) UnhookWinEvent(g_locations);
    g_locations = nullptr;
    g_host = nullptr;
    g_retire = nullptr;
    g_known.clear();
    g_flashing.clear();
    g_active = nullptr;
    if (g_com) CoUninitialize();
    g_com = false;
}

void ExplorerIs(bool up) {
    if (up) {
        for (HWINEVENTHOOK h : g_standIn) UnhookWinEvent(h);
        g_standIn.clear();
    } else if (g_standIn.empty()) {
        g_standIn = {Hook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE),
                     Hook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE)};
    }
}

void Announce() {
    const UINT created = RegisterWindowMessageW(L"TaskbarButtonCreated");
    for (const AppWindow& w : Read()) PostMessageW(w.handle, created, 0, 0);
}

bool OnMessage(UINT message, WPARAM w, LPARAM l) {
    if (message == WM_TIMER && w == kRecheck) {
        KillTimer(g_host, kRecheck);
        return true;
    }
    if (message != g_shellHook) return false;
    HWND window = HWND(l);
    // The high bit of the shell's redraw identifies the flashed state.
    if (w == kFlash && window) g_flashing[window] = TaskOf(window);
    if (w == HSHELL_REDRAW) g_flashing.extract(window);
    if (w == HSHELL_WINDOWACTIVATED || w == HSHELL_RUDEAPPACTIVATED) {
        g_active = TaskOf(window);
        Activated(g_active);
    }
    if (w == HSHELL_WINDOWCREATED || w == HSHELL_WINDOWDESTROYED) {
        Forget(window);
    } else if (w == HSHELL_REDRAW || w == HSHELL_WINDOWACTIVATED || w == HSHELL_RUDEAPPACTIVATED) {
        if (auto it = g_known.find(window); it != g_known.end()) it->second.next = 0;
    }
    return true;
}

std::vector<AppWindow> Read() {
    // A display change also rebuilds this list. Avoid a desktop-wide stream of
    // location changes while there is no other monitor to move to.
    if (g_host) {
        const bool multiple = GetSystemMetrics(SM_CMONITORS) > 1;
        if (multiple && !g_locations) g_locations = Hook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE);
        if (!multiple && g_locations) {
            UnhookWinEvent(g_locations);
            g_locations = nullptr;
        }
    }
    std::vector<AppWindow> list;
    std::map<HWND, Known> known;
    const auto now = GetTickCount64();
    ULONGLONG recheck = 0;
    HWND front = GetForegroundWindow();
    if (front) {
        g_active = TaskOf(front);
        Acknowledge(g_active);
    }
    std::erase_if(g_flashing, [](const auto& entry) {
        return !IsWindowVisible(entry.first) || TaskOf(entry.first) != entry.second;
    });
    auto each = [&](HWND window) {
        if (!Shown(window)) return;
        DWORD process = 0, current = 0;
        if (!GetWindowThreadProcessId(window, &process) || !process) return;
        auto at = g_known.find(window);
        // PillPages has no hook. Each new revision from the bar needs a fresh identity there.
        const bool same = g_host && at != g_known.end() && at->second.process == process;
        Known k =
            same && now < at->second.next ? at->second : Identify(window, process, same ? at->second.first : now, now);
        wchar_t title[256] = L"";
        GetWindowTextW(window, title, ARRAYSIZE(title));
        if (!GetWindowThreadProcessId(window, &current) || current != process) return;
        if (k.next <= k.first + kSettledMs && (!recheck || k.next < recheck)) recheck = k.next;
        k.monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        const bool flashing = std::any_of(g_flashing.begin(), g_flashing.end(),
                                          [window](const auto& entry) { return entry.second == window; });
        list.push_back({window, k.app, k.path, title, k.monitor, window == g_active, flashing, k.process});
        known[window] = std::move(k);
    };
    EnumWindows(
        [](HWND window, LPARAM f) -> BOOL {
            (*reinterpret_cast<decltype(each)*>(f))(window);
            return TRUE;
        },
        LPARAM(&each));
    if (g_host && recheck) {
        const auto end = GetTickCount64();
        SetTimer(g_host, kRecheck, recheck > end ? UINT(recheck - end) : 1, nullptr);
    }
    g_arrivals.Mark(list);
    // Remember activations across identity rechecks, never across a new incarnation of an HWND.
    LONGLONG depth = 0;
    for (const auto& w : list) {
        auto& entry = known.at(w.handle);
        entry.arrival = w.arrival;
        const auto old = g_known.find(w.handle);
        entry.rank = --depth;
        if (old != g_known.end() && old->second.arrival == w.arrival && old->second.rank > 0)
            entry.rank = old->second.rank;
        if (w.active) entry.rank = ++g_activation;
    }
    g_known = std::move(known);
    // Windows lists them by who is in front; the bar keeps the order they came in.
    std::sort(list.begin(), list.end(), [](const AppWindow& a, const AppWindow& b) { return a.handle < b.handle; });
    return list;
}

bool Current(const AppWindow& window, LONGLONG* rank) {
    const auto it = g_known.find(window.handle);
    DWORD process = 0;
    if (!window.arrival || it == g_known.end() || it->second.arrival != window.arrival ||
        it->second.process != window.process || !GetWindowThreadProcessId(window.handle, &process) ||
        process != window.process || !Shown(window.handle))
        return false;
    if (rank) *rank = it->second.rank;
    return true;
}

void Activate(HWND window) {
    if (window == TaskOf(GetForegroundWindow()) && !IsIconic(window)) {
        if (IsWindowEnabled(window)) PostMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        return;
    }
    Show(window);
}

void Show(HWND window) {
    const auto it = g_known.find(window);
    if (it == g_known.end()) return;
    const AppWindow task{.handle = window, .process = it->second.process, .arrival = it->second.arrival};
    if (!Current(task)) return;
    if (IsIconic(window)) ShowWindowAsync(window, SW_RESTORE);
    Front(task);
}

void Front(const AppWindow& window) {
    const HWND task = window.handle;
    if (const HWND popup = DialogFor(task)) {
        // A refusal is not permission to bypass a live modal dialog. Retry the
        // owner only when the dialog has actually gone away during activation.
        if (SetForegroundWindow(popup) || DialogOf(task, popup)) return;
    }
    if (IsWindowEnabled(task) && Current(window)) SetForegroundWindow(task);
}

void CloseIt(HWND window) {
    PostMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0);
}

}  // namespace own::windows_list
