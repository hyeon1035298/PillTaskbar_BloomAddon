// SPDX-License-Identifier: GPL-3.0-only
// Drives the own taskbar through what can go wrong, on a desktop made for it, which no monitor shows and which has no
// explorer. A stand-in plays Windows' taskbar there: a window of its class that takes tray icons, screen edges and
// progress as explorer does, and hides at its edge when it is told to (ABM_SETSTATE): it comes out when the pointer
// reaches the line that stays, or Start opens, and takes off its window's region each time it goes in or comes out, as
// explorer does. Another process plays an app through the documented calls. Every millisecond it is noted whether a
// pill, the stand-in or neither can be seen.
//
// Usage: drill.exe <folder for pictures> <idle seconds> [arguments of PillBar.exe]    exit code: the drills that failed
//        drill.exe <folder for pictures> soak | hide | hole | settings | island [arguments of PillBar.exe]
//        drill.exe <folder for pictures> looks [arguments of PillBar.exe]             pictures of every look and page
//        drill.exe <folder for pictures> host                                        the add-on's host (drill/host.sh)
//        drill.exe <folder for pictures> <name> [arguments of PillBar.exe]            one picture, <name>.bmp
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <timeapi.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "file.h"
#include "names.h"
#include "windows_bar.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t kDrillDesktop[] = L"PillTaskbar.Drill";
constexpr wchar_t kAppClass[] = L"Drill.App";
constexpr UINT kAsk = WM_APP + 100, kCallback = WM_APP + 101, kDo = WM_APP + 102;
enum Ask : WPARAM {
    kIconCount,
    kProgress,
    kState,
    kOverlay,
    kButtons,
    kLastClick,
    kAdds,
    kAppBarRight,
    kAnnounced,
    kStarts,
    kHides,
    kStrips
};
// To the stand-in: come to the front, as explorer does, or have the pointer at its edge.
enum Play : WPARAM { kRaise, kPointer };
enum Do : WPARAM { kStale, kSetProgress, kFlash, kGetRect, kReserve, kSecond };

double Now() {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) * 1000 / double(f.QuadPart);
}

void Pump(DWORD ms) {
    for (double end = Now() + ms; Now() < end; Sleep(1))
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

LONG_PTR Query(HWND window, WPARAM what) {
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(window, kAsk, what, 0, SMTO_ABORTIFHUNG, 3000, &result) ? LONG_PTR(result) : -1;
}

// ---- Windows' taskbar, played
// -------------------------------------------------------------------------------------------

struct {
    LONG_PTR icons = 0, progress = -1, state = 0, overlay = 0, buttons = 0, starts = 0;
    std::vector<HWND> strips;  // kept free for
    bool hides = false, out = true;
} g_stand;

constexpr int kBarHeight = 48, kBarLine = 2;
constexpr UINT_PTR kGoIn = 1;
constexpr UINT kStayMs = 600;

// Goes in or comes out, in steps as explorer slides it.
void Slide(HWND window, bool out) {
    if (g_stand.out == out) return;
    g_stand.out = out;
    SetWindowRgn(window, nullptr, TRUE);
    const int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    constexpr int kSteps = 6;
    for (int i = 1; i <= kSteps; i++) {
        const int seen = kBarLine + (kBarHeight - kBarLine) * (out ? i : kSteps - i) / kSteps;
        SetWindowPos(window, HWND_TOPMOST, 0, height - seen, width, kBarHeight, SWP_NOACTIVATE);
        Sleep(10);
    }
    if (out && g_stand.hides) SetTimer(window, kGoIn, kStayMs, nullptr);
}

LRESULT AppBarAnswer(HWND window, DWORD* words) {
    switch (words[10]) {
        case ABM_GETSTATE:
            return g_stand.hides ? ABS_AUTOHIDE : 0;
        case ABM_SETSTATE:
            g_stand.hides = words[8] & ABS_AUTOHIDE;
            PostMessageW(window, WM_TIMER, kGoIn, 0);
            return TRUE;
        case ABM_NEW:
            return g_stand.strips.push_back(HWND(LONG_PTR(LONG(words[1])))), TRUE;
        case ABM_REMOVE:
            return std::erase(g_stand.strips, HWND(LONG_PTR(LONG(words[1])))), TRUE;
        case ABM_QUERYPOS:
            // Answers, as explorer does, by changing the rectangle in the shared memory.
            if (void* shared = SHLockShared(*reinterpret_cast<HANDLE*>(words + 12), words[14])) {
                static_cast<DWORD*>(shared)[6] = 777;  // rc.right
                SHUnlockShared(shared);
            }
            return TRUE;
    }
    return TRUE;
}

LRESULT CALLBACK StandIn(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_COPYDATA) {
        auto& data = *reinterpret_cast<COPYDATASTRUCT*>(l);
        auto* words = static_cast<DWORD*>(data.lpData);
        if (data.dwData == 1) {
            g_stand.icons += words[1] == NIM_ADD ? 1 : words[1] == NIM_DELETE ? -1 : 0;
            return TRUE;
        }
        if (data.dwData == 0) return AppBarAnswer(window, words);
        return 0;
    }
    if (message == WM_SYSCOMMAND && (w & 0xFFF0) == SC_TASKLIST) {
        g_stand.starts++;
        Slide(window, true);
        return 0;
    }
    if (message == WM_TIMER) {
        KillTimer(window, kGoIn);
        Slide(window, !g_stand.hides);
        return 0;
    }
    // The pointer: only what Windows would send, to the window that is on top there and has no hole at that place.
    if (message == WM_MOUSEMOVE) Slide(window, true);
    if (message == WM_USER + 64) g_stand.progress = l;
    if (message == WM_USER + 65) g_stand.state = l;
    if (message == WM_USER + 79) g_stand.overlay = l;
    if (message == WM_USER + 76) {
        g_stand.buttons = 0;
        DWORD size = 0;
        (void)size;
        if (void* shared = SHLockShared(HANDLE(l), GetCurrentProcessId())) {
            g_stand.buttons = static_cast<DWORD*>(shared)[0];
            SHUnlockShared(shared);
        }
    }
    if (message == kDo && w == kRaise)
        SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (message == kAsk) {
        const LONG_PTR answers[] = {g_stand.icons, g_stand.progress, g_stand.state, g_stand.overlay, g_stand.buttons};
        return w == kStarts   ? g_stand.starts
               : w == kHides  ? g_stand.hides
               : w == kStrips ? LONG_PTR(std::count_if(g_stand.strips.begin(), g_stand.strips.end(), IsWindow))
                              : answers[w];
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT p;
        HDC dc = BeginPaint(window, &p);
        FillRect(dc, &p.rcPaint, HBRUSH(GetStockObject(GRAY_BRUSH)));
        EndPaint(window, &p);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

int PlayWindows() {
    WNDCLASSW c{};
    c.lpfnWndProc = StandIn;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = own::kTrayClass;
    RegisterClassW(&c);
    c.lpszClassName = L"MSTaskSwWClass";
    RegisterClassW(&c);
    const int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    HWND bar = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, own::kTrayClass, L"", WS_POPUP | WS_VISIBLE, 0,
                               height - 48, width, 48, nullptr, nullptr, c.hInstance, nullptr);
    HWND band = CreateWindowExW(0, L"MSTaskSwWClass", L"", WS_CHILD | WS_VISIBLE, 0, 0, 100, 48, bar, nullptr,
                                c.hInstance, nullptr);
    SetPropW(bar, own::kBandProp, band);
    // Windows sends shell hook messages on a desktop only while a shell has said that it is one.
    if (auto taskman =
            reinterpret_cast<BOOL(WINAPI*)(HWND)>(GetProcAddress(GetModuleHandleW(L"user32"), "SetTaskmanWindow")))
        taskman(band);
    SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) DispatchMessageW(&m);
    return 0;
}

// ---- an app
// ---------------------------------------------------------------------------------------------------------------

UINT g_created, g_button;
LONG_PTR g_announced, g_click, g_adds, g_right;
ITaskbarList4 *g_list, *g_old;  // the second one is made at the start and kept
HWND g_second;

