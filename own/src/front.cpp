// SPDX-License-Identifier: GPL-3.0-only
#include "front.h"

#include <shlwapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <mutex>
#include <utility>

#include "deadman.h"
#include "names.h"
#include "windows_bar.h"

namespace own::front {

namespace {

// ---- what arrives
// ----------------------------------------------------------------------------------------------------

// COPYDATASTRUCT::dwData
constexpr ULONG_PTR kAppBar = 0, kNotify = 1, kIconPlace = 3;
constexpr DWORD kSignature = 0x34753423;

// Every sender uses this shape, whether it is 32 or 64 bits wide: handles are 32 bits in it.
struct WireIcon {
    DWORD size, owner, id, flags, callback, icon;
    WCHAR tip[128];
    DWORD state, stateMask;
    WCHAR info[256];
    DWORD version;
    WCHAR infoTitle[64];
    DWORD infoFlags;
    GUID guid;
    DWORD balloonIcon;
};
struct WireNotify {
    DWORD signature, message;
    WireIcon icon;
};
struct WirePlace {
    DWORD signature, part, size, pad, owner, id;
    GUID guid;
};
struct WireAppBar {
    DWORD size, owner, callback, edge;
    RECT rect;
    LONGLONG param;
    DWORD message, pad;
    ULONGLONG shared;  // for the messages that answer with a rectangle
    DWORD process, pad2;
};
static_assert(sizeof(WireIcon) == 956 && sizeof(WireAppBar) == 64 && sizeof(WirePlace) == 40);

// To the band.
constexpr UINT kActivateTab = WM_USER + 50, kFullscreen = WM_USER + 60, kProgressValue = WM_USER + 64,
               kProgressState = WM_USER + 65, kAddButtons = WM_USER + 76, kUpdateButtons = WM_USER + 77,
               kOverlay = WM_USER + 79, kTooltip = WM_USER + 80, kClip = WM_USER + 81, kOverlayText = WM_USER + 85;
constexpr int kProgressFull = 0xFFFE;

// What kAddButtons and kUpdateButtons point to in shared memory: how many, and then one of these for each.
struct WireButton {
    DWORD mask, id, bitmap, icon;
    WCHAR tip[260];
    DWORD flags;
};
static_assert(sizeof(WireButton) == 540);
constexpr DWORD kMostButtons = 7;  // ITaskbarList3 takes no more
constexpr size_t kMostText = 260;

// ---- state
// -----------------------------------------------------------------------------------------------------------

std::mutex g_lock;
std::vector<TrayIcon> g_icons;
std::map<HWND, Badge> g_badges;
HWND g_host, g_front, g_band;
HANDLE g_thread, g_explorer[1];
DWORD g_threadId;
UINT g_taskbarCreated, g_shellHook;
HWINEVENTHOOK g_order, g_moves;

HWND Handle(DWORD value) {
    return HWND(LONG_PTR(LONG(value)));
}

template <class F>
auto FindIcon(const F& same) {
    return std::find_if(g_icons.begin(), g_icons.end(), same);
}

bool SameIcon(const TrayIcon& i, HWND owner, UINT id, const GUID& guid) {
    if (guid != GUID{}) return i.guid == guid;
    return i.owner == owner && i.id == id;
}

void Drop(HICON& icon) {
    if (icon) DestroyIcon(icon);
    icon = nullptr;
}

// ---- passing on
// --------------------------------------------------------------------------------------------------------

LRESULT PassOn(HWND to, UINT message, WPARAM w, LPARAM l, bool& answered) {
    DWORD_PTR result = 0;
    answered = to && SendMessageTimeoutW(to, message, w, l, SMTO_ABORTIFHUNG, kForwardMs, &result);
    return LRESULT(result);
}

HWND WindowsBand() {
    HWND bar = windows_bar::Main();
    return bar ? HWND(GetPropW(bar, kBandProp)) : nullptr;
}

// The answer lies in memory shared with the process that owns the taskbar window, this one. Windows' taskbar needs a
// share of its own, whose answer is copied back.
LRESULT PassOnAppBar(HWND from, const COPYDATASTRUCT& data, bool& answered) {
    HWND bar = windows_bar::Main();
    answered = false;
    if (!bar) return 0;
    WireAppBar wire = *static_cast<const WireAppBar*>(data.lpData);
    DWORD explorer = 0;
    GetWindowThreadProcessId(bar, &explorer);
    constexpr DWORD kShare = offsetof(WireAppBar, message);
    void* ours = wire.shared ? SHLockShared(HANDLE(wire.shared), wire.process) : nullptr;
    HANDLE share = ours ? SHAllocShared(ours, kShare, explorer) : nullptr;
    if (ours) {
        wire.shared = ULONGLONG(share);
        wire.process = explorer;
    }
    COPYDATASTRUCT again{kAppBar, sizeof(wire), &wire};
    LRESULT result = PassOn(bar, WM_COPYDATA, WPARAM(from), LPARAM(&again), answered);
    if (share) {
        if (void* theirs = SHLockShared(share, explorer)) {
            memcpy(ours, theirs, kShare);
            SHUnlockShared(theirs);
        }
        SHFreeShared(share, explorer);
    }
    if (ours) SHUnlockShared(ours);
    return result;
}

// The same for a band message whose `l` is shared memory: the buttons under a thumbnail, the part of it to show, or a
// text.
LRESULT PassOnShared(UINT message, WPARAM w, LPARAM l, bool& answered) {
    HWND band = WindowsBand();
    answered = false;
    DWORD explorer = 0;
    GetWindowThreadProcessId(band, &explorer);
    auto* ours = band ? static_cast<DWORD*>(SHLockShared(HANDLE(l), GetCurrentProcessId())) : nullptr;
    if (!ours) return PassOn(band, message, w, l, answered);
    size_t size = sizeof(RECT);
    if (message == kAddButtons || message == kUpdateButtons)
        size = sizeof(DWORD) + std::min(ours[0], kMostButtons) * sizeof(WireButton);
    if (message == kOverlayText || message == kTooltip)
        size = (wcsnlen(reinterpret_cast<wchar_t*>(ours), kMostText) + 1) * sizeof(WCHAR);
    HANDLE share = SHAllocShared(ours, DWORD(size), explorer);
    SHUnlockShared(ours);
    LRESULT result = PassOn(band, message, w, LPARAM(share), answered);
    SHFreeShared(share, explorer);
    return result;
}

// ---- tray icons
// --------------------------------------------------------------------------------------------------------

BOOL TakeNotify(const WireNotify& wire) {
    const WireIcon& in = wire.icon;
    const GUID guid = in.flags & NIF_GUID ? in.guid : GUID{};
    HWND owner = Handle(in.owner);
    std::lock_guard hold(g_lock);
    auto same = [&](const TrayIcon& i) { return SameIcon(i, owner, in.id, guid); };
    auto at = FindIcon(same);
    if (wire.message == NIM_DELETE) {
        if (at == g_icons.end()) return FALSE;
        Drop(at->icon);
        g_icons.erase(at);
        return TRUE;
    }
    if (wire.message == NIM_SETVERSION) {
        if (at == g_icons.end()) return FALSE;
        at->version = in.version;
        return TRUE;
    }
    if (wire.message != NIM_ADD && wire.message != NIM_MODIFY) return TRUE;
    if (wire.message == NIM_ADD && at != g_icons.end()) return FALSE;
    // An icon that was there before this program is learnt from its first change with a picture.
    if (at == g_icons.end()) {
        if (wire.message == NIM_MODIFY && !(in.flags & NIF_ICON)) return FALSE;
        at = g_icons.insert(at, TrayIcon{.owner = owner, .id = in.id, .guid = guid});
    }
    if (in.flags & NIF_MESSAGE) at->callback = in.callback;
    if (in.flags & NIF_ICON) {
        Drop(at->icon);
        at->icon = CopyIcon(HICON(Handle(in.icon)));
    }
    if (in.flags & NIF_TIP) at->tip.assign(in.tip, wcsnlen(in.tip, ARRAYSIZE(in.tip)));
    if (in.flags & NIF_STATE && in.stateMask & NIS_HIDDEN) at->hidden = in.state & NIS_HIDDEN;
    return TRUE;
}

// Shell_NotifyIconGetRect asks for the corner and then for the size.
LRESULT IconPlace(const WirePlace& wire, bool& known) {
    std::lock_guard hold(g_lock);
    auto at = FindIcon([&](const TrayIcon& i) { return SameIcon(i, Handle(wire.owner), wire.id, wire.guid); });
    known = at != g_icons.end() && !IsRectEmpty(&at->place);
    if (!known) return 0;
    const RECT& r = at->place;
    return wire.part == 1 ? MAKELONG(r.left, r.top) : MAKELONG(r.right - r.left, r.bottom - r.top);
}

LRESULT OnCopyData(HWND from, const COPYDATASTRUCT& data) {
    bool answered = false;
    if (data.dwData == kNotify && data.cbData >= sizeof(WireNotify)) {
        auto& wire = *static_cast<const WireNotify*>(data.lpData);
        if (wire.signature == kSignature) {
            BOOL ours = TakeNotify(wire);
            PostMessageW(g_host, kMsgIcons, 0, 0);
            LRESULT theirs = PassOn(windows_bar::Main(), WM_COPYDATA, WPARAM(from), LPARAM(&data), answered);
            return answered ? theirs : ours;
        }
    }
    if (data.dwData == kIconPlace && data.cbData >= sizeof(WirePlace)) {
        bool known = false;
        LRESULT place = IconPlace(*static_cast<const WirePlace*>(data.lpData), known);
        if (known) return place;
    }
    if (data.dwData == kAppBar && data.cbData == sizeof(WireAppBar)) return PassOnAppBar(from, data, answered);
    return PassOn(windows_bar::Main(), WM_COPYDATA, WPARAM(from), LPARAM(&data), answered);
}

// ---- progress and overlay icons
// ----------------------------------------------------------------------------------------

// Reads a band message; false for one that this program does not show.
bool TakeBand(UINT message, WPARAM w, LPARAM l) {
    HWND window = Handle(DWORD(w));
    std::lock_guard hold(g_lock);
    if (message == g_shellHook) {
        // Straight from ITaskbarList::DeleteTab and AddTab; the same codes from Windows go to the pill's own hook.
        HWND tab = HWND(l);
        if (w != HSHELL_WINDOWDESTROYED && w != HSHELL_WINDOWCREATED) return false;
        const bool out = w == HSHELL_WINDOWDESTROYED && IsWindow(tab);
        if (!out && !g_badges.contains(tab)) return false;
        g_badges[tab].noTab = out;
        return true;
    }
    if (message != kProgressValue && message != kProgressState && message != kOverlay && message != kOverlayText &&
        message != kAddButtons && message != kUpdateButtons)
        return false;
    if (!IsWindow(window)) return false;
    Badge& badge = g_badges[window];
    switch (message) {
        case kProgressValue:
            badge.progress = int((l * 100 + kProgressFull / 2) / kProgressFull);
            if (badge.progressState == TBPF_NOPROGRESS || badge.progressState == TBPF_INDETERMINATE)
                badge.progressState = TBPF_NORMAL;
            break;
        case kProgressState:
            badge.progressState = UINT(l);
            break;
        case kOverlay:
            Drop(badge.overlay);
            badge.overlay = l ? CopyIcon(HICON(Handle(DWORD(l)))) : nullptr;
            break;
        case kOverlayText: {
            badge.overlayText.clear();
            if (auto* text = l ? static_cast<wchar_t*>(SHLockShared(HANDLE(l), GetCurrentProcessId())) : nullptr) {
                badge.overlayText.assign(text, wcsnlen(text, kMostText));
                SHUnlockShared(text);
            }
            break;
        }
        case kAddButtons:
        case kUpdateButtons:
            if (auto* shared = static_cast<DWORD*>(SHLockShared(HANDLE(l), GetCurrentProcessId()))) {
                auto* list = reinterpret_cast<const WireButton*>(shared + 1);
                for (DWORD i = 0; i < std::min(shared[0], kMostButtons); i++) {
                    const WireButton& in = list[i];
                    auto at = std::find_if(badge.buttons.begin(), badge.buttons.end(),
                                           [&](const ThumbButton& t) { return t.id == in.id; });
                    if (at == badge.buttons.end()) at = badge.buttons.insert(at, ThumbButton{.id = in.id});
                    if (in.mask & THB_ICON) {
                        Drop(at->icon);
                        at->icon = CopyIcon(HICON(Handle(in.icon)));
                    }
                    if (in.mask & THB_TOOLTIP) at->tip.assign(in.tip, wcsnlen(in.tip, ARRAYSIZE(in.tip)));
                    if (in.mask & THB_FLAGS) at->flags = in.flags;
                }
                SHUnlockShared(shared);
            }
            break;
    }
    return true;
}

LRESULT CALLBACK BandProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == g_shellHook || (message >= WM_USER && message < WM_APP)) {
        if (TakeBand(message, w, l)) PostMessageW(g_host, kMsgBadge, 0, 0);
        bool answered;
        if (l && (message == kAddButtons || message == kUpdateButtons || message == kClip || message == kTooltip ||
                  message == kOverlayText))
            return PassOnShared(message, w, l, answered);
        return PassOn(WindowsBand(), message, w, l, answered);
    }
    return DefWindowProcW(window, message, w, l);
}

