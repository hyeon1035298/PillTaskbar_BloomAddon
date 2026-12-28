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
#include <set>

#include "names.h"

namespace own::windows_list {

namespace {

constexpr UINT32 kMostId = 130;  // APPLICATION_USER_MODEL_ID_MAX_LENGTH
constexpr WPARAM kFlash = HSHELL_REDRAW | 0x8000;

HWND g_host;
UINT g_shellHook;
std::vector<HWINEVENTHOOK> g_always, g_standIn;
std::set<HWND> g_flashing;
HWND g_active;

struct Known {
    DWORD process;
    std::wstring app, path;
};
std::map<HWND, Known> g_known;  // reading an ID asks other processes

void CALLBACK OnEvent(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (window && object == OBJID_WINDOW && child == CHILDID_SELF &&
        GetAncestor(window, GA_PARENT) == GetDesktopWindow())
        PostMessageW(g_host, kMsgRefresh, 0, 0);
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

Known Identify(HWND window) {
    Known k{};
    GetWindowThreadProcessId(window, &k.process);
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
        if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &v)) && v.vt == VT_LPWSTR && *v.pwszVal) k.app = v.pwszVal;
        PropVariantClear(&v);
        store->Release();
    }
    if (k.app.empty()) k.app = PathId(k.path);
    return k;
}

bool Shown(HWND window) {
    if (!IsWindowVisible(window) || window == GetShellWindow()) return false;
    const LONG_PTR ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!(ex & WS_EX_APPWINDOW)) {
        if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
        HWND owner = GetWindow(window, GW_OWNER);
        if (owner && IsWindowVisible(owner)) return false;
    }
    DWORD cloaked = 0;
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return !cloaked;
}

}  // namespace

void Watch(HWND host) {
    g_host = host;
    g_shellHook = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(host);
    // A window that goes to another virtual desktop is cloaked, which no shell hook message tells.
    g_always = {Hook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND),
                Hook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED)};
}

void Unwatch() {
    DeregisterShellHookWindow(g_host);
    ExplorerIs(true);
    for (HWINEVENTHOOK h : g_always) UnhookWinEvent(h);
    g_always.clear();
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
    if (message != g_shellHook) return false;
    HWND window = HWND(l);
    if (w == kFlash) g_flashing.insert(window);
    if (w == HSHELL_WINDOWACTIVATED || w == HSHELL_RUDEAPPACTIVATED) {
        g_active = window;
        g_flashing.erase(window);
    }
    // Windows says this too when a window's flashing has ended for good.
    if (w == HSHELL_REDRAW) g_known.erase(window);
    if (w == HSHELL_WINDOWDESTROYED) g_flashing.erase(window);
    return true;
}

std::vector<AppWindow> Read() {
    std::vector<AppWindow> list;
    std::map<HWND, Known> known;
    HWND front = GetForegroundWindow();
    if (front) g_active = GetAncestor(front, GA_ROOTOWNER);
    auto each = [&](HWND window) {
        if (!Shown(window)) return;
        DWORD process;
        GetWindowThreadProcessId(window, &process);
        auto at = g_known.find(window);
        Known k = at != g_known.end() && at->second.process == process ? at->second : Identify(window);
        wchar_t title[256] = L"";
        GetWindowTextW(window, title, ARRAYSIZE(title));
        list.push_back({window, k.app, k.path, title, MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST),
                        window == g_active, g_flashing.contains(window)});
        known[window] = std::move(k);
    };
    EnumWindows(
        [](HWND window, LPARAM f) -> BOOL {
            (*reinterpret_cast<decltype(each)*>(f))(window);
            return TRUE;
        },
        LPARAM(&each));
    g_known = std::move(known);
    std::erase_if(g_flashing, [](HWND w) { return !IsWindow(w); });
    // Windows lists them by who is in front; the bar keeps the order they came in.
    std::sort(list.begin(), list.end(), [](const AppWindow& a, const AppWindow& b) { return a.handle < b.handle; });
    return list;
}

void Activate(HWND window) {
    if (window == g_active && !IsIconic(window)) {
        PostMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        return;
    }
    Show(window);
}

void Show(HWND window) {
    if (IsIconic(window)) ShowWindowAsync(window, SW_RESTORE);
    SetForegroundWindow(GetLastActivePopup(window));
}

void CloseIt(HWND window) {
    PostMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0);
}

}  // namespace own::windows_list