void AddIcons(HWND window) {
    for (UINT id : {1u, 2u}) {
        NOTIFYICONDATAW n{sizeof(n)};
        n.hWnd = window;
        n.uID = id;
        n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        n.uCallbackMessage = kCallback;
        n.hIcon = LoadIconW(nullptr, id == 1 ? IDI_INFORMATION : IDI_WARNING);
        wcscpy_s(n.szTip, id == 1 ? L"Mail" : L"Sync");
        if (Shell_NotifyIconW(NIM_ADD, &n)) {
            g_adds++;
            n.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &n);
        }
    }
}

LRESULT CALLBACK AppProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == g_created) AddIcons(window);
    if (message == g_button) {
        g_announced++;
        if (g_list) g_list->Release();
        CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_list));
        g_list->HrInit();
    }
    if (message == kCallback) g_click = LOWORD(l) == NIN_SELECT ? HIWORD(l) : g_click;
    if (message == kAsk)
        return w == kLastClick ? g_click : w == kAdds ? g_adds : w == kAnnounced ? g_announced : g_right;
    if (message == kDo) {
        if (w == kStale) g_old->SetProgressValue(window, 60, 100);
        if (w == kSetProgress) {
            g_list->SetProgressValue(window, 42, 100);
            g_list->SetProgressState(window, TBPF_NORMAL);
            g_list->SetOverlayIcon(window, LoadIconW(nullptr, IDI_ERROR), L"3 unread");
            THUMBBUTTON b[2]{};
            b[0].dwMask = b[1].dwMask = THB_ICON | THB_TOOLTIP;
            b[0].iId = 11;
            b[1].iId = 12;
            b[0].hIcon = b[1].hIcon = LoadIconW(nullptr, IDI_INFORMATION);
            g_list->ThumbBarAddButtons(window, 2, b);
        }
        if (w == kFlash) {
            FLASHWINFO f{sizeof(f), window, FLASHW_TRAY, 3, 0};
            FlashWindowEx(&f);
        }
        if (w == kGetRect) {
            NOTIFYICONIDENTIFIER id{sizeof(id), window, 2};
            RECT r{};
            Shell_NotifyIconGetRect(&id, &r);
            return MAKELONG(r.left, r.right - r.left);
        }
        if (w == kReserve) {
            APPBARDATA a{sizeof(a)};
            a.hWnd = window;
            a.uEdge = ABE_TOP;
            a.rc = {0, 0, 1000, 40};
            SHAppBarMessage(ABM_QUERYPOS, &a);
            g_right = a.rc.right;
        }
        if (w == kSecond) {
            if (!g_second)
                g_second = CreateWindowExW(0, L"Static", L"Second document", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 300,
                                           300, 200, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            else
                DestroyWindow(std::exchange(g_second, nullptr));
        }
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

int PlayApp() {
    CoInitialize(nullptr);
    CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_list));
    g_list->HrInit();
    g_old = g_list;
    g_old->AddRef();
    g_button = RegisterWindowMessageW(L"TaskbarButtonCreated");
    g_created = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW c{};
    c.lpfnWndProc = AppProc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = kAppClass;
    RegisterClassW(&c);
    HWND window = CreateWindowExW(0, kAppClass, L"Sample document", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 200, 400,
                                  300, nullptr, nullptr, c.hInstance, nullptr);
    AddIcons(window);
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) DispatchMessageW(&m);
    return 0;
}

// ---- watching
// --------------------------------------------------------------------------------------------------------------

std::wstring g_folder;  // where the programs are
std::string g_pictures;
int g_failed;

HANDLE Launch(const wchar_t* program, const std::wstring& arguments) {
    std::wstring path = g_folder + program, line = L"\"" + path + L"\" " + arguments;
    STARTUPINFOW s{sizeof(s)};
    s.lpDesktop = const_cast<wchar_t*>(kDrillDesktop);
    PROCESS_INFORMATION p{};
    if (!CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &s, &p))
        return nullptr;
    CloseHandle(p.hThread);
    return p.hProcess;
}

HWND PillWindow() {
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, own::kPillClass, nullptr));)
        if (IsWindowVisible(w)) return w;
    return nullptr;
}
bool WindowsSeen() {
    HWND bar = own::windows_bar::Main();
    return bar && own::windows_bar::Out(bar) && !own::windows_bar::Veiled(bar);
}
// The guard's copy of the pill.
bool CopySeen() {
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, own::kReadyClass, nullptr));)
        if (IsWindowVisible(w)) return true;
    return false;
}

// The pointer reaches the edge of the screen: the window there gets it, found as Windows finds it (order, visibility,
// regions). Whether Windows' taskbar then comes out and can be seen.
bool PointerBringsWindowsBar() {
    POINT at{GetSystemMetrics(SM_CXSCREEN) / 2, GetSystemMetrics(SM_CYSCREEN) - 1};
    HWND there = WindowFromPoint(at);
    if (!there) return false;
    POINT inside = at;
    ScreenToClient(there, &inside);
    PostMessageW(there, WM_MOUSEMOVE, 0, MAKELPARAM(inside.x, inside.y));
    for (double until = Now() + 400; Now() < until; Sleep(2))
        if (WindowsSeen()) return true;
    return false;
}

struct Watch {
    double none = 0, noPill = 0, both = 0;  // milliseconds in all
    double settled = -1;                    // from the start until only the pill was seen, for good
};
// Notes what is seen for `ms`; `act` runs first.
Watch See(double ms, const std::function<void()>& act) {
    Watch w;
    act();
    const double start = Now();
    for (double before = start, now; (now = Now()) - start < ms; before = now) {
        const bool pill = PillWindow() != nullptr || CopySeen(), windows = WindowsSeen();
        const double step = now - before;
        if (!pill && !windows) w.none += step;
        if (!pill) w.noPill += step;
        if (pill && windows) w.both += step;
        if (pill && !windows) {
            if (w.settled < 0) w.settled = now - start;
        } else
            w.settled = -1;
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
        SwitchToThread();  // as often as this thread gets to it: a gap of less than a millisecond counts too
    }
    return w;
}

void Say(const char* what, bool good, const std::string& more) {
    printf("%-4s %-44s %s\n", good ? "ok" : "FAIL", what, more.c_str());
    fflush(stdout);
    g_failed += !good;
}
std::string Times(const Watch& w) {
    char text[200];
    snprintf(text, sizeof(text),
             "no taskbar at all %.2f ms, without the pill %.2f ms, both %.0f ms, settled after %.0f ms", w.none,
             w.noPill, w.both, w.settled);
    return text;
}

DWORD PidOf(HWND window) {
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    return pid;
}
HANDLE Bar() {
    return OpenProcess(PROCESS_ALL_ACCESS, FALSE, PidOf(FindWindowW(own::kHostClass, nullptr)));
}
// The pill's other process, of the same program.
HANDLE Guard() {
    DWORD ids[4096], bytes = 0, bar = PidOf(FindWindowW(own::kHostClass, nullptr));
    EnumProcesses(ids, sizeof(ids), &bytes);
    for (DWORD i = 0; i < bytes / sizeof(DWORD); i++) {
        if (ids[i] == bar) continue;
        HANDLE p = OpenProcess(PROCESS_ALL_ACCESS, FALSE, ids[i]);
        if (!p) continue;
        wchar_t path[MAX_PATH] = L"";
        DWORD n = MAX_PATH;
        QueryFullProcessImageNameW(p, 0, path, &n);
        if (g_folder + own::kGuardProgram == path) return p;
        CloseHandle(p);
    }
    return nullptr;
}

