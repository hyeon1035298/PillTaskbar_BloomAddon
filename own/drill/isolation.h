// SPDX-License-Identifier: GPL-3.0-only
// Only the drill builds with this header. The desktop, job and scratch directory
// have the same per-run name. No desktop or process discovery outside the run.
#pragma once

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "names.h"

namespace drill {

constexpr wchar_t kPrefix[] = L"PillTaskbar.Drill.";
constexpr wchar_t kChild[] = L"PillDrillChild.exe";
constexpr wchar_t kLaunches[] = L"PillDrill.GuardLaunches";
constexpr ULONG_PTR kAppBar = 0x44524241;
constexpr ULONG_PTR kSetWork = 0x44525741;
constexpr wchar_t kWorkTop[] = L"Drill.WorkTop", kWorkRight[] = L"Drill.WorkRight";
constexpr wchar_t kZoomWindow[] = L"Drill.Zoomed", kZoomCount[] = L"Drill.ZoomCount";
constexpr UINT kResizeZoom = WM_APP + 242;
constexpr wchar_t kFailWorkRead[] = L"Drill.FailWorkRead";
constexpr wchar_t kNoLongerPrimary[] = L"Drill.NotPrimary";
constexpr wchar_t kMissTray[] = L"Drill.MissTray";
constexpr wchar_t kSilentRemove[] = L"Drill.SilentRemove";
constexpr wchar_t kRefuseNew[] = L"Drill.RefuseNew";
struct Request {
    DWORD message;
    APPBARDATA data;
};
constexpr UINT kRead = WM_APP + 210, kChange = WM_APP + 211;
enum Read : WPARAM {
    kFlags,
    kRegistered,
    kReserved,
    kRequests,
    kBroken,
    kHideRequests,
    kWorkWrites,
    kPlacements,
    kUnanswered,
    kHeight
};
constexpr LPARAM kItemPoint = 0x4452494C;
constexpr LPARAM kFolderItem = 0x44524C46;              // the local folder with this number, from the start of the bar
constexpr wchar_t kCrowd[] = L"Drill.Crowd";            // on the driver's own app windows: their arrival on the bar
constexpr wchar_t kOpenFolder[] = L"Drill.OpenFolder";  // the ticket that only the page of an open folder has
constexpr LPARAM kWindowItem = 0x44524957;              // the button of the app that has this window of the driver
// On those windows: when each was used last, and how often it was brought to the front.
constexpr wchar_t kRank[] = L"Drill.Rank", kFronted[] = L"Drill.Fronted";
// Two corners of the plate that shows where a window would go, while there is one.
constexpr wchar_t kPlateFrom[] = L"Drill.PlateFrom", kPlateTo[] = L"Drill.PlateTo";
constexpr LPARAM kUseTrayItem = 0x44524954, kTrayCount = 0x44524354;
// On the fake tray: the window in front, and the point where the left mouse button is down.
constexpr wchar_t kInFront[] = L"Drill.InFront", kPress[] = L"Drill.Press";
constexpr LPARAM kFocusItem = 0x44524649, kFocused = 0x44524644;  // answers 1 for yes and 2 for no; 1 + the item
constexpr int kNative = 10, kNotOffered = 11, kInvalid = 12;
enum Change : WPARAM {
    kSecondary,
    kTop,
    kOtherBit,
    kReveal,
    kRetract,
    kLayout,
    kStall,
    kCutout,
    kStayFixed,
    kTopGap,
    kRightGap,
    kRejectWork,
    kExternalHide,
    kZoomApp
};
constexpr wchar_t kSeed[] = L"Drill.A;Drill.B;Drill.C";

struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    Handle& operator=(Handle other) noexcept {
        std::swap(value, other.value);
        return *this;
    }
    ~Handle() {
        if (value) CloseHandle(value);
    }
    bool Running() const { return value && WaitForSingleObject(value, 0) == WAIT_TIMEOUT; }
    DWORD Pid() const { return value ? GetProcessId(value) : 0; }
};