// ---- the window
// ----------------------------------------------------------------------------------------------------------

// Of two windows of one class FindWindow gives the one in front.
void ComeFirst() {
    if (FindWindowW(kTrayClass, nullptr) == g_front) return;
    SetWindowPos(g_front, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
}

void Unhook() {
    for (HWINEVENTHOOK* hook : {&g_order, &g_moves})
        if (*hook) UnhookWinEvent(std::exchange(*hook, nullptr));
}

void CALLBACK OnOrder(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    ComeFirst();
}

// Windows brings its taskbar out or lets it in, which it does by moving the window.
void CALLBACK OnMove(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (object == OBJID_WINDOW && child == CHILDID_SELF && window && windows_bar::Is(window)) windows_bar::Keep(window);
}

// Follows Windows' taskbar: its process is waited on, and only events of that process are asked for.
void Follow() {
    Unhook();
    if (g_explorer[0]) CloseHandle(g_explorer[0]);
    g_explorer[0] = nullptr;
    HWND bar = windows_bar::Main();
    if (bar) {
        DWORD process, thread = GetWindowThreadProcessId(bar, &process);
        g_explorer[0] = OpenProcess(SYNCHRONIZE, FALSE, process);
        g_order = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_REORDER, nullptr, OnOrder, process, thread,
                                  WINEVENT_OUTOFCONTEXT);
        g_moves = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, OnMove, process,
                                  thread, WINEVENT_OUTOFCONTEXT);
        RECT r;
        GetWindowRect(bar, &r);
        SetWindowPos(g_front, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOACTIVATE | SWP_NOSENDCHANGING);
    }
    ComeFirst();
    PostMessageW(g_host, kMsgWindowsBar, bar != nullptr, 0);
}