std::vector<std::wstring> Names(HWND window) {
    std::vector<std::wstring> names;
    ComPtr<IUIAutomation> uia;
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationCondition> all;
    ComPtr<IUIAutomationElementArray> found;
    int count = 0;
    CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
    if (!uia || FAILED(uia->ElementFromHandle(window, &root))) return names;
    VARIANT button{};
    button.vt = VT_I4;
    button.lVal = UIA_ButtonControlTypeId;
    uia->CreatePropertyCondition(UIA_ControlTypePropertyId, button, &all);
    root->FindAll(TreeScope_Children, all.Get(), &found);
    if (found) found->get_Length(&count);
    for (int i = 0; i < count; i++) {
        ComPtr<IUIAutomationElement> e;
        BSTR name = nullptr;
        found->GetElement(i, &e);
        e->get_CurrentName(&name);
        names.push_back(name ? name : L"");
        SysFreeString(name);
    }
    return names;
}
// The item with the keyboard, as a screen reader is told it.
std::wstring Focused(HWND window) {
    ComPtr<IUIAutomation> uia;
    ComPtr<IUIAutomationElement> root, e;
    ComPtr<IUIAutomationCondition> focused;
    CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
    VARIANT yes{};
    yes.vt = VT_BOOL;
    yes.boolVal = VARIANT_TRUE;
    uia->CreatePropertyCondition(UIA_HasKeyboardFocusPropertyId, yes, &focused);
    if (FAILED(uia->ElementFromHandle(window, &root)) ||
        FAILED(root->FindFirst(TreeScope_Children, focused.Get(), &e)) || !e)
        return L"";
    BSTR name = nullptr;
    e->get_CurrentName(&name);
    std::wstring out = name ? name : L"";
    SysFreeString(name);
    return out;
}
std::string Joined(const std::vector<std::wstring>& names) {
    std::string out;
    for (const std::wstring& n : names) {
        char text[512] = "";
        WideCharToMultiByte(CP_UTF8, 0, n.c_str(), -1, text, sizeof(text), nullptr, nullptr);
        out += (out.empty() ? "[" : "] [") + std::string(text);
    }
    return out + "]";
}
bool Has(const std::vector<std::wstring>& names, const wchar_t* part) {
    for (const std::wstring& n : names)
        if (n.find(part) != n.npos) return true;
    return false;
}
bool Press(HWND window, const wchar_t* name) {
    ComPtr<IUIAutomation> uia;
    ComPtr<IUIAutomationElement> root, e;
    ComPtr<IUIAutomationCondition> same;
    ComPtr<IUIAutomationInvokePattern> invoke;
    CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
    VARIANT v{};
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(name);
    uia->ElementFromHandle(window, &root);
    uia->CreatePropertyCondition(UIA_NamePropertyId, v, &same);
    root->FindFirst(TreeScope_Children, same.Get(), &e);
    VariantClear(&v);
    return e && SUCCEEDED(e->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) && invoke &&
           SUCCEEDED(invoke->Invoke());
}

// The pill's own drawing (--picture): a layered window on a desktop nobody sees has no picture for anybody else.
std::wstring PictureFile() {
    return std::wstring(g_pictures.begin(), g_pictures.end()) + L"/pill.bmp";
}
void Photo(const std::string& name) {
    CopyFileW(
        PictureFile().c_str(),
        (std::wstring(g_pictures.begin(), g_pictures.end()) + L"/" + std::wstring(name.begin(), name.end()) + L".bmp")
            .c_str(),
        FALSE);
}