inline Handle job;
inline std::wstring desktop, root;
inline std::wstring Local() {
    return root + L"\\Bloom";
}
inline std::wstring Data() {
    return Local() + L"\\addons\\pill-taskbar";
}
inline std::wstring JobName() {
    return L"Local\\" + desktop;
}

inline std::wstring Name(HDESK desk) {
    wchar_t name[128]{};
    DWORD needed;
    return desk && GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name), &needed) ? name : L"";
}

inline std::wstring Here() {
    return Name(GetThreadDesktop(GetCurrentThreadId()));
}

inline bool Hidden(const std::wstring& expected) {
    if (expected.empty() || Here() != expected || !_wcsicmp(expected.c_str(), own::kDesktop)) return false;
    HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input) return false;
    const auto name = Name(input);
    CloseDesktop(input);
    return !name.empty() && _wcsicmp(name.c_str(), expected.c_str()) != 0;
}

inline bool Belongs(HANDLE process) {
    BOOL member = FALSE;
    return process && job.value && IsProcessInJob(process, job.value, &member) && member;
}

// Only open PIDs obtained inside this job, and check the handle too in case of PID reuse.
inline bool Member(DWORD pid) {
    struct List {
        DWORD assigned, count;
        ULONG_PTR ids[64];
    } list{};
    if (!pid || !job.value ||
        !QueryInformationJobObject(job.value, JobObjectBasicProcessIdList, &list, sizeof(list), nullptr))
        return false;
    return std::find(list.ids, list.ids + list.count, pid) != list.ids + list.count;
}

inline HANDLE Open(DWORD rights, BOOL inherit, DWORD pid) {
    if (!Member(pid)) return nullptr;
    HANDLE p = OpenProcess(rights | PROCESS_QUERY_LIMITED_INFORMATION, inherit, pid);
    if (Belongs(p)) return p;
    if (p) CloseHandle(p);
    return nullptr;
}

inline DWORD Pid(HWND window) {
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    return pid;
}

inline HWND Find(const wchar_t* cls, const wchar_t* title = nullptr) {
    HWND window = FindWindowW(cls, title);
    return Member(Pid(window)) ? window : nullptr;
}

inline std::wstring Folder() {
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!n || n >= ARRAYSIZE(path)) return {};
    const std::wstring file(path, n);
    return file.substr(0, file.rfind(L'\\') + 1);
}

inline bool Join() {
    desktop = Here();
    if (!desktop.starts_with(kPrefix) || !Hidden(desktop)) return false;
    job = Handle(OpenJobObjectW(JOB_OBJECT_QUERY, FALSE, JobName().c_str()));
    if (!Belongs(GetCurrentProcess())) return false;
    wchar_t dir[MAX_PATH];
    DWORD n = GetCurrentDirectoryW(ARRAYSIZE(dir), dir);
    if (!n || n >= ARRAYSIZE(dir)) return false;
    root = dir;
    const DWORD flags = GetFileAttributesW(root.c_str());
    return root.ends_with(L"\\" + desktop) &&
           (flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
}

// All roles run this build's helper. The synthetic first word identifies the
// entry point without adding a switch to the command lines parsed by Bar and Guard.
inline Handle Spawn(const wchar_t* role, const std::wstring& args, bool first = false) {
    const std::wstring folder = Folder();
    if (folder.empty() || !Hidden(desktop) || !job.value) return {};
    const std::wstring_view name(role);
    const bool groups =
        name == L"DrillBar" && GetPropW(Find(own::kTrayClass, L"Drill.Windows"), L"Drill.PinSource") == HANDLE(5);
    const std::wstring exe = folder + (name == L"DrillExpiry" ? L"BloomWidget.exe"
                                       : groups               ? own::kPillProgram
                                       : name == L"PillPages" ? own::kPagesProgram
                                                              : kChild);
    if (GetFileAttributesW(exe.c_str()) & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return {};
    std::wstring line = std::wstring(role) + L" " + args;
    STARTUPINFOW si{sizeof(si)};
    si.lpDesktop = desktop.data();
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                        root.c_str(), &si, &pi))
        return {};
    Handle process(pi.hProcess), thread(pi.hThread);
    if ((first && !AssignProcessToJobObject(job.value, process.value)) || !Belongs(process.value) ||
        ResumeThread(thread.value) == DWORD(-1)) {
        TerminateProcess(process.value, 1);  // our still-suspended child
        return {};
    }
    return process;
}