LRESULT CALLBACK FrontProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_COPYDATA) return OnCopyData(HWND(w), *reinterpret_cast<COPYDATASTRUCT*>(l));
    if (message == g_taskbarCreated) {
        Follow();
        return 0;
    }
    if (message == WM_ENDSESSION || message == WM_QUERYENDSESSION) return TRUE;
    if (message == WM_DESTROY) {
        RemovePropW(window, kBandProp);
        RemovePropW(window, kOursProp);
        PostQuitMessage(0);
    }
    // Some programs use what is not documented of the taskbar's window; Windows' own answers them.
    if (message >= WM_USER && message < WM_APP) {
        bool answered;
        return PassOn(windows_bar::Main(), message, w, l, answered);
    }
    return DefWindowProcW(window, message, w, l);
}

DWORD WINAPI Thread(void* started) {
    Deadman deadman(Deadman::kThreads[1]);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_shellHook = RegisterWindowMessageW(L"SHELLHOOK");
    WNDCLASSW c{};
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpfnWndProc = FrontProc;
    c.lpszClassName = kTrayClass;
    RegisterClassW(&c);
    c.lpfnWndProc = BandProc;
    c.lpszClassName = L"PillTaskbar.Own.Band";
    RegisterClassW(&c);
    // Marked before it can be found.
    g_front = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, kTrayClass, L"", WS_POPUP, 0, 0, 0,
                              0, nullptr, nullptr, c.hInstance, nullptr);
    SetPropW(g_front, kOursProp, HANDLE(1));
    g_band = CreateWindowExW(0, c.lpszClassName, L"", WS_CHILD, 0, 0, 0, 0, g_front, nullptr, c.hInstance, nullptr);
    SetPropW(g_front, kBandProp, g_band);
    // Some programs look for the notification area by its name inside the taskbar's window.
    c.lpfnWndProc = DefWindowProcW;
    c.lpszClassName = L"TrayNotifyWnd";
    RegisterClassW(&c);
    CreateWindowExW(0, c.lpszClassName, L"", WS_CHILD, 0, 0, 0, 0, g_front, nullptr, c.hInstance, nullptr);
    // Apps of a lower integrity level have a tray icon too.
    ChangeWindowMessageFilterEx(g_front, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(g_front, g_taskbarCreated, MSGFLT_ALLOW, nullptr);
    for (UINT m : {kActivateTab, kFullscreen, kProgressValue, kProgressState, kAddButtons, kUpdateButtons, kOverlay,
                   kTooltip, kClip, kOverlayText, g_shellHook})
        ChangeWindowMessageFilterEx(g_band, m, MSGFLT_ALLOW, nullptr);
    Follow();
    SetEvent(HANDLE(started));
    RunMessages(deadman, g_explorer, [](size_t) {
        CloseHandle(std::exchange(g_explorer[0], nullptr));
        Follow();
    });
    Unhook();
    return 0;
}

}  // namespace