double CpuMs(HANDLE p) {
    FILETIME a, b, k, u;
    GetProcessTimes(p, &a, &b, &k, &u);
    auto v = [](FILETIME t) { return double(ULONGLONG(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 10000; };
    return v(k) + v(u);
}
ULONGLONG Cycles(HANDLE p) {
    ULONG64 c = 0;
    QueryProcessCycleTime(p, &c);
    return c;
}
std::string Memory(HANDLE p) {
    PROCESS_MEMORY_COUNTERS_EX m{sizeof(m)};
    GetProcessMemoryInfo(p, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof(m));
    char text[200];
    snprintf(
        text, sizeof(text), "private %.2f MB, working set %.2f MB, handles %lu, GDI %lu, USER %lu",
        double(m.PrivateUsage) / 1048576, double(m.WorkingSetSize) / 1048576,
        [&] {
            DWORD n = 0;
            GetProcessHandleCount(p, &n);
            return n;
        }(),
        GetGuiResources(p, GR_GDIOBJECTS), GetGuiResources(p, GR_USEROBJECTS));
    return text;
}

bool OwnDesktop() {
    HDESK desk = CreateDesktopW(kDrillDesktop, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (desk && SetThreadDesktop(desk)) return true;
    printf("no desktop of its own: %lu\n", GetLastError());
    return false;
}

// One picture of the pill with everything on it.
int Look(const std::string& name, const std::wstring& arguments) {
    if (!OwnDesktop()) return 1;
    HANDLE windows = Launch(L"drill.exe", L"--windows"), app = Launch(L"drill.exe", L"--app");
    Pump(700);
    Launch(L"PillBar.exe", arguments);
    Pump(2500);
    HWND appWindow = FindWindowW(kAppClass, nullptr);
    PostMessageW(appWindow, kDo, kSetProgress, 0);
    PostMessageW(appWindow, kDo, kSecond, 0);
    Pump(900);
    Photo(name);
    printf("%s: %s\n", name.c_str(), Memory(Bar()).c_str());
    Launch(L"PillBar.exe", L"--stop");
    Pump(700);
    TerminateProcess(app, 0);
    TerminateProcess(windows, 0);
    return 0;
}

// Kills, crashes and updates in turn, `rounds` of each: how long was there no taskbar at the worst, and did the pill
// always come to stand alone again?
int Soak(int rounds, const std::wstring& arguments) {
    if (!OwnDesktop()) return 1;
    timeBeginPeriod(1);
    HANDLE windows = Launch(L"drill.exe", L"--windows"), app = Launch(L"drill.exe", L"--app");
    Pump(700);
    struct Kind {
        const char* name;
        std::vector<double> none, noPill;
        int lost = 0;
    } kinds[] = {{"the pill is killed"},
                 {"explorer is killed and starts again"},
                 {"an update takes over"},
                 {"the guard is killed"}};
    for (int round = 0; round < rounds; round++)
        for (int k = 0; k < 4; k++) {
            // Started anew each time, or the third death in a minute would leave the taskbar to Windows, as it should.
            if (k == 0) {
                Launch(L"PillBar.exe", arguments);
                Pump(500);
            }
            Watch w = See(600, [&] {
                if (k == 0) TerminateProcess(Bar(), 1);
                if (k == 1) {
                    TerminateProcess(windows, 1);
                    windows = Launch(L"drill.exe", L"--windows");
                }
                if (k == 2) Launch(L"PillBar.exe", arguments);
                if (k == 3) TerminateProcess(Guard(), 1);
            });
            kinds[k].none.push_back(w.none);
            kinds[k].noPill.push_back(w.noPill);
            if (w.settled < 0) {
                w = See(3000, [] {});
                kinds[k].lost += w.settled < 0;
            }
        }
    for (Kind& k : kinds) {
        for (auto* list : {&k.none, &k.noPill}) std::sort(list->begin(), list->end());
        auto at = [](const std::vector<double>& v, double share) { return v[size_t(double(v.size() - 1) * share)]; };
        char text[200];
        snprintf(text, sizeof(text),
                 "%zu times: no taskbar at all %.2f / %.2f ms, without the pill %.2f / %.2f ms (median / worst), not "
                 "recovered %d",
                 k.none.size(), at(k.none, 0.5), at(k.none, 1), at(k.noPill, 0.5), at(k.noPill, 1), k.lost);
        Say(k.name, k.lost == 0, text);
    }
    HANDLE bar = Bar();
    printf("     pill after it: %s\n", Memory(bar).c_str());
    Launch(L"PillBar.exe", L"--stop");
    Pump(700);
    TerminateProcess(app, 0);
    TerminateProcess(windows, 0);
    return g_failed;
}

// The pill and its guard are ended together: is there a taskbar the user can work with, with no program left to act?
// `out`: Windows' taskbar is out at that moment, as when Start is open, and has this program's empty region.
int Hole(HWND bar, const std::wstring& arguments, int times, const std::vector<double>& gaps) {
    for (bool out : {false, true})
        for (double apart : gaps)
            for (bool guardFirst : {true, false}) {
                if (guardFirst && apart == 0) continue;
                int lost = 0, veiled = 0;
                for (int i = 0; i < times; i++) {
                    Launch(L"PillBar.exe", arguments);
                    Pump(900);
                    HANDLE first = guardFirst ? Guard() : Bar(), second = guardFirst ? Bar() : Guard();
                    if (out) {
                        PostMessageW(bar, WM_SYSCOMMAND, SC_TASKLIST, 0);
                        // Its thread takes the region once it has slid.
                        for (double until = Now() + 500;
                             Now() < until && !(own::windows_bar::Out(bar) && own::windows_bar::Veiled(bar));)
                            Sleep(1);
                        veiled += own::windows_bar::Veiled(bar);
                    }
                    TerminateProcess(first, 1);
                    for (double until = Now() + apart; Now() < until;) YieldProcessor();
                    TerminateProcess(second, 1);
                    WaitForSingleObject(first, 1000);
                    WaitForSingleObject(second, 1000);
                    Pump(out ? 1500 : 300);
                    // The guard may have started another pill before it was ended; then that one is the taskbar.
                    const bool there = PillWindow() || PointerBringsWindowsBar();
                    lost += !there;
                    Launch(L"PillBar.exe", L"--stop");
                    Pump(150);
                    Launch(L"PillBar.exe", L"--unveil");
                    Pump(700);
                }
                char text[200];
                snprintf(text, sizeof(text),
                         "%.0f ms apart, %s first, Windows' taskbar %s: left without a taskbar %d of %d times", apart,
                         guardFirst ? "guard" : "pill", out ? "out" : "at rest", lost, times);
                Say("both processes killed", lost == 0 && (!out || veiled == times), text);
            }
    return g_failed;
}

int HoleAlone(int times, const std::wstring& arguments) {
    if (!OwnDesktop()) return 1;
    timeBeginPeriod(1);
    HANDLE windows = Launch(L"drill.exe", L"--windows");
    Pump(700);
    Hole(own::windows_bar::Main(), arguments, times, {0, 1, 6, 20});
    TerminateProcess(windows, 0);
    return g_failed;
}

// A pill that hides at its edge.
int Hide(int idleSeconds, const std::wstring& arguments) {
    if (!OwnDesktop()) return 1;
    timeBeginPeriod(1);
    HANDLE windows = Launch(L"drill.exe", L"--windows");
    Pump(600);
    Launch(L"PillBar.exe", arguments + L" --hide");
    Pump(2500);
    HWND edge = FindWindowW(own::kEdgeClass, nullptr);
    RECT r{};
    GetWindowRect(edge, &r);
    Say("hidden, with a strip at the edge", !PillWindow() && edge && r.bottom - r.top == 2,
        "strip " + std::to_string(r.right - r.left) + " x " + std::to_string(r.bottom - r.top));
    HANDLE process = Bar();
    ULONGLONG cycles = Cycles(process);
    Sleep(DWORD(idleSeconds) * 1000);
    Say("idle while hidden", true,
        std::to_string(double(Cycles(process) - cycles) / 1e6) + " M cycles in " + std::to_string(idleSeconds) + " s");
    // The way the pill goes when the pointer reaches the edge.
    PostMessageW(edge, WM_MOUSEMOVE, 0, MAKELPARAM(5, 0));
    std::string way;
    LONG last = -1;
    int steps = 0;
    const double start = Now();
    double arrived = 0;
    while (Now() - start < 800) {
        if (HWND pill = PillWindow()) {
            GetWindowRect(pill, &r);
            if (r.top != last) {
                last = r.top;
                steps++;
                arrived = Now() - start;
            }
        }
        Sleep(1);
    }
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(edge, MONITOR_DEFAULTTONEAREST), &info);
    Say("it comes out", PillWindow() && r.bottom == info.rcMonitor.bottom - 2,
        std::to_string(steps) + " places in " + std::to_string(int(arrived)) + " ms");
    PostMessageW(PillWindow(), WM_MOUSELEAVE, 0, 0);
    Pump(1300);
    Say("and goes again", !PillWindow(), "");
    Launch(L"PillBar.exe", L"--stop");
    Pump(700);
    TerminateProcess(windows, 0);
    return g_failed;
}

int Drive(int idleSeconds, const std::wstring& barArguments) {
    if (!OwnDesktop()) return 1;
    timeBeginPeriod(1);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (own::windows_bar::Main()) return printf("this desktop has a taskbar of its own: nothing done\n"), 1;
    const std::wstring arguments = barArguments;

    HANDLE windows = Launch(L"drill.exe", L"--windows");
    Pump(600);
    HANDLE app = Launch(L"drill.exe", L"--app");
    Pump(600);
    HWND appWindow = FindWindowW(kAppClass, nullptr);
    Say("stand-in and app are there", windows && app && appWindow && WindowsSeen(), "");

    Watch w = See(4000, [&] { Launch(L"PillBar.exe", arguments); });
    Say("start", w.none == 0 && w.settled >= 0, Times(w));
    HWND bar = own::windows_bar::Main();
    Say("icons of an app that ran before", Query(bar, kIconCount) >= 2,
        "adds the app was told worked: " + std::to_string(Query(appWindow, kAdds)));
    std::vector<std::wstring> names = Names(PillWindow());
    Say("Windows' taskbar hides, a strip is kept free",
        Query(bar, kHides) == 1 && Query(bar, kStrips) == GetSystemMetrics(SM_CMONITORS),
        std::to_string(Query(bar, kStrips)) + " strips on " + std::to_string(GetSystemMetrics(SM_CMONITORS)) +
            " monitors");
    Say("read through UI Automation", Has(names, L"Mail") && Has(names, L"Sync"), Joined(names));

    PostMessageW(appWindow, kDo, kSetProgress, 0);
    PostMessageW(appWindow, kDo, kSecond, 0);
    Pump(900);
    names = Names(PillWindow());
    Say("progress, badge, second window on the pill",
        Has(names, L"42 %") && Has(names, L"3 unread") && Has(names, L"2 windows"), Joined(names));
    char text[300];
    snprintf(text, sizeof(text), "value %.0f %%, state %lld, overlay %s, thumbnail buttons %lld",
             double(Query(bar, kProgress)) * 100 / 0xFFFE, Query(bar, kState), Query(bar, kOverlay) ? "there" : "none",
             Query(bar, kButtons));
    Say("the same reached Windows' taskbar", Query(bar, kState) == TBPF_NORMAL && Query(bar, kOverlay) != 0, text);
    Photo("badge");
    PostMessageW(appWindow, kDo, kFlash, 0);
    Pump(700);
    names = Names(PillWindow());
    Say("flashing", Has(names, L"needs attention"), "");
    Photo("flash");
    PostMessageW(appWindow, kDo, kSecond, 0);
    Pump(300);

    w = See(1500, [] { Press(PillWindow(), L"Start"); });
    Say("Windows' taskbar comes out for Start", w.noPill == 0 && w.settled >= 0, Times(w));
    Say("a press on Start reaches Windows' taskbar", Query(bar, kStarts) == 1, "");
    Press(PillWindow(), L"Sync");
    Pump(300);
    Say("a press on a tray icon reaches its app", Query(appWindow, kLastClick) == 2,
        "icon " + std::to_string(Query(appWindow, kLastClick)));
    DWORD_PTR place = 0;
    SendMessageTimeoutW(appWindow, kDo, kGetRect, 0, SMTO_NORMAL, 3000, &place);
    Say("Shell_NotifyIconGetRect gives the pill's place", LOWORD(place) > 0 && HIWORD(place) == 32,
        "left " + std::to_string(LOWORD(place)) + ", width " + std::to_string(HIWORD(place)));
    SendMessageTimeoutW(appWindow, kDo, kReserve, 0, SMTO_NORMAL, 3000, &place);
    Say("SHAppBarMessage gets Windows' answer", Query(appWindow, kAppBarRight) == 777,
        "right " + std::to_string(Query(appWindow, kAppBarRight)));

    // The pill's program is ended.
    w = See(4000, [] { TerminateProcess(Bar(), 1); });
    Say("the pill's process is killed", w.settled >= 0, Times(w));
    Pump(300);
    names = Names(PillWindow());
    Say("tray icons after it", Has(names, L"Mail") && Has(names, L"Sync"), Joined(names));

    // An ITaskbarList from the time before: where do its calls go now?
    PostMessageW(appWindow, kDo, kStale, 0);
    Pump(500);
    names = Names(PillWindow());
    snprintf(text, sizeof(text), "pill %s, Windows' taskbar %.0f %%", Has(names, L"60 %") ? "60 %" : "nothing",
             double(Query(bar, kProgress)) * 100 / 0xFFFE);
    printf("     progress through an old ITaskbarList: %s\n", text);

    // Windows' taskbar raises itself: from then on until this program is in front again, apps talk past it.
    SendMessageW(bar, kDo, kRaise, 0);
    const double raised = Now();
    while (own::windows_bar::Is(FindWindowW(own::kTrayClass, nullptr)) && Now() - raised < 2000) Sleep(0);
    Say("apps find the pill's window again", !own::windows_bar::Is(FindWindowW(own::kTrayClass, nullptr)),
        std::to_string(Now() - raised) + " ms after Windows' taskbar was raised");

    // The keyboard, as Win+T would hand it over.
    HWND pill = PillWindow();
    SendMessageW(FindWindowW(own::kHostClass, nullptr), own::kMsgFocus, 0, 0);
    // On a desktop without input the focus does not stay, so the way is walked from the first item on.
    names = Names(pill);
    size_t steps = 0;
    while (steps < names.size() && Focused(pill) != L"Mail") {
        SendMessageW(pill, WM_KEYDOWN, VK_RIGHT, 0);
        steps++;
    }
    const bool found = Focused(pill) == L"Mail";
    if (found) SendMessageW(pill, WM_KEYDOWN, VK_RETURN, 0);
    Pump(300);
    Say("arrow keys and Enter reach a tray icon", found && Query(appWindow, kLastClick) == 1,
        std::to_string(steps) + " steps");

    // The guard is ended.
    HANDLE guard = Guard();
    w = See(2500, [&] { TerminateProcess(guard, 1); });
    WaitForSingleObject(guard, 1000);
    HANDLE next = Guard();
    Say("the guard is killed", w.noPill == 0 && w.none == 0 && next, Times(w));

    // Explorer crashes and starts again.
    w = See(3000, [&] { TerminateProcess(windows, 1); });
    Say("explorer is gone", w.noPill == 0, Times(w));
    PostMessageW(appWindow, kDo, kSecond, 0);
    Pump(500);
    names = Names(PillWindow());
    Say("a new window while it is gone", Has(names, L"2 windows"), Joined(names));
    PostMessageW(appWindow, kDo, kSecond, 0);
    w = See(3000, [&] { windows = Launch(L"drill.exe", L"--windows"); });
    Say("explorer is back", w.noPill == 0 && w.settled >= 0, Times(w));
    bar = own::windows_bar::Main();
    Say("its tray has the icons again", Query(bar, kIconCount) >= 2, std::to_string(Query(bar, kIconCount)) + " icons");
    PostMessageW(appWindow, kDo, kStale, 0);
    Pump(500);
    names = Names(PillWindow());
    printf("     progress through an old ITaskbarList, whose taskbar is gone: pill %s, Windows' taskbar %.0f %%\n",
           Has(names, L"60 %") ? "60 %" : "nothing", double(Query(bar, kProgress)) * 100 / 0xFFFE);

    // A newer version starts.
    const DWORD before = PidOf(FindWindowW(own::kHostClass, nullptr));
    w = See(4000, [&] { Launch(L"PillBar.exe", arguments); });
    Say("an update takes over", w.noPill == 0 && w.none == 0 && PidOf(FindWindowW(own::kHostClass, nullptr)) != before,
        Times(w));
    Pump(300);
    names = Names(PillWindow());
    Say("tray icons after it", Has(names, L"Mail") && Has(names, L"Sync"), Joined(names));

    // The arrangement of monitors is told to have changed.
    w = See(1500, [] {
        for (int i = 0; i < 20; i++) PostMessageW(FindWindowW(own::kHostClass, nullptr), WM_DISPLAYCHANGE, 32, 0);
    });
    Say("WM_DISPLAYCHANGE, 20 times", w.noPill == 0, Times(w));

    // The pill's thread stops answering.
    w = See(9000, [] { PostMessageW(FindWindowW(own::kHostClass, nullptr), own::kMsgHang, 0, 0); });
    Say("the pill hangs", w.settled >= 0 && w.settled < 7000, Times(w));

    // Nothing changes.
    Pump(1500);
    HANDLE process = Bar();
    guard = Guard();
    printf("     pill:  %s\n     guard: %s\n", Memory(process).c_str(), Memory(guard).c_str());
    double cpu = CpuMs(process), guardCpu = CpuMs(guard);
    ULONGLONG cycles = Cycles(process), guardCycles = Cycles(guard);
    Sleep(DWORD(idleSeconds) * 1000);
    snprintf(text, sizeof(text), "%d s: pill %.1f ms (%.2f M cycles), guard %.1f ms (%.2f M cycles)", idleSeconds,
             CpuMs(process) - cpu, double(Cycles(process) - cycles) / 1e6, CpuMs(guard) - guardCpu,
             double(Cycles(guard) - guardCycles) / 1e6);
    Say("idle", true, text);
    printf("     pill:  %s\n", Memory(process).c_str());

    Launch(L"PillBar.exe", L"--stop");
    Pump(700);
    Say("Windows' taskbar is as the user had it", !Query(bar, kHides) && WindowsSeen() && Query(bar, kStrips) == 0,
        "strips left " + std::to_string(Query(bar, kStrips)));
    Hole(bar, arguments, 2, {0});

    // Stopped by the user.
    Launch(L"PillBar.exe", arguments);
    Pump(2500);
    w = See(1500, [] { Launch(L"PillBar.exe", L"--stop"); });
    Say("stopped", w.none == 0 && WindowsSeen() && !PillWindow() && !Guard(), Times(w));
    TerminateProcess(app, 0);
    TerminateProcess(windows, 0);
    printf("%d failed\n", g_failed);
    return g_failed;
}

}  // namespace

void WriteText(const std::wstring& path, const std::string& text) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD done;
    if (file == INVALID_HANDLE_VALUE) return;
    WriteFile(file, text.data(), DWORD(text.size()), &done, nullptr);
    CloseHandle(file);
}