inline std::wstring Arguments(DWORD owner) {
    return L"--owner " + std::to_wstring(owner) + L" --bloom-local \"" + Local() + L"\" --data \"" + Data() +
           L"\" --no-launch --no-ask --no-glass --pin \"" + kSeed + L"\" --picture \"" + root + L"\\pill.bmp\"";
}

}  // namespace drill

#ifdef PILL_DRILL_CHILD
// Compile-time boundaries for the small set of production translation units
// linked into the helper. A missing fixture must fail, never read the profile.
namespace drill {

[[noreturn]] inline void Forbidden(PCWSTR value = nullptr,
                                   std::source_location caller = std::source_location::current()) {
    // Children have no inherited console. Leave the failing call in the run's private directory.
    if (!root.empty()) {
        if (auto* file = _wfopen((root + L"\\forbidden.log").c_str(), L"ab")) {
            fprintf(file, "forbidden: %s:%u value=%ls\n", caller.function_name(), caller.line(), value ? value : L"-");
            fclose(file);
        }
    }
    ExitProcess(91);
}

inline LSTATUS NoRegistry(HKEY root,
                          LPCWSTR key,
                          LPCWSTR value,
                          DWORD flags,
                          LPDWORD,
                          PVOID,
                          LPDWORD,
                          std::source_location caller = std::source_location::current()) {
    if (root == HKEY_CURRENT_USER && key && value && flags == RRF_RT_REG_DWORD) {
        if (!wcscmp(key, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced")) {
            if (!wcscmp(value, L"TaskbarSd")) return ERROR_SUCCESS;  // DesktopCorner starts with zero.
            if (!wcscmp(value, L"ShowSecondsInSystemClock") || !wcscmp(value, L"ShowTaskViewButton") ||
                !wcscmp(value, L"TaskbarDa"))
                return ERROR_FILE_NOT_FOUND;
        }
        if ((!wcscmp(key, L"Software\\Microsoft\\Windows\\CurrentVersion\\Search") &&
             !wcscmp(value, L"SearchboxTaskbarMode")) ||
            (!wcscmp(key, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize") &&
             !wcscmp(value, L"EnableTransparency")))
            return ERROR_FILE_NOT_FOUND;
    }
    Forbidden(value, caller);
}

inline std::wstring PrivateName(const wchar_t* name) {
    if (desktop.empty() || !name || !std::wstring_view(name).starts_with(L"Local\\PillTaskbar.Own.")) Forbidden();
    return JobName() + L"." + (name + 6);
}

inline HWINEVENTHOOK
Watch(DWORD first, DWORD last, HMODULE module, WINEVENTPROC callback, DWORD pid, DWORD tid, DWORD flags) {
    if (!tid || !Member(pid) || module || flags != WINEVENT_OUTOFCONTEXT) return nullptr;
    return SetWinEventHook(first, last, module, callback, pid, tid, flags);
}

// Only a waiting page from the same build may inherit the request pipe. Keep
// XAML on the private desktop even if the parent has no inheritable desktop handle.
inline BOOL SpawnPage(PCWSTR path,
                      PWSTR line,
                      LPSECURITY_ATTRIBUTES,
                      LPSECURITY_ATTRIBUTES,
                      BOOL inherit,
                      DWORD flags,
                      LPVOID,
                      PCWSTR,
                      STARTUPINFOW* startup,
                      PROCESS_INFORMATION* child) {
    const auto page = Folder() + own::kPagesProgram;
    if (!Hidden(desktop) || !Belongs(GetCurrentProcess()) || !inherit || path != page ||
        !std::wstring_view(line).starts_with(L"\"" + page + L"\" --wait ") ||
        (GetFileAttributesW(path) & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        Forbidden();
    const auto tray = Find(own::kTrayClass, L"Drill.Windows");
    if (RemovePropW(tray, L"Drill.SlowPrepare")) Sleep(320);
    startup->lpDesktop = desktop.data();
    if (!CreateProcessW(path, line, nullptr, nullptr, TRUE, flags, nullptr, root.c_str(), startup, child)) return FALSE;
    SetPropW(tray, L"Drill.SparePid", HANDLE(UINT_PTR(child->dwProcessId)));
    SetPropW(tray, L"Drill.SpareAt", HANDLE(GetTickCount64()));
    return TRUE;
}

inline HWND Lookup(HWND parent,
                   HWND after,
                   LPCWSTR cls,
                   LPCWSTR title,
                   std::source_location caller = std::source_location::current()) {
    HWND found = FindWindowExW(parent, after, cls, title);
    if (found && !parent && !title && cls && !IS_INTRESOURCE(cls) && !wcscmp(cls, own::kTrayClass)) {
        const HANDLE miss = GetPropW(found, kMissTray);
        if (miss == HANDLE(1) || (miss == HANDLE(2) && std::string_view(caller.function_name()).contains("::Find(")))
            return nullptr;
    }
    return found;
}

// Room's registrations go directly to the fake shell, never through Shell32.
// ABM_QUERYPOS accepts the original rectangle; ABM_SETPOS records the final one.
inline UINT_PTR Reserve(DWORD message, APPBARDATA* data) {
    HWND tray = Find(own::kTrayClass, L"Drill.Windows");
    if (!tray || !data || Pid(data->hWnd) != GetCurrentProcessId()) return 0;
    Request request{message, *data};
    COPYDATASTRUCT packet{kAppBar, sizeof(request), &request};
    DWORD_PTR reply = 0;
    return SendMessageTimeoutW(tray, WM_COPYDATA, WPARAM(data->hWnd), LPARAM(&packet),
                               SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 500, &reply)
               ? reply
               : 0;
}

// A private desktop does NOT isolate SPI_SETWORKAREA. Never import a real SPI setter in the
// test helper. Only the display geometry comes from Windows; the fake tray owns both insets.
inline BOOL MonitorInfo(HMONITOR monitor, LPMONITORINFO info) {
    if (!GetMonitorInfoW(monitor, info)) return FALSE;
    info->rcWork = info->rcMonitor;
    if (info->dwFlags & MONITORINFOF_PRIMARY) {
        if (HWND tray = Find(own::kTrayClass, L"Drill.Windows")) {
            if (GetPropW(tray, kFailWorkRead)) return FALSE;
            if (GetPropW(tray, kNoLongerPrimary)) info->dwFlags &= ~DWORD(MONITORINFOF_PRIMARY);
            info->rcWork.top += LONG(UINT_PTR(GetPropW(tray, kWorkTop)));
            info->rcWork.right -= LONG(UINT_PTR(GetPropW(tray, kWorkRight)));
        }
    }
    return TRUE;
}

// Only a window of the driver comes to the front, and only in what the driver reads.
inline BOOL ToFront(HWND window, std::source_location caller = std::source_location::current()) {
    if (!GetPropW(window, kCrowd)) Forbidden(nullptr, caller);
    return SetPropW(window, kFronted, HANDLE(UINT_PTR(GetPropW(window, kFronted)) + 1));
}

inline HWND InFront() {
    return HWND(GetPropW(Find(own::kTrayClass, L"Drill.Windows"), kInFront));
}

inline SHORT Held(int key) {
    return key == VK_LBUTTON && GetPropW(Find(own::kTrayClass, L"Drill.Windows"), kPress) ? SHORT(0x8000) : SHORT(0);
}

// Known only while the button is down.
inline BOOL Pointer(POINT* at) {
    const auto press = UINT_PTR(GetPropW(Find(own::kTrayClass, L"Drill.Windows"), kPress));
    *at = {short(LOWORD(press)), short(HIWORD(press))};
    return press != 0;
}

// The driver sends edge moves and leaves explicitly. Asking Windows to track
// the physical cursor would immediately cancel a synthetic edge dwell.
inline BOOL Track(LPTRACKMOUSEEVENT event) {
    wchar_t name[64];
    if (event->dwFlags == TME_LEAVE && GetClassNameW(event->hwndTrack, name, ARRAYSIZE(name)) &&
        !wcscmp(name, own::kEdgeClass))
        return TRUE;
    return TrackMouseEvent(event);
}

inline BOOL Parameters(UINT action, UINT param, PVOID value, UINT flags) {
    if (action == SPI_GETCLIENTAREAANIMATION || action == SPI_GETMOUSEHOVERTIME || action == SPI_GETHIGHCONTRAST)
        return FALSE;
    if (action != SPI_SETWORKAREA || param || !value || flags) Forbidden();
    if (!AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        Forbidden();
    HWND tray = Find(own::kTrayClass, L"Drill.Windows");
    COPYDATASTRUCT packet{kSetWork, sizeof(RECT), value};
    DWORD_PTR reply = 0;
    return tray &&
           SendMessageTimeoutW(tray, WM_COPYDATA, GetCurrentProcessId(), LPARAM(&packet),
                               SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 500, &reply) &&
           reply;
}

// No real setting-change messages. The private fixture handles its own request and
// moves only its own fake maximized window, on this job's hidden desktop.
inline BOOL TellRoom(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message != WM_SETTINGCHANGE || w != SPI_SETWORKAREA || l || !Member(Pid(window)) ||
        !GetPropW(window, kZoomWindow))
        Forbidden();
    return PostMessageW(window, kResizeZoom, 0, 0);
}

inline BOOL TestLayer(HWND window,
                      HDC target,
                      POINT* at,
                      SIZE* size,
                      HDC bits,
                      POINT* from,
                      COLORREF key,
                      BLENDFUNCTION* blend,
                      DWORD flags) {
    if (HWND tray = Find(own::kTrayClass, L"Drill.Windows")) {
        if (GetPropW(tray, L"Drill.RejectFrame")) {
            SetPropW(tray, L"Drill.FrameFailed", HANDLE(1));
            return FALSE;
        }
    }
    return UpdateLayeredWindow(window, target, at, size, bits, from, key, blend, flags);
}

}  // namespace drill

#define OpenProcess drill::Open
#define DRILL_SHELL drill::kChild
#define CreateProcessW drill::SpawnPage
#define UpdateLayeredWindow drill::TestLayer
#define SetWinEventHook drill::Watch
#define SHAppBarMessage drill::Reserve
#define FindWindowExW drill::Lookup
#define GetMonitorInfoW drill::MonitorInfo
#define TrackMouseEvent drill::Track
#define SystemParametersInfoW drill::Parameters
#define SystemParametersInfoA drill::Parameters
#define CreateMutexW(a, b, n) CreateMutexW(a, b, drill::PrivateName(n).c_str())
#define CreateEventW(a, b, c, n) CreateEventW(a, b, c, (n) ? drill::PrivateName(n).c_str() : nullptr)
#define OpenEventW(a, b, n) OpenEventW(a, b, drill::PrivateName(n).c_str())
#define CreateWaitableTimerW(a, b, n) CreateWaitableTimerW(a, b, drill::PrivateName(n).c_str())
#define OpenWaitableTimerW(a, b, n) OpenWaitableTimerW(a, b, drill::PrivateName(n).c_str())
#define CreateFileMappingW(a, b, c, d, e, n) CreateFileMappingW(a, b, c, d, e, drill::PrivateName(n).c_str())
#define OpenFileMappingW(a, b, n) OpenFileMappingW(a, b, drill::PrivateName(n).c_str())
#define SHGetKnownFolderPath(...) (drill::Forbidden(), E_FAIL)
#define RegGetValueW drill::NoRegistry
#define ShellExecuteExW(...) (drill::Forbidden(), FALSE)
#define SendNotifyMessageW drill::TellRoom
#define SetForegroundWindow drill::ToFront
#define AllowSetForegroundWindow(pid) ((void)(pid))
#define GetForegroundWindow drill::InFront
#define GetShellWindow() drill::Find(own::kTrayClass, L"Drill.Windows")
#define GetAsyncKeyState drill::Held
#define GetCursorPos drill::Pointer
#define MessageBeep(...) (drill::Forbidden(), FALSE)
#endif