void Start(HWND host) {
    g_host = host;
    HANDLE started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_thread = CreateThread(nullptr, 0, Thread, started, 0, &g_threadId);
    WaitForSingleObject(started, INFINITE);
    CloseHandle(started);
}

void Stop() {
    PostMessageW(g_front, WM_CLOSE, 0, 0);
    WaitForSingleObject(g_thread, kForwardMs);
}

void AskForIcons() {
    SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
}

std::vector<TrayIcon> Icons() {
    std::lock_guard hold(g_lock);
    return g_icons;
}

std::map<HWND, Badge> Badges() {
    std::lock_guard hold(g_lock);
    return g_badges;
}

void Forget(HWND window) {
    std::lock_guard hold(g_lock);
    if (auto at = g_badges.find(window); at != g_badges.end()) {
        Drop(at->second.overlay);
        for (ThumbButton& b : at->second.buttons) Drop(b.icon);
        g_badges.erase(at);
    }
}

void SetPlace(HWND owner, UINT id, RECT place) {
    std::lock_guard hold(g_lock);
    for (TrayIcon& i : g_icons)
        if (i.owner == owner && i.id == id) i.place = place;
}

void Click(const TrayIcon& icon, UINT message, POINT at) {
    if (message != WM_MOUSEMOVE) {
        DWORD process;
        GetWindowThreadProcessId(icon.owner, &process);
        AllowSetForegroundWindow(process);
    }
    const bool four = icon.version >= NOTIFYICON_VERSION_4;
    auto tell = [&](UINT what) {
        PostMessageW(icon.owner, icon.callback, four ? MAKEWPARAM(at.x, at.y) : icon.id,
                     four ? MAKELPARAM(what, icon.id) : what);
    };
    tell(message);
    if (icon.version >= NOTIFYICON_VERSION && message == WM_LBUTTONUP) tell(NIN_SELECT);
    if (icon.version >= NOTIFYICON_VERSION && message == WM_RBUTTONUP) tell(WM_CONTEXTMENU);
}