// The settings the drills run with, in the shape the add-on and Bloom write them.
std::wstring Settings() {
    const std::wstring folder = std::wstring(g_pictures.begin(), g_pictures.end()) + L"/data";
    CreateDirectoryW(folder.c_str(), nullptr);
    auto write = [&](const wchar_t* name, const char* text) { WriteText(folder + name, text); };
    write(
        L"/values.json",
        R"({"island.enabled": false, "start.mode": "windows", "pill.theme": "dark", "usage.enabled": false, "folders.enabled": false})");
    write(L"/settings.json", R"({"accent": "rose"})");
    return folder;
}

// Two accounts with their marks, as Bloom writes them.
void UsageFile(const std::wstring& data) {
    WriteText(
        data + L"/a.svg",
        R"(<svg viewBox="0 0 24 24" xmlns="http://www.w3.org/2000/svg"><path fill="#D97757" d="M12 1l3 7 8 1-6 5 2 8-7-4-7 4 2-8-6-5 8-1z"/></svg>)");
    WriteText(
        data + L"/b.svg",
        R"(<svg viewBox="0 0 24 24" xmlns="http://www.w3.org/2000/svg"><circle cx="12" cy="12" r="9" fill="none" stroke="#3E9C7C" stroke-width="4"/></svg>)");
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    const long long now = (static_cast<long long>(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 10000000 - 11644473600;
    auto slashes = [](std::string s) {
        std::replace(s.begin(), s.end(), '\\', '/');
        return s;
    };
    const std::string at = slashes(g_pictures) + "/data/";
    auto account = [&](const char* id, const char* kind, const char* name, const char* icon, int week, int session) {
        const std::string n = std::to_string(now);
        return std::string(R"({"id":")") + id + R"(","kind":")" + kind + R"(","name":")" + name + R"(","icon":")" + at +
               icon + R"(","fetchedAt":)" + n +
               R"(,"everyMins":10,"limits":[{"key":"session","label":"5 h","mins":300,"used":)" +
               std::to_string(session) + R"(,"resetsAt":)" + std::to_string(now + 7200) +
               R"(},{"key":"week","label":"Week","mins":10080,"used":)" + std::to_string(week) + R"(,"resetsAt":)" +
               std::to_string(now + 200000) + "}]}";
    };
    WriteText(data + L"/ai-usage.json", R"({"v":1,"online":true,"show":"used","writtenAt":)" + std::to_string(now) +
                                            R"(,"accounts":[)" + account("a", "claude", "Claude", "a.svg", 48, 21) +
                                            "," + account("b", "chatgpt", "ChatGPT", "b.svg", 86, 64) + "]}");
}

// ---- pictures of every look and page
// ----------------------------------------------------------------------------------------

void MakeShortcut(const std::wstring& path, const wchar_t* target, const wchar_t* icon, int index) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)))
        return;
    link->SetPath(target);
    if (icon) link->SetIconLocation(icon, index);
    file->Save(path.c_str(), TRUE);
}

// The ID of a folder button's shortcut, as the add-on makes it from the folder's path.
std::wstring FolderId(const std::wstring& folder) {
    uint64_t hash = 14695981039346656037ull;
    for (wchar_t c : folder) hash = (hash ^ c) * 1099511628211ull;
    wchar_t text[48];
    swprintf_s(text, L"TaskbarFolders.%016llx", hash);
    return text;
}

// What a window shows, as Windows has it composed.
bool Save(HWND window, const std::string& name) {
    RECT r;
    if (!window || !GetWindowRect(window, &r)) return false;
    const int width = r.right - r.left, height = r.bottom - r.top;
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB}};
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ before = SelectObject(dc, bitmap);
    const bool printed = PrintWindow(window, dc, PW_RENDERFULLCONTENT);
    GdiFlush();
    const DWORD bytes = DWORD(width) * height * 4;
    BITMAPFILEHEADER head{0x4D42, DWORD(sizeof(head) + sizeof(BITMAPINFOHEADER)) + bytes, 0, 0,
                          sizeof(head) + sizeof(BITMAPINFOHEADER)};
    WriteText(
        std::wstring(g_pictures.begin(), g_pictures.end()) + L"/" + std::wstring(name.begin(), name.end()) + L".bmp",
        std::string(reinterpret_cast<char*>(&head), sizeof(head)) +
            std::string(reinterpret_cast<char*>(&info.bmiHeader), sizeof(info.bmiHeader)) +
            std::string(static_cast<char*>(bits), bytes));
    SelectObject(dc, before);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return printed;
}

HWND PageWindow() {
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"Xaml_WindowedPopupClass", nullptr));)
        if (IsWindowVisible(w)) return w;
    return nullptr;
}
HANDLE PageProcess() {
    HWND strip = FindWindowW(own::kPageClass, nullptr);
    return strip ? OpenProcess(PROCESS_ALL_ACCESS, FALSE, PidOf(strip)) : nullptr;
}

// The middle of the item with that name, in the pill's own coordinates.
LPARAM MiddleOf(HWND pill, const wchar_t* part) {
    ComPtr<IUIAutomation> uia;
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationCondition> all;
    ComPtr<IUIAutomationElementArray> found;
    int count = 0;
    CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
    uia->CreateTrueCondition(&all);
    if (FAILED(uia->ElementFromHandle(pill, &root)) || FAILED(root->FindAll(TreeScope_Children, all.Get(), &found)) ||
        !found)
        return -1;
    found->get_Length(&count);
    RECT window, r;
    GetWindowRect(pill, &window);
    for (int i = 0; i < count; i++) {
        ComPtr<IUIAutomationElement> e;
        BSTR name = nullptr;
        found->GetElement(i, &e);
        e->get_CurrentName(&name);
        const bool same = name && wcsstr(name, part);
        SysFreeString(name);
        if (!same) continue;
        e->get_CurrentBoundingRectangle(&r);
        return MAKELPARAM((r.left + r.right) / 2 - window.left, (r.top + r.bottom) / 2 - window.top);
    }
    return -1;
}

int Looks(std::wstring arguments) {
    if (!OwnDesktop()) return 1;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::wstring base(g_pictures.begin(), g_pictures.end());
    std::replace(base.begin(), base.end(), L'/', L'\\');  // the shell takes no other
    const std::wstring data = base + L"\\data", folders = data + L"\\folders", design = folders + L"\\Design";
    for (const std::wstring& f : {folders, design, folders + L"/.pins"}) CreateDirectoryW(f.c_str(), nullptr);
    MakeShortcut(design + L"/Notepad.lnk", L"C:\\Windows\\System32\\notepad.exe", nullptr, 0);
    MakeShortcut(design + L"/Paint.lnk", L"C:\\Windows\\System32\\charmap.exe", nullptr, 0);
    MakeShortcut(design + L"/Magnifier.lnk", L"C:\\Windows\\System32\\magnify.exe", nullptr, 0);
    MakeShortcut(folders + L"/.pins/Design.lnk", L"C:\\Windows\\explorer.exe", L"C:\\Windows\\System32\\imageres.dll",
                 107);
    UsageFile(data);
    arguments = arguments.substr(arguments.find(L"--no-launch"));
    arguments = L"--pin Microsoft.Windows.Explorer;Microsoft.WindowsCalculator_8wekyb3d8bbwe!App;" + FolderId(design) +
                L" " + arguments;

    HANDLE windows = Launch(L"drill.exe", L"--windows"), app = Launch(L"drill.exe", L"--app");
    Pump(700);
    HWND appWindow = FindWindowW(kAppClass, nullptr);
    std::string escaped;
    for (char c : std::string(folders.begin(), folders.end())) escaped += c == '\\' ? "\\\\" : std::string(1, c);
    for (const char* style : {"default", "dew"})
        for (const char* theme : {"dark", "light"}) {
            const std::string look = std::string(style) + "-" + theme;
            WriteText(
                data + L"/values.json",
                std::string(R"({"island.enabled":false,"pill.uiStyle":")") + style + R"(","pill.theme":")" + theme +
                    R"(","tray.clock":"timeDate","tray.hideVolume":false,"tray.hideNetwork":false,"tray.hideLanguageBar":false,)"
                    R"("folders.foldersPath":")" +
                    escaped + R"("})");
            Launch(L"PillBar.exe", arguments);
            Pump(1800);
            PostMessageW(appWindow, kDo, kSetProgress, 0);
            Pump(1200);
            HWND pill = PillWindow();
            Photo("pill-" + look);
            // The previews: the pointer rests on the app.
            const LPARAM onApp = MiddleOf(pill, L"drill");
            // No pointer is on this desktop, so Windows says at once that it left: the rest is told, not waited for.
            constexpr WPARAM kHoverTimer = 2;
            // Posted together, so that Windows' word comes after both.
            bool previews = false;
            for (int i = 0; i < 5 && !previews; i++) {
                PostMessageW(pill, WM_MOUSEMOVE, 0, onApp);
                PostMessageW(pill, WM_TIMER, kHoverTimer, 0);
                for (double end = Now() + 250; !previews && Now() < end; Sleep(1))
                    previews = FindWindowW(own::kPreviewClass, nullptr) != nullptr;
            }
            Pump(60);
            if (previews)
                CopyFileW((PictureFile() + L".preview.bmp").c_str(),
                          (base + L"/preview-" + std::wstring(look.begin(), look.end()) + L".bmp").c_str(), FALSE);
            Say(("previews, " + look).c_str(), previews, "");
            PostMessageW(pill, WM_MOUSELEAVE, 0, 0);
            Pump(500);
            struct {
                const char* page;
                const wchar_t* item;
                UINT down, up;
            } presses[] = {{"folder", L"Design", WM_LBUTTONDOWN, WM_LBUTTONUP},
                           {"folder-menu", L"Design", WM_RBUTTONDOWN, WM_RBUTTONUP},
                           {"app-menu", L"drill", WM_RBUTTONDOWN, WM_RBUTTONUP},
                           {"usage", L"Claude", WM_LBUTTONDOWN, WM_LBUTTONUP}};
            for (auto& p : presses) {
                const LPARAM middle = MiddleOf(pill, p.item);
                const double pressed = Now();
                PostMessageW(pill, p.down, 0, middle);
                PostMessageW(pill, p.up, 0, middle);
                HWND page = nullptr;
                while (!(page = PageWindow()) && Now() - pressed < 5000) Sleep(2);
                const double came = Now() - pressed;
                Pump(900);
                HANDLE process = PageProcess();
                RECT r{}, b{};
                if (page) GetWindowRect(page, &r);
                GetWindowRect(pill, &b);
                const bool saved = page && Save(page, std::string(p.page) + "-" + look);
                char text[300];
                snprintf(text, sizeof(text),
                         "after %.0f ms, %ld x %ld, middle %ld px off the button's, %ld px over the pill; %s", came,
                         r.right - r.left, r.bottom - r.top, (r.left + r.right) / 2 - (b.left + short(LOWORD(middle))),
                         b.top - r.bottom, process ? Memory(process).c_str() : "no process");
                Say((std::string(p.page) + ", " + look).c_str(), saved && middle != -1, text);
                // Escape closes it, and its process goes with it.
                if (page) {
                    EnumChildWindows(
                        FindWindowW(own::kPageClass, nullptr),
                        [](HWND w, LPARAM) -> BOOL {
                            PostMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
                            return TRUE;
                        },
                        0);
                    PostMessageW(page, WM_KEYDOWN, VK_ESCAPE, 0);
                }
                const bool gone = process && WaitForSingleObject(process, 3000) == WAIT_OBJECT_0;
                if (!gone && process) TerminateProcess(process, 0);
                Say("  and its process is gone after it", gone, "");
                Pump(200);
            }
            Launch(L"PillBar.exe", L"--stop");
            Pump(900);
        }
    TerminateProcess(app, 0);
    TerminateProcess(windows, 0);
    return g_failed;
}