void Press(HWND window, UINT button) {
    PostMessageW(window, WM_COMMAND, MAKEWPARAM(button, THBN_CLICKED), 0);
}

// ---- from one instance to the next
// ---------------------------------------------------------------------------------------

namespace {
struct Passed {
    DWORD owner, id, callback, version, icon, hidden;
    GUID guid;
    WCHAR tip[128];
};
}  // namespace

void SendIcons(HWND to) {
    std::vector<Passed> list;
    for (const TrayIcon& i : Icons()) {
        Passed p{DWORD(ULONG_PTR(i.owner)), i.id,     i.callback, i.version,
                 DWORD(ULONG_PTR(i.icon)),  i.hidden, i.guid,     {}};
        i.tip.copy(p.tip, ARRAYSIZE(p.tip) - 1);
        list.push_back(p);
    }
    COPYDATASTRUCT data{kCopyIcons, DWORD(list.size() * sizeof(Passed)), list.data()};
    SendMessageTimeoutW(to, WM_COPYDATA, 0, LPARAM(&data), SMTO_ABORTIFHUNG, kForwardMs, nullptr);
}

void Adopt(const COPYDATASTRUCT& icons) {
    auto* list = static_cast<const Passed*>(icons.lpData);
    std::lock_guard hold(g_lock);
    for (size_t n = 0; n < icons.cbData / sizeof(Passed); n++) {
        const Passed& p = list[n];
        HWND owner = Handle(p.owner);
        if (!IsWindow(owner)) continue;
        if (FindIcon([&](const TrayIcon& i) { return SameIcon(i, owner, p.id, p.guid); }) != g_icons.end()) continue;
        g_icons.push_back({owner, p.id, p.guid, p.callback, p.version, CopyIcon(HICON(Handle(p.icon))),
                           std::wstring(p.tip, wcsnlen(p.tip, ARRAYSIZE(p.tip))), p.hidden != 0});
    }
}

}  // namespace own::front