// ---- settings that change while the pill runs
// ------------------------------------------------------------------------------------

int Changes(const std::wstring& arguments) {
    if (!OwnDesktop()) return 1;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    timeBeginPeriod(1);
    HANDLE windows = Launch(L"drill.exe", L"--windows");
    const std::wstring folder = std::wstring(g_pictures.begin(), g_pictures.end()) + L"/data",
                       file = folder + L"/values.json";
    WriteText(folder + L"/prefs.json", "{}");
    Pump(700);
    Launch(L"PillBar.exe", arguments);
    Pump(3000);
    std::string before = own::ReadFileText(file);
    auto change = [&](const char* what, const std::string& more, bool anew) {
        const DWORD old = PidOf(FindWindowW(own::kHostClass, nullptr));
        std::string text = before;
        text.insert(text.rfind('}'), more);
        Watch w = See(3000, [&] { WriteText(file, text); });
        const bool other = PidOf(FindWindowW(own::kHostClass, nullptr)) != old;
        Say(what, other == anew && PillWindow() && w.none < 5 && w.noPill < 5, Times(w));
    };
    change("a key without a meaning here: nothing moves", R"(, "search.hidden": true)", false);
    change("the look: a new instance takes over", R"(, "pill.uiStyle": "dew")", true);
    RECT was, now;
    GetWindowRect(PillWindow(), &was);
    change("the height: a new instance takes over", R"(, "pill.uiStyle": "dew", "size.taskbarHeight": 72)", true);
    GetWindowRect(PillWindow(), &now);
    Say("the pill is higher", now.bottom - now.top > was.bottom - was.top,
        std::to_string(was.bottom - was.top) + " px, then " + std::to_string(now.bottom - now.top));
    UsageFile(folder);
    const std::string off = R"("usage.enabled": false)";
    before.replace(before.find(off), off.size(), R"("usage.enabled": true)");
    change("the usage meter comes on: a new instance", "", true);
    const auto both = Names(PillWindow());
    WriteText(folder + L"/prefs.json", R"({"usageHidden": ["a"]})");
    Pump(2500);
    const auto one = Names(PillWindow());
    Say("an account taken off is not on it", Has(both, L"Claude") && !Has(one, L"Claude") && Has(one, L"ChatGPT"),
        Joined(one));
    Launch(L"PillBar.exe", L"--stop");
    Pump(900);
    Say("stopped", WindowsSeen() && !PillWindow(), "");
    TerminateProcess(windows, 0);
    return g_failed;
}

// ---- the add-on's host with this taskbar as its stand-in (host/standin.h)
// -----------------------------------------------------

constexpr wchar_t kHostProgram[] = L"StandInDrillHost.exe";  // built by drill/host.sh, under names of its own
constexpr wchar_t kBloomProgram[] = L"Bloom.exe";            // this program under the name the host asks for
constexpr DWORD kNoSymbolFiles = 14;                         // addon::kExitDownload

DWORD ExitOf(HANDLE process, DWORD ms) {
    DWORD code = STILL_ACTIVE;
    if (WaitForSingleObject(process, ms) == WAIT_OBJECT_0) GetExitCodeProcess(process, &code);
    return code;
}
template <class Done>
double Until(double ms, Done done) {
    const double start = Now();
    while (!done()) {
        if (Now() - start > ms) return -1;
        Pump(10);
    }
    return Now() - start;
}
std::string Took(double ms) {
    return ms < 0 ? "not within the time given" : "after " + std::to_string(int(ms)) + " ms";
}

int HostDrill() {
    if (!OwnDesktop()) return 1;
    std::wstring local(g_pictures.begin(), g_pictures.end());
    std::replace(local.begin(), local.end(), L'/', L'\\');
    local += L"\\bloom";
    for (const wchar_t* folder : {L"", L"\\addons", L"\\addons\\pill-taskbar"})
        CreateDirectoryW((local + folder).c_str(), nullptr);
    WriteText(local + L"\\addons\\pill-taskbar\\values.json",
              R"({"island.enabled": false, "start.mode": "windows", "usage.enabled": false})");
    WriteText(local + L"\\addons\\pill-taskbar\\settings.json", R"({"accent": "rose"})");
    const std::wstring state = local + L"\\addons\\stand-in-drill\\host-state.json";
    auto says = [&](const char* what) { return own::ReadFileText(state).find(what) != std::string::npos; };
    CopyFileW((g_folder + L"drill.exe").c_str(), (g_folder + kBloomProgram).c_str(), FALSE);

    HANDLE windows = Launch(L"drill.exe", L"--windows");
    HANDLE bloom = Launch(kBloomProgram, L"--bloom");
    auto serve = [&](HANDLE of, const wchar_t* more) {
        return Launch(kHostProgram, L"--serve " + std::to_wstring(GetProcessId(of)) + L" --bloom-local \"" + local +
                                        L"\" --mod none --no-download --no-windhawk-cache --log " + more);
    };
    auto onlyPill = [] { return PillWindow() && !WindowsSeen(); };
    auto onlyWindows = [] { return !PillWindow() && !CopySeen() && WindowsSeen(); };
    auto runs = [](HANDLE p) { return p && WaitForSingleObject(p, 0) == WAIT_TIMEOUT; };

    // A stand-in's taskbar counts as built once its process is this old (kExplorerReadyMaxMs in host/taskbar.h).
    constexpr double kReady = 25000;
    HANDLE host = serve(bloom, L"");
    DWORD code = ExitOf(host, DWORD(kReady));
    Say("without the switch: no stand-in", code == kNoSymbolFiles && onlyWindows() && says("\"failed\""),
        "exit code " + std::to_string(code));

    host = serve(bloom, L"--stand-in");
    double took = Until(kReady, onlyPill);
    Pump(300);
    Say("with it: the stand-in comes", took >= 0 && runs(host) && says("\"running\"") && says("\"standIn\""),
        Took(took));
    HANDLE first = Bar();
    PROCESS_MEMORY_COUNTERS_EX memory{};
    Pump(2000);
    GetProcessMemoryInfo(host, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
    const ULONGLONG cycles = Cycles(host);
    Pump(5000);
    Say("the host sleeps meanwhile", true,
        std::to_string(double(Cycles(host) - cycles) / 1e6) + " M cycles in 5 s, private " +
            std::to_string(double(memory.PrivateUsage) / 1048576) + " MB");

    Watch w = See(2500, [&] { TerminateProcess(first, 1); });
    Say("the stand-in is killed: its guard mends it", onlyPill() && runs(host) && says("\"standIn\"") && w.none < 5,
        Times(w));

    HANDLE another = serve(bloom, L"--stand-in");
    code = ExitOf(another, 5000);
    Say("a second host hands over to the first", code == 0 && runs(host) && onlyPill(),
        "exit code " + std::to_string(code));

    TerminateProcess(bloom, 0);
    Pump(3000);
    bloom = Launch(kBloomProgram, L"--bloom");
    code = ExitOf(serve(bloom, L"--stand-in"), 5000);
    Pump(9000);
    Say("Bloom starts anew: it stays", code == 0 && runs(host) && onlyPill(), "");

    Launch(kHostProgram, L"--stop");
    code = ExitOf(host, 6000);
    took = Until(1500, onlyWindows);
    Say("the host is stopped: Windows' own is back", code == 0 && took >= 0 && says("\"stopped\""),
        "exit code " + std::to_string(code));

    host = serve(bloom, L"--stand-in");
    Until(kReady, [&] { return own::ReadFileText(state).find("\"failed\"") != std::string::npos; });
    Launch(kHostProgram, L"--stop");
    code = ExitOf(host, 8000);
    Pump(1500);
    Say("stopped while the stand-in is on its way", code == 0 && onlyWindows(), "exit code " + std::to_string(code));

    host = serve(bloom, L"--stand-in");
    took = Until(kReady, onlyPill);
    Pump(500);
    HANDLE bar = Bar(), guard = Guard();
    TerminateProcess(guard, 1);
    TerminateProcess(bar, 1);
    code = ExitOf(host, 15000);
    Say("both killed at once: not started over and over", code == kNoSymbolFiles && PointerBringsWindowsBar(),
        Took(took) + ", exit code " + std::to_string(code));

    host = serve(bloom, L"--stand-in");
    took = Until(kReady, onlyPill);
    Pump(500);
    TerminateProcess(host, 1);
    Pump(1000);
    const bool stays = onlyPill();
    host = serve(bloom, L"");
    code = ExitOf(host, DWORD(kReady));
    Say("the host is killed: the next one ends it", stays && code == kNoSymbolFiles && Until(1500, onlyWindows) >= 0,
        "exit code " + std::to_string(code));

    host = serve(bloom, L"--stand-in");
    took = Until(kReady, onlyPill);
    TerminateProcess(bloom, 0);
    const double left = Now();
    code = ExitOf(host, 14000);
    Say("Bloom ends: Windows' own is back", took >= 0 && code == 0 && Until(1500, onlyWindows) >= 0,
        "after " + std::to_string(int(Now() - left)) + " ms");
    TerminateProcess(windows, 0);
    return g_failed;
}

// ---- the island a hidden pill leaves at its edge
// --------------------------------------------------------------------------------

int IslandDrill(const std::wstring& arguments) {
    if (!OwnDesktop()) return 1;
    timeBeginPeriod(1);
    const std::wstring data = std::wstring(g_pictures.begin(), g_pictures.end()) + L"/data";
    UsageFile(data);
    HANDLE windows = Launch(L"drill.exe", L"--windows");
    Pump(700);
    auto island = [] {
        HWND w = FindWindowW(own::kIslandClass, nullptr);
        return w && IsWindowVisible(w) ? w : nullptr;
    };
    struct {
        const char* name;
        const char* settings;
        bool top;
    } looks[] = {{"black", R"(, "island.reveal": "hover")", false},
                 {"white", R"(, "island.color": "white", "island.reveal": "click", "usage.logoColor": "mono")", false},
                 {"top", R"(, "pill.edge": "top")", true}};
    for (auto& look : looks) {
        WriteText(data + L"/values.json",
                  std::string(R"({"island.enabled": true, "start.mode": "windows", "folders.enabled": false)") +
                      look.settings + "}");
        Launch(L"PillBar.exe", arguments);
        Pump(3000);
        HWND w = island();
        RECT r{};
        MONITORINFO info{sizeof(info)};
        if (w) GetWindowRect(w, &r);
        GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &info);
        const RECT& m = info.rcMonitor;
        const bool placed = std::abs((r.left + r.right) - (m.left + m.right)) <= 1 &&
                            (look.top ? r.top == m.top : r.bottom == m.bottom);
        Say((std::string("island, ") + look.name).c_str(), w && placed && !PillWindow() && !WindowsSeen(),
            std::to_string(r.right - r.left) + " x " + std::to_string(r.bottom - r.top));
        CopyFileW((PictureFile() + L".island.bmp").c_str(),
                  (std::wstring(g_pictures.begin(), g_pictures.end()) + L"/island-" +
                   std::wstring(look.name, look.name + strlen(look.name)) + L".bmp")
                      .c_str(),
                  FALSE);
        HANDLE process = Bar();
        std::string idle;
        for (int i = 0; i < 4; i++) {
            const ULONGLONG cycles = Cycles(process);
            Sleep(3000);
            idle += (i ? ", " : "") + std::to_string(double(Cycles(process) - cycles) / 1e6).substr(0, 4);
        }
        Say("  idle, 4 times 3 s", true, idle + " M cycles, " + Memory(process));
        const bool click = strstr(look.settings, "click") != nullptr;
        PostMessageW(w, WM_MOUSEMOVE, 0, MAKELPARAM(20, 10));
        if (click) {
            Pump(400);
            Say("  the pointer alone does not bring the pill", !PillWindow(), "");
            PostMessageW(w, WM_LBUTTONUP, 0, MAKELPARAM(20, 10));
        }
        double took = Until(1000, [&] { return PillWindow() && !island(); });
        Say(click ? "  a press brings it" : "  the pointer brings it", took >= 0, Took(took));
        Pump(500);
        PostMessageW(PillWindow(), WM_MOUSELEAVE, 0, 0);
        took = Until(2500, [&] { return !PillWindow() && island(); });
        Say("  and the island comes back", took >= 0, Took(took));
        Launch(L"PillBar.exe", L"--stop");
        Pump(900);
        Say("  stopped", !island() && WindowsSeen(), "");
    }
    TerminateProcess(windows, 0);
    return g_failed;
}

int main(int argc, char** argv) {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_folder = path;
    g_folder.resize(g_folder.rfind(L'\\') + 1);
    const std::string first = argc > 1 ? argv[1] : ".";
    if (first == "--windows") return PlayWindows();
    if (first == "--app") return PlayApp();
    if (first == "--bloom") return Sleep(INFINITE), 0;
    g_pictures = first;
    std::wstring more =
        L"--pin Microsoft.Windows.Explorer;Microsoft.WindowsCalculator_8wekyb3d8bbwe!App --no-launch --data \"" +
        Settings() + L"\" --picture \"" + PictureFile() + L"\"";
    for (int i = 3; i < argc; i++) more += L" " + std::wstring(argv[i], argv[i] + strlen(argv[i]));
    const std::string second = argc > 2 ? argv[2] : "20";
    return second[0] >= '0' && second[0] <= '9' ? Drive(atoi(second.c_str()), more)
           : second == "soak"                   ? Soak(25, more)
           : second == "hide"                   ? Hide(5, more)
           : second == "looks"                  ? Looks(more)
           : second == "host"                   ? HostDrill()
           : second == "island"                 ? IslandDrill(more)
           : second == "settings"               ? Changes(more)
           : second == "hole"                   ? HoleAlone(3, more)
                                                : Look(second, more);
}
