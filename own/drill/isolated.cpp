// SPDX-License-Identifier: GPL-3.0-only
// Build with own/drill/isolated.sh. Run ONLY under offstage.exe:
//   drill.exe <existing local scratch folder> <suite>|all --no-launch
// A fresh inner desktop and job keep concurrent offstage runs apart. Only the
// test helper and this build's page helper are launched. No live fallback.
#include "isolation.h"
#include "access.h"
#include "app_menu.h"
#include "folder_drag.h"
#include "guard.h"
#include "popups.h"

namespace drill {
constexpr wchar_t kCompat[] = L"Drill.Compatibility", kWatcher[] = L"Drill.Recovery";
constexpr wchar_t kRelease[] = L"Drill.Release";
constexpr wchar_t kSync[] = L"PillTaskbar.Own.Drill.Sync", kArm[] = L"PillTaskbar.Own.Drill.Arm";
}  // namespace drill

#ifdef PILL_DRILL_CHILD
#include "child.h"

namespace drill {

int TrayClient(const std::vector<std::wstring>& args) {
    if (!Join() || args.size() != 2 || args[1] != L"--no-launch" || !Find(own::kTrayClass, L"Drill.Windows"))
        return own::kRefused;
    const auto memory = own::popups::kWidgets[2];
    for (auto cls : {L"Drill.NotifyClient", memory.widget, memory.strip}) {
        WNDCLASSW type{};
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpfnWndProc = DefWindowProcW;
        type.lpszClassName = cls;
        if (!RegisterClassW(&type) || !CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls, L"PrivateExpiry",
                                                       WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, type.hInstance, nullptr))
            return own::kFailed;
    }
    const HWND owner = Find(memory.widget), strip = Find(memory.strip);
    if (!owner || !strip || !SetPropW(owner, L"Bloom.Widget.Ready", HANDLE(1))) return own::kFailed;
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.hwnd == owner && msg.message == WM_APP + 51 && LOWORD(msg.lParam) == NIN_SELECT) {
            if (GetPropW(strip, L"Drill.Loading")) Sleep(320);
            SetWindowPos(strip, nullptr, short(LOWORD(msg.wParam)), short(HIWORD(msg.wParam)), 1, 1,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            own::popups::Publish(strip, GetPropW(strip, own::popups::kOpen) ? nullptr : owner);
            RemovePropW(strip, L"Drill.Loading");
        } else if (msg.hwnd == strip && own::popups::Dismiss(strip, msg.message, msg.wParam, msg.lParam))
            own::popups::Publish(strip, nullptr);
        else
            DispatchMessageW(&msg);
    }
    return 0;
}

int CompatibilityChild(const std::vector<std::wstring>& args) {
    if (!Join()) return own::kRefused;
    HWND tray = Find(own::kTrayClass, L"Drill.Windows");
    if (!tray) return own::kRefused;
    if (args[0] == L"DrillUnveil" && args.size() == 2 && args[1] == L"--unveil") return DrillBarMain();
    if (args[0] == L"DrillRecovery" && args.size() == 3 && args[2] == own::guard::kIslandOnly && Number(args[1])) {
        const DWORD pid = wcstoul(args[1].c_str(), nullptr, 10);
        if (!Member(pid) || pid == GetCurrentProcessId() ||
            !SetPropW(tray, kWatcher, HANDLE(UINT_PTR(GetCurrentProcessId()))))
            return own::kRefused;
        Handle arm(OpenEventW(SYNCHRONIZE, FALSE, (std::wstring(L"Local\\") + kArm).c_str()));
        if (!arm.value || WaitForSingleObject(arm.value, 8000) != WAIT_OBJECT_0) return own::kFailed;
        return DrillGuardMain();
    }
    if (args[0] != L"DrillCompat" || args.size() != 2 || args[1] != L"--no-launch") return own::kRefused;
    Handle sync(OpenEventW(SYNCHRONIZE, FALSE, (std::wstring(L"Local\\") + kSync).c_str()));
    host::IslandAutoHide island;
    if (!sync.value || !island.Sync(Data(), true, tray) ||
        !SetPropW(tray, kCompat, HANDLE(UINT_PTR(GetCurrentProcessId()))))
        return own::kFailed;
    for (;;) {
        HANDLE waits[] = {sync.value, island.RecoveryWait()};
        const DWORD result = WaitForMultipleObjects(waits[1] ? 2 : 1, waits, FALSE, INFINITE);
        if (result == WAIT_OBJECT_0 && GetPropW(tray, kRelease)) {
            if (!host::RecoverTaskbar()) return own::kFailed;
            island.ForgetTray();
            RemovePropW(tray, kRelease);
            continue;
        }
        if (result == WAIT_OBJECT_0 + 1)
            island.RecoverySignalled();
        else if (result != WAIT_OBJECT_0)
            return own::kFailed;
        island.Sync(Data(), true, Find(own::kTrayClass, L"Drill.Windows"));
    }
}

}  // namespace drill
#else
#include <imm.h>
#include <dwmapi.h>
#include <propkey.h>
#include <propsys.h>
#include <psapi.h>
#include <shlwapi.h>
#include <uiautomation.h>
#include <winternl.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <thread>

#include "app_identity.h"
#include "app_menu.h"
#include "bloom_settings.h"
#include "file.h"
#include "file_publish.h"
#include "island_position.h"
#include "options.h"
#include "standin.h"

namespace drill {

namespace {

constexpr DWORD kWait = 8000;
constexpr DWORD kFixed = ABS_ALWAYSONTOP, kHidden = kFixed | ABS_AUTOHIDE;
constexpr wchar_t kKeeper[] = L"PillTaskbar.Own.Keeper", kUserState[] = L"PillTaskbar.Own.UserState",
                  kVeil[] = L"PillTaskbar.Own.Veil";
struct Failure {};
int passed = 0;
Handle shellProcess, owner, folderBar;

HWND Tray() {
    HWND w = Find(own::kTrayClass, L"Drill.Windows");
    return w && Pid(w) == shellProcess.Pid() ? w : nullptr;
}
HWND Host() {
    return Find(own::kHostClass);
}
HWND Guard() {
    DWORD bar = Pid(Host());
    return bar ? Find(own::kGuardClass, std::to_wstring(bar).c_str()) : nullptr;
}

std::vector<HWND> Visible(const wchar_t* cls) {
    std::vector<HWND> found;
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, cls, nullptr));)
        if (IsWindowVisible(w) && Member(Pid(w))) found.push_back(w);
    return found;
}

HWND Pill() {
    for (HWND w : Visible(own::kPillClass))
        if (Pid(w) == Pid(Host())) return w;
    return nullptr;
}

LRESULT Send(HWND window, UINT message, WPARAM w = 0, LPARAM l = 0) {
    DWORD_PTR answer = 0;
    if (!window || !Member(Pid(window)) ||
        !SendMessageTimeoutW(window, message, w, l, SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 750, &answer))
        return -1;
    return LRESULT(answer);
}
LRESULT ReadShell(Read what, LPARAM index = 0) {
    return Send(Tray(), kRead, what, index);
}
bool ChangeShell(Change what, LPARAM value = 0) {
    return Send(Tray(), kChange, what, value) == TRUE;
}

[[noreturn]] void Fail(const char* what) {
    DWORD error = GetLastError(), status = 0;
    if (!root.empty()) {
        const auto forbidden = own::ReadFileText(root + L"\\forbidden.log");
        if (!forbidden.empty()) printf("%s", forbidden.c_str());
    }
    if (folderBar.value) {
        const auto page = Find(own::kPageClass);
        const auto since = UINT_PTR(GetPropW(Tray(), L"Drill.SpareAt"));
        printf("folder helper: spare pid=%lu age=%llu ms, page pid=%lu visible=%d open=%d\n",
               DWORD(UINT_PTR(GetPropW(Tray(), L"Drill.SparePid"))), since ? GetTickCount64() - since : 0, Pid(page),
               !!IsWindowVisible(page), !!GetPropW(page, own::popups::kOpen));
    }
    if (folderBar.value && (!folderBar.Running() || folderBar.Pid() != Pid(Host()))) {
        DWORD code = 0;
        GetExitCodeProcess(folderBar.value, &code);
        printf("bar replaced, exit code %lu (original pid %lu)\n", code, folderBar.Pid());
    }
    fflush(stdout);
    if (owner.value) GetExitCodeProcess(owner.value, &status);
    fprintf(stderr,
            "FAIL %s (error=%lu, owner=%lu status=%lu, bar=%lu, guard=%lu, flags=%lld, strips=%lld, "
            "bad request=%lld)\n",
            what, error, owner.Pid(), status, Pid(Host()), Pid(Guard()), ReadShell(kFlags), ReadShell(kRegistered),
            ReadShell(kBroken));
    throw Failure{};
}
void Need(bool ok, const char* what) {
    if (!ok) Fail(what);
}
// A suite before this one may have left it.
bool MakeFolder(const std::wstring& path) {
    return CreateDirectoryW(path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

template <class Check>
void Await(const char* what, Check check, DWORD timeout = kWait) {
    const ULONGLONG start = GetTickCount64();
    while (!check()) {
        if (GetTickCount64() - start >= timeout) Fail(what);
        Sleep(20);
    }
}

template <class Check>
void Expect(const char* what, Check check, DWORD timeout = kWait) {
    const ULONGLONG start = GetTickCount64();
    Await(what, check, timeout);
    printf("ok   %s (%llu ms)\n", what, GetTickCount64() - start);
    fflush(stdout);
    ++passed;
}

void Write(const wchar_t* file, const std::string& text) {
    const auto final = Data() + L"\\" + file, part = final + L".part";
    HANDLE f = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    Need(f != INVALID_HANDLE_VALUE, "create fixture");
    DWORD n = 0;
    const bool written = WriteFile(f, text.data(), DWORD(text.size()), &n, nullptr) && n == text.size();
    CloseHandle(f);
    Need(written, "write fixture");
    // Even a reader sharing deletion can briefly block replacement. Match Bloom's AtomicFile.Replace budget.
    for (int attempt = 1;; ++attempt) {
        if (MoveFileExW(part.c_str(), final.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) break;
        const DWORD error = GetLastError();
        if (attempt == 4 || (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION)) Fail("publish fixture");
        if (attempt == 1) printf("retrying fixture replacement: %ls (error=%lu)\n", file, error);
        Sleep(50);
    }
    Need(own::ReadFileText(final) == text, "read back fixture");
}

void Values(const std::string& more = "", bool island = false, bool slides = false) {
    Write(L"values.json", std::string(R"({"taskbar.mode":"own","start.mode":"hidden","pill.theme":"dark",)") +
                              R"("folders.enabled":false,"folders.foldersPath":"","usage.enabled":false,)" +
                              R"("media.enabled":false,"pill.glass":false,"autohide.slide":)" +
                              (slides ? "true," : "false,") + R"("island.showUsage":false,"island.enabled":)" +
                              (island ? "true" : "false") + more + "}");
}

bool Prepare(const std::wstring& path) {
    if (!Hidden(L"BloomOffstage") || Folder().empty()) return false;
    const DWORD child = GetFileAttributesW((Folder() + kChild).c_str());
    if (child == INVALID_FILE_ATTRIBUTES || (child & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return false;

    // A drive-qualified local folder only. No device paths, UNC or redirected
    // ancestors. Only a newly created child ever receives test data.
    if (path.size() < 3 || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/') ||
        path.find_first_of(L"\":", 2) != path.npos)
        return false;
    wchar_t base[MAX_PATH];
    DWORD n = GetFullPathNameW(path.c_str(), ARRAYSIZE(base), base, nullptr);
    if (!n || n >= ARRAYSIZE(base)) return false;
    std::wstring parent(base, n);
    if (GetDriveTypeW(parent.substr(0, 3).c_str()) != DRIVE_FIXED) return false;
    while (parent.size() > 3 && parent.back() == L'\\') parent.pop_back();
    if (parent.size() <= 3) return false;
    for (size_t pos = 3; pos != parent.npos;) {
        pos = parent.find(L'\\', pos + 1);
        DWORD attr = GetFileAttributesW(parent.substr(0, pos).c_str());
        if ((attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != FILE_ATTRIBUTE_DIRECTORY)
            return false;
    }

    desktop = kPrefix + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
    root = parent + L"\\" + desktop;
    if (Data().size() + 32 >= MAX_PATH) return false;
    const auto jobName = JobName();
    HANDLE made = CreateJobObjectW(nullptr, jobName.c_str());
    if (!made || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (made) CloseHandle(made);
        return false;
    }
    job = Handle(made);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return false;
    if (HDESK existing = OpenDesktopW(desktop.c_str(), 0, FALSE, DESKTOP_READOBJECTS)) {
        CloseDesktop(existing);
        return false;
    }
    HDESK desk = CreateDesktopW(desktop.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk || !SetThreadDesktop(desk) || !Hidden(desktop)) return false;
    for (const auto* cls : {own::kTrayClass, own::kSecondTrayClass, own::kHostClass, own::kPillClass, own::kGuardClass})
        if (FindWindowW(cls, nullptr)) return false;
    for (const auto& folder : {root, Local(), Local() + L"\\addons", Data()})
        if (!CreateDirectoryW(folder.c_str(), nullptr)) return false;
    for (const auto* key :
         {L"USERPROFILE", L"HOME", L"APPDATA", L"LOCALAPPDATA", L"TEMP", L"TMP", L"CODEX_HOME", L"CLAUDE_CONFIG_DIR"})
        if (!SetEnvironmentVariableW(key, root.c_str())) return false;
    Write(L"settings.json", R"({"animation":"off","language":"en"})");
    Write(L"prefs.json", "{}");
    return true;
}

void End(Handle& process, const char* what) {
    Need(process.Running() && Belongs(process.value) && TerminateProcess(process.value, 1) &&
             WaitForSingleObject(process.value, 3000) == WAIT_OBJECT_0,
         what);
}

bool Exited(const Handle& p, DWORD expected) {
    DWORD code = 0;
    return p.value && WaitForSingleObject(p.value, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(p.value, &code) &&
           code == expected;
}

bool Bare() {
    for (const auto* cls :
         {own::kHostClass, own::kGuardClass, own::kReadyClass, own::kPillClass, own::kIslandClass, own::kEdgeClass})
        if (FindWindowW(cls, nullptr)) return false;
    return true;
}

bool Veiled(HWND w) {
    RECT box;
    return w && GetWindowRgnBox(w, &box) == NULLREGION;
}

bool AtRest(HWND w, bool hidden) {
    MONITORINFO info{sizeof(info)};
    RECT r{}, seen{};
    if (!w || !IsWindowVisible(w) || !GetWindowRect(w, &r) ||
        !GetMonitorInfoW(HMONITOR(GetPropW(w, L"TaskbarMonitor")), &info) || !IntersectRect(&seen, &r, &info.rcMonitor))
        return false;
    return std::min(seen.right - seen.left, seen.bottom - seen.top) == (hidden ? 2 : 48);
}

bool Restored(DWORD expected) {
    HWND w = Tray();
    if (!w || !Bare() || ReadShell(kBroken) || ReadShell(kRegistered) || ReadShell(kFlags) != expected ||
        GetPropW(w, kUserState) || GetPropW(w, kKeeper))
        return false;
    for (HWND bar : {w, Find(own::kSecondTrayClass)})
        if (bar && (Veiled(bar) || GetPropW(bar, kVeil) || !AtRest(bar, (expected & ABS_AUTOHIDE) != 0))) return false;
    return true;
}

void Windows(bool hidden = false) {
    shellProcess = Spawn(L"DrillWindows", hidden ? L"hidden" : L"fixed", true);
    Need(shellProcess.value, "start fake Windows taskbar");
    Expect("fake Windows taskbar ready", [&] { return Restored(hidden ? kHidden : kFixed); });
}

void FinishWindows() {
    Need(Tray() && PostMessageW(Tray(), WM_CLOSE, 0, 0), "close fake shell");
    Expect("fake shell ended without protocol errors", [] { return Exited(shellProcess, 0); }, 3000);
    shellProcess = {};
}

bool Covered(size_t count = 1) {
    HWND tray = Tray();
    if (!tray || !Guard() || !owner.Running() || UINT_PTR(GetPropW(tray, kKeeper)) != Pid(Host()) ||
        ReadShell(kFlags) != kHidden || ReadShell(kBroken) || !AtRest(tray, true) ||
        ReadShell(kRegistered) != LRESULT(count) || Visible(own::kPillClass).size() != count)
        return false;
    for (size_t i = 0; i < count; ++i)
        if (ReadShell(kReserved, LPARAM(i)) != 1) return false;
    return true;
}

Handle Serve(bool offered = true) {
    return Spawn(L"DrillHost", offered ? L"--no-launch --stand-in" : L"--no-launch", true);
}

void Start() {
    Need(!owner.Running(), "previous owner ended");
    owner = Serve();
    Need(owner.value, "create fake owner");
}

DWORD Started() {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    Need(QueryInformationJobObject(job.value, JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr),
         "read job process count");
    return info.TotalProcesses;
}

void Stop(DWORD expected = kFixed) {
    const DWORD before = Started();
    End(owner, "end fake owner");
    Expect("owner exit restores each bar, flags, region and work area", [&] { return Restored(expected); });
    Need(Started() == before, "no relaunch after owner exit");
}

Handle Watch(HWND w);

struct Compatibility {
    Handle sync{CreateEventW(nullptr, FALSE, FALSE, (JobName() + L"." + kSync).c_str())};
    Handle arm{CreateEventW(nullptr, TRUE, FALSE, (JobName() + L"." + kArm).c_str())};
    Handle host, guard;

    void WatchRecovery(DWORD previous = 0) {
        Expect("the compatibility host starts a private recovery helper", [&] {
            const DWORD pid = DWORD(UINT_PTR(GetPropW(Tray(), kWatcher)));
            if (!pid || pid == previous) return false;
            guard = Handle(Open(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid));
            return guard.Running();
        });
    }

    void Enable(bool on) {
        Write(L"values.json", std::string(R"({"taskbar.mode":"windows","autohide.enabled":true,"island.enabled":)") +
                                  (on ? "true}" : "false}"));
        if (host.value) Need(SetEvent(sync.value), "wake compatibility host");
    }
    bool Borrowed() const {
        return host.Running() && guard.Running() && Bare() && ReadShell(kFlags) == kHidden && AtRest(Tray(), true) &&
               UINT_PTR(GetPropW(Tray(), kKeeper)) == host.Pid() && GetPropW(Tray(), kUserState);
    }
    void StartLate(bool failFirst = false) {
        Enable(false);
        host = Spawn(L"DrillCompat", L"--no-launch", true);
        Expect("compatibility starts without a loan",
               [&] { return host.Running() && UINT_PTR(GetPropW(Tray(), kCompat)) == host.Pid() && Restored(kFixed); });
        Enable(true);
        WatchRecovery();
        if (failFirst) {
            End(guard, "fail the first helper before readiness");
            Need(Restored(kFixed), "a failed helper cannot leave a claim or a temporary bit");
            Enable(true);
            WatchRecovery(guard.Pid());
        }
        Need(Restored(kFixed) && SetEvent(arm.value), "no temporary bit or claim before readiness");
        Expect("late compatibility island borrows only after readiness", [&] { return Borrowed(); });
    }
};

void HostDrill() {
    Windows();
    auto native = [] {
        Values(R"(,"pill.enabled":false)");
        auto off = Serve();
        Expect("own disabled: plain Windows, no bar or guard",
               [&] { return Exited(off, kNative) && Restored(kFixed); });
    };
    native();
    Need(ReadShell(kRequests) == 0, "disabled mode must never reserve");
    Values();
    auto unoffered = Serve(false);
    Expect("without --stand-in the fake host refuses the Windows path",
           [&] { return Exited(unoffered, kNotOffered) && Restored(kFixed); });
    Write(L"values.json", R"({"taskbar.mode":)");
    auto partial = Serve();
    Expect("incomplete values do not start a bar", [&] { return Exited(partial, kInvalid) && Restored(kFixed); });
    Values();
    Start();
    Expect("own: exactly one pill for one Windows bar", [] { return Covered(); });
    auto stale = Spawn(L"DrillRecover", L"--no-launch", true);
    Expect("late recovery refuses a living successor", [&] { return Exited(stale, own::kFailed) && Covered(); });
    native();
    End(owner, "end former owner after native takeover");
    Values();
    Start();
    Expect("own after native: one new registration", [] { return Covered() && ReadShell(kRequests) == 2; });
    auto previous = Watch(Host());
    Handle former = std::move(owner);
    Start();
    Expect("new host takes ownership without a second strip",
           [&] { return Exited(previous, own::kHandedOver) && Covered() && Pid(Host()) != previous.Pid(); });
    End(former, "end previous owner after handover");
    auto replacement = Watch(Host());
    Need(WaitForSingleObject(replacement.value, 400) == WAIT_TIMEOUT && Covered(),
         "previous owner death must not restore over its successor");
    Need(ChangeShell(kOtherBit), "simulate change to another AppBar flag");
    Need(ChangeShell(kReveal), "reveal Windows during owner shutdown");
    Expect("owner holds the revealed bar's region",
           [] { return Veiled(Tray()) && UINT_PTR(GetPropW(Tray(), kVeil)) == Pid(Host()); });
    Stop(0);
    FinishWindows();

    Windows();
    Compatibility island;
    island.StartLate(true);
    auto unveil = Spawn(L"DrillUnveil", L"--unveil", true);
    auto recover = Spawn(L"DrillRecover", L"--no-launch", true);
    Expect("neither unveil nor another host can release a live compatibility claim",
           [&] { return Exited(unveil, own::kFailed) && Exited(recover, own::kFailed) && island.Borrowed(); });
    island.Enable(false);
    Expect("the compatibility owner may release its own loan",
           [&] { return island.host.Running() && Restored(kFixed); });
    island.Enable(true);
    Expect("the same host can borrow again", [&] { return island.Borrowed(); });
    Need(SetPropW(Tray(), kRelease, HANDLE(1)) && SetEvent(island.sync.value), "request owner cleanup");
    Expect("host cleanup can restore before its own process exits",
           [&] { return island.host.Running() && !GetPropW(Tray(), kRelease) && Restored(kFixed); });
    island.Enable(true);
    Expect("a new attachment on the same tray can borrow again", [&] { return island.Borrowed(); });
    Values();
    Start();
    Expect("a recovery-only guard does not obstruct standalone takeover", [] { return Covered(); });
    End(island.host, "lose compatibility host after takeover");
    Expect("the old recovery helper cannot undo the successor's claim",
           [&] { return Exited(island.guard, 0) && Covered(); });
    Stop();
    FinishWindows();

    Windows(true);
    Values(R"(,"autohide.enabled":true)", true);
    auto original = Spawn(L"DrillIsland", L"--no-launch", true);
    Expect("compatibility leaves preexisting Windows auto-hide unowned",
           [&] { return Exited(original, 0) && Restored(kHidden); });
    FinishWindows();
}

Handle Watch(HWND w) {
    Handle process(Open(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, Pid(w)));
    Need(process.Running() && Pid(w) == process.Pid(), "open process belonging to this test");
    return process;
}

void GuardLaunch() {
    Windows();
    Values();
    Need(SetPropW(Tray(), L"Drill.BandCollision", HANDLE(1)), "reserve the band class in the private child");
    auto refused = Spawn(L"DrillBar", Arguments(shellProcess.Pid()), true);
    Expect("failed front registration exits before guard, reservation or shell changes",
           [&] { return Exited(refused, own::kFailed) && Restored(kFixed) && !ReadShell(kRequests); });
    RemovePropW(Tray(), L"Drill.BandCollision");
    for (const wchar_t* policy : {L"fail", L"owner-exit", L"stop", L"slow"}) {
        auto attempts = [] { return UINT_PTR(GetPropW(Tray(), kLaunches)); };
        const auto before = attempts();
        const bool early = !wcscmp(policy, L"owner-exit"), stop = !wcscmp(policy, L"stop");
        const bool partial = !wcscmp(policy, L"slow") && GetSystemMetrics(SM_CMONITORS) >= 2;
        if (partial)
            Need(ChangeShell(kSecondary, 1) && ChangeShell(kLayout, 2), "start with one unassigned secondary bar");
        Need(SetEnvironmentVariableW(L"PILL_DRILL_GUARD", early || stop ? L"slow" : policy),
             "set guard condition for the private child");
        Start();
        Need(SetEnvironmentVariableW(L"PILL_DRILL_GUARD", nullptr), "clear guard condition");
        if (!wcscmp(policy, L"fail")) {
            Expect("both guard launches fail without changing Windows",
                   [&] { return attempts() == before + 2 && Restored(kFixed) && !ReadShell(kRequests); });
            End(owner, "end owner after refused launch");
        } else {
            Expect("guard launch started", [&] { return attempts() == before + 1 && Host(); });
            auto bar = Watch(Host());
            const auto ready = [&] { return host::StandInReady(bar.value, owner.Pid()); };
            if (early) {
                Need(!ready(), "the control window alone is not ready");
                End(owner, "end owner before the guard is ready");
                Expect(
                    "early exit leaves no ready bar or shell changes",
                    [&] { return Exited(bar, own::kStopped) && !ready() && Restored(kFixed) && !ReadShell(kRequests); },
                    3000);
                continue;
            }
            if (stop) {
                Values(R"(,"pill.enabled":false)");
                auto off = Serve();
                Expect(
                    "native mode stops a starting bar without waiting for the slow guard",
                    [&] {
                        return Exited(off, kNative) && Exited(bar, own::kStopped) && !ready() && Restored(kFixed) &&
                               !ReadShell(kRequests);
                    },
                    3500);
                End(owner, "end owner after the early stop");
                Values();
                continue;
            }
            Sleep(3200);
            Expect("no readiness, auto-hide or reservation while the guard is still starting", [&] {
                return bar.Running() && !ready() && !Guard() && !GetPropW(Tray(), kKeeper) && !ReadShell(kRequests) &&
                       ReadShell(kFlags) == kFixed;
            });
            Expect("the original bar reports ready after its 4.5s guard and takeover",
                   [&] { return ready() && Covered() && attempts() == before + 1; });
            Need(!host::StandInReady(bar.value, shellProcess.Pid()) && !host::StandInReady(owner.value, owner.Pid()),
                 "neither another owner nor another process can claim readiness");
            if (partial) Need(ChangeShell(kSecondary, 0), "remove the unassigned secondary bar");
            Stop();
        }
    }
    FinishWindows();
}

void GuardDrill() {
    Windows();
    WNDCLASSW other{};
    other.lpszClassName = own::kTrayClass;
    other.hInstance = GetModuleHandleW(nullptr);
    other.lpfnWndProc = DefWindowProcW;
    Need(RegisterClassW(&other) != 0, "register the competing taskbar class");
    HWND foreign = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, own::kTrayClass, L"Drill.Other", WS_POPUP, 0, 0, 0,
                                   0, nullptr, nullptr, other.hInstance, nullptr);
    Need(foreign && FindWindowW(own::kTrayClass, nullptr) == foreign, "a foreign taskbar class comes first");
    Values();
    Start();
    Expect("one strip, irrespective of physical monitor count", [] { return Covered(); });
    Expect(
        "only the shell's taskbar is covered",
        [&] { return !GetPropW(foreign, kKeeper) && !GetPropW(foreign, kVeil) && GetPropW(Tray(), kKeeper); }, 0);
    DestroyWindow(foreign);
    if (GetSystemMetrics(SM_CMONITORS) >= 2) {
        Need(ChangeShell(kSecondary, 1), "create secondary Windows bar");
        Expect("additional right-edge Windows bar gets its own strip", [] {
            HWND second = Find(own::kSecondTrayClass);
            return second && Covered(2) && (AtRest(second, true) || Veiled(second));
        });
        auto primary = Watch(Host());
        Need(ChangeShell(kLayout, 2), "invalidate only the secondary monitor");
        Expect("the unassigned monitor alone loses its reservation",
               [] { return Covered() && !Veiled(Find(own::kSecondTrayClass)) && ReadShell(kReserved, 1) == 0; });
        Need(WaitForSingleObject(primary.value, 7050) == WAIT_TIMEOUT && Covered(),
             "the primary stays usable beyond the retry deadline");
        Need(ChangeShell(kLayout, 3), "return the secondary monitor");
        Expect("a later display change adds the second strip back to the same process",
               [&] { return Covered(2) && Pid(Host()) == primary.Pid(); });
        Need(ChangeShell(kSecondary, 0), "remove secondary Windows bar");
        Expect("only the departed monitor loses its strip", [] { return Covered(); });
    } else
        puts("skip secondary taskbar: only one monitor");

    Need(ChangeShell(kTop), "move fake taskbar to the top");
    Expect("reservation follows Windows' changed edge", [] {
        RECT pill{}, bar{};
        return Covered() && GetWindowRect(Pill(), &pill) && GetWindowRect(Tray(), &bar) && pill.top >= bar.bottom - 2 &&
               pill.top < bar.bottom + 20;
    });
    Need(ChangeShell(kReveal), "reveal fake taskbar");
    Expect("a revealed Windows bar is veiled", [] { return AtRest(Tray(), false) && Veiled(Tray()); });

    Need(ChangeShell(kRetract), "retract fake taskbar");
    Expect("the two-pixel reveal line is not veiled", [] { return Covered() && !Veiled(Tray()); });

    auto firstGuard = Watch(Guard());
    End(firstGuard, "end first guard");
    Expect("the bar replaces its own dead guard", [&] { return Covered() && Pid(Guard()) != firstGuard.Pid(); });
    auto first = Watch(Host());
    auto guard = Watch(Guard());
    End(first, "simulate bar crash");
    // The next guard already has a hidden copy. Its presence is required; only the old
    // guard's windows must be gone and no backup may be visible over the replacement.
    Expect("guard starts another owned instance and withdraws its copy", [&] {
        return Pid(Host()) != first.Pid() && !guard.Running() && Covered() &&
               Pid(Find(own::kReadyClass)) == Pid(Guard()) && Visible(own::kReadyClass).empty();
    });
    auto replacement = Watch(Host());
    Expect("only the guard's replacement is ready", [&] {
        return host::StandInReady(replacement.value, owner.Pid()) && !host::StandInReady(first.value, owner.Pid());
    });
    Stop();

    Start();
    Expect("owned bar ready for loss of shell", [] { return Covered(); });
    auto bar = Watch(Host());
    Need(ChangeShell(kLayout, 0), "temporarily invalidate the primary monitor");
    Need(WaitForSingleObject(bar.value, 2500) == WAIT_TIMEOUT, "display reconfiguration does not end the bar");
    Need(ChangeShell(kLayout, 1), "return primary monitor after 2.5 seconds");
    Expect("same bar recovers a temporarily unassigned display", [&] { return Pid(Host()) == bar.Pid() && Covered(); });
    End(shellProcess, "simulate fake Explorer exit");
    Expect("the owner and pill survive loss of fake Explorer",
           [&] { return !Tray() && bar.Running() && Pid(Pill()) == bar.Pid() && Guard(); });
    shellProcess = Spawn(L"DrillWindows", L"hidden", true);
    Expect("replacement shell inherits the temporary bit, not a new user preference",
           [&] { return Pid(Host()) == bar.Pid() && Covered() && ReadShell(kRequests) == 1; });
    if (GetSystemMetrics(SM_CMONITORS) >= 2) {
        Need(ChangeShell(kSecondary, 1), "restore secondary Windows bar");
        Expect("both bars are covered before owner loss", [] { return Covered(2); });
    }

    // A hung pill cannot process the owner signal. The guard must have the
    // owner PID too; otherwise it would restart a bar after the owner died.
    auto lastGuard = Watch(Guard());
    Need(Host() && PostMessageW(Host(), own::kMsgHang, 0, 0) != 0, "stall this bar's message loop");
    Expect("bar no longer answers", [] { return Host() && Send(Host(), WM_NULL) == -1; }, 2000);
    const DWORD before = Started();
    End(owner, "end fake owner while the bar is stuck");
    Expect(
        "guard restores instead of restarting the hung orphan",
        [&] { return Exited(bar, own::kStuck) && Exited(lastGuard, 0) && Restored(kFixed); }, 12000);
    Need(Started() == before, "not even a refused restart after owner exit");
    FinishWindows();
}

struct Shape {
    HWND bar = nullptr;
    HRGN original = CreateRectRgn(0, 0, 0, 0);
    Shape() = default;
    Shape(const Shape&) = delete;
    ~Shape() {
        if (original) DeleteObject(original);
    }
    void Capture(int index) {
        bar = index ? Find(own::kSecondTrayClass) : Tray();
        Need(original && bar && Pid(bar) == shellProcess.Pid() && ChangeShell(kCutout, index) &&
                 GetWindowRgn(bar, original) == COMPLEXREGION,
             "capture a nonrectangular region on the simulated shell");
    }
    bool Matches() const {
        HRGN actual = CreateRectRgn(0, 0, 0, 0);
        const bool equal = actual && GetWindowRgn(bar, actual) == COMPLEXREGION && EqualRgn(original, actual) &&
                           !GetPropW(bar, kVeil) && !GetPropW(bar, L"PillTaskbar.Own.Veil.Rectangles");
        if (actual) DeleteObject(actual);
        return equal;
    }
};

void FixedEdge() {
    Windows();
    Need(ChangeShell(kTop) && ChangeShell(kStayFixed, 1), "fixed top edge despite a successful SETSTATE");
    Shape original;
    original.Capture(0);
    const auto fixed = [&] {
        const DWORD pid = Pid(Host());
        return pid && Guard() && UINT_PTR(GetPropW(Host(), own::kBarReadyProp)) == pid &&
               UINT_PTR(GetPropW(Tray(), kKeeper)) == pid && UINT_PTR(GetPropW(Tray(), kVeil)) == pid &&
               ReadShell(kFlags) == kFixed && Veiled(Tray()) && ReadShell(kRegistered) == 0;
    };
    Values(R"(,"size.taskbarHeight":24)");
    Start();
    Expect("fixed edge: keep the shell reservation instead of duplicating it", [&] { return fixed() && Pill(); });
    const auto attempts = ReadShell(kHideRequests);
    Need(attempts > 0 && attempts <= 3, "bounded number of auto-hide requests");
    Need(PostMessageW(Host(), WM_DISPLAYCHANGE, 0, 0), "refresh the same desktop");
    Sleep(500);
    Expect("fixed edge: refreshing does not fight the shell",
           [&] { return fixed() && ReadShell(kHideRequests) == attempts && ReadShell(kRequests) == 0; });
    const HWND pill = Pill();
    Values(R"(,"size.taskbarHeight":96)");
    Await("reserve extra height above the fixed edge", [] { return ReadShell(kRegistered) == 1; });
    Need(SetPropW(Tray(), kSilentRemove, HANDLE(1)), "apply the removal without confirming it");
    Values(R"(,"size.taskbarHeight":24)");
    Await("the shell has removed the strip", [] { return ReadShell(kUnanswered) == 1 && !ReadShell(kRegistered); });
    Values(R"(,"size.taskbarHeight":96)");
    Expect("reversing an unanswered removal registers and places the strip again", [&] {
        return Pill() == pill && ReadShell(kRegistered) == 1 && ReadShell(kRequests) == 2 &&
               ReadShell(kPlacements) == 2;
    });
    const auto bar = Watch(Host());
    const auto before = ReadShell(kUnanswered);
    Values(R"(,"size.taskbarHeight":24)");
    Await("bounded removal retries", [&] { return ReadShell(kUnanswered) == before + 3; });
    Need(WaitForSingleObject(bar.value, own::kLayoutGraceMs + 250) == WAIT_TIMEOUT, "survive the layout deadline");
    Expect(
        "unanswered removals stop retrying and keep the same bar ready and responsive",
        [&] { return Pill() == pill && fixed() && ReadShell(kUnanswered) == before + 3 && Send(pill, WM_NULL) == 0; },
        0);
    RemovePropW(Tray(), kSilentRemove);
    Values(R"(,"size.taskbarHeight":96)");
    Await("place a strip to keep in the shell", [] { return ReadShell(kHeight) > 0; });
    const auto oldHeight = ReadShell(kHeight);
    Need(SetPropW(Tray(), kSilentRemove, HANDLE(2)), "ignore the removal and keep the registration");
    Values(R"(,"size.taskbarHeight":24)");
    Await("exhaust the removal attempts", [&] { return ReadShell(kUnanswered) == before + 6; });
    RemovePropW(Tray(), kSilentRemove);
    Values(R"(,"size.taskbarHeight":160)");
    Expect("a forgotten strip still registered in the shell accepts a new thickness", [&] {
        return Pill() == pill && ReadShell(kRegistered) == 1 &&
               ReadShell(kHeight) == oldHeight + MulDiv(64, GetDpiForWindow(pill), 96);
    });
    const auto requests = ReadShell(kRequests);
    Need(SetPropW(Tray(), kSilentRemove, HANDLE(1)), "remove the strip without replying");
    Values(R"(,"size.taskbarHeight":24)");
    Await("drop the strip before declining registration", [] { return !ReadShell(kRegistered); });
    RemovePropW(Tray(), kSilentRemove);
    Need(SetPropW(Tray(), kRefuseNew, HANDLE(1)), "refuse the next registration");
    Values(R"(,"size.taskbarHeight":96)");
    Expect("a refused registration after a silent removal is retried before placement", [&] {
        return Pill() == pill && ReadShell(kRequests) == requests + 2 && ReadShell(kRegistered) == 1 &&
               ReadShell(kHeight) == oldHeight && !ReadShell(kBroken);
    });
    Stop();
    Expect("fixed edge: restore the exact window region", [&] { return original.Matches(); });
    Values(R"(,"island.showClock":true)", true);
    Start();
    Expect("fixed edge: a hidden bar leaves a reachable island", [&] {
        return fixed() && !Pill() && !Visible(own::kIslandClass).empty() && !Visible(own::kEdgeClass).empty();
    });
    Stop();
    Expect("fixed edge: restore after island exit", [&] { return original.Matches(); });
    FinishWindows();
}

void WorkArea() {
    Windows();
    Need(ChangeShell(kTop) && ChangeShell(kStayFixed, 1) && ChangeShell(kRightGap, 31), "fixed tray plus right appbar");
    Shape original;
    original.Capture(0);
    const auto work = [](int top, int right, int writes) {
        HWND bar = Tray();
        return bar && int(UINT_PTR(GetPropW(bar, kWorkTop))) == top &&
               int(UINT_PTR(GetPropW(bar, kWorkRight))) == right && ReadShell(kWorkWrites) == writes &&
               !ReadShell(kBroken);
    };
    const auto ready = [] {
        const DWORD pid = Pid(Host());
        return pid && Guard() && UINT_PTR(GetPropW(Host(), own::kBarReadyProp)) == pid &&
               UINT_PTR(GetPropW(Tray(), kVeil)) == pid && Veiled(Tray()) && ReadShell(kFlags) == kFixed;
    };
    Values(R"(,"pill.edge":"top")", true);
    Need(ChangeShell(kRejectWork, 1), "reject changes to the simulated work area");
    Start();
    Expect("a refused expansion leaves no loan",
           [&] { return ready() && work(48, 31, 0) && !GetPropW(Tray(), L"PillTaskbar.Own.Veil.WorkEdge"); });
    Need(ChangeShell(kTopGap, 0) && ChangeShell(kRejectWork, 0), "external expansion after a refusal");
    Stop();
    Expect("an unowned expansion is not reverted", [&] { return work(0, 31, 0); });
    Need(ChangeShell(kTopGap, 48), "restore the synthetic tray inset");
    Start();
    Expect("only the top reservation is released", [&] { return ready() && work(0, 31, 1); });
    Need(ChangeShell(kRightGap, 63) && PostMessageW(Host(), WM_DISPLAYCHANGE, 0, 0), "update an unrelated edge");
    auto first = Watch(Host());
    Values(R"(,"size.taskbarHeight":24)");
    Expect("a fixed pill restores only the borrowed edge",
           [&] { return Pid(Host()) == first.Pid() && ready() && Pill() && work(48, 63, 2); });
    Values(R"(,"pill.edge":"bottom")", true);
    Expect("a hidden pill on the opposite edge cannot release the top",
           [&] { return Pid(Host()) == first.Pid() && ready() && !Pill() && work(48, 63, 2); });
    Values(R"(,"pill.edge":"top")", true);
    Expect("a matching edge is borrowed once", [&] { return ready() && work(0, 63, 3); });
    auto bar = Watch(Host()), guard = Watch(Guard());
    Need(PostMessageW(Host(), own::kMsgHang, 0, 0), "stall the bar with its work area saved");
    Expect("bar cannot restore its own work area", [] { return Host() && Send(Host(), WM_NULL) == -1; }, 2000);
    End(owner, "end owner while the pill is stuck");
    Expect(
        "guard restores the exact shape and latest unrelated inset",
        [&] {
            return Exited(bar, own::kStuck) && Exited(guard, 0) && Restored(kFixed) && original.Matches() &&
                   work(48, 63, 4) && !GetPropW(Tray(), L"PillTaskbar.Own.Veil.WorkEdge");
        },
        12000);

    Need(ChangeShell(kTopGap, 65), "add a same-edge appbar");
    Start();
    Expect("a shared top reservation cannot be borrowed", [&] { return ready() && work(65, 63, 4); });
    Stop();
    Need(ChangeShell(kTopGap, 48), "remove the extra appbar");
    Start();
    Expect("top released before an external change", [&] { return ready() && work(0, 63, 5); });
    Need(ChangeShell(kTopGap, 77), "another application claims the released edge");
    Stop();
    Expect("a later claim on the borrowed side survives exit", [&] { return work(77, 63, 5); });

    Need(ChangeShell(kTopGap, 48), "return to the native strip");
    Start();
    Expect("top released before losing both processes", [&] { return ready() && work(0, 63, 6); });
    bar = Watch(Host());
    guard = Watch(Guard());
    Need(PostMessageW(Host(), own::kMsgHang, 0, 0), "hold the pill during guard loss");
    Expect("no new guard can start", [] { return Host() && Send(Host(), WM_NULL) == -1; }, 2000);
    End(guard, "simulate guard loss");
    End(bar, "simulate bar loss");
    End(owner, "end synthetic owner");
    Need(SetPropW(Tray(), kFailWorkRead, HANDLE(1)), "simulate a temporarily unavailable monitor");
    auto failed = Spawn(L"DrillRecover", L"--no-launch", true);
    Expect("a failed monitor read keeps the loan for recovery", [&] {
        return Exited(failed, own::kFailed) && !Veiled(Tray()) && GetPropW(Tray(), L"PillTaskbar.Own.Veil.WorkEdge") &&
               work(0, 63, 6);
    });
    Need(RemovePropW(Tray(), kFailWorkRead) != nullptr, "make the monitor readable again");
    auto recover = Spawn(L"DrillRecover", L"--no-launch", true);
    Expect("host recovery also restores the borrowed side",
           [&] { return Exited(recover, kNative) && Restored(kFixed) && original.Matches() && work(48, 63, 7); });
    Start();
    Expect("top released before shell replacement", [&] { return ready() && work(0, 63, 8); });
    End(shellProcess, "replace the fake shell");
    shellProcess = Spawn(L"DrillWindows", L"hidden", true);
    Expect("a new auto-hidden shell has no stale loan", [&] {
        return ReadShell(kFlags) == kHidden && UINT_PTR(GetPropW(Tray(), kKeeper)) == Pid(Host()) && work(0, 0, 0);
    });
    Stop(kHidden);
    Expect("no old work area replayed on the new shell", [&] { return work(0, 0, 0); });
    FinishWindows();
}

void RenewWorkArea() {
    Windows();
    Need(ChangeShell(kTop) && ChangeShell(kStayFixed, 1) && ChangeShell(kRightGap, 17),
         "top fixed with a right appbar");
    Need(ChangeShell(kZoomApp), "make an already maximized app");
    const auto app = [](LONG top, UINT_PTR count) {
        HWND window = Find(kZoomWindow);
        RECT r{};
        return window && IsZoomed(window) && GetWindowRect(window, &r) && r.top == top &&
               UINT_PTR(GetPropW(window, kZoomCount)) == count;
    };
    Need(app(48, 0), "maximized app starts below the occupied edge");
    Shape shape;
    shape.Capture(0);
    Values(R"(,"pill.edge":"top")", true);
    Start();
    Expect("work area released before display change",
           [] { return Guard() && Veiled(Tray()) && ReadShell(kWorkWrites) == 1 && !GetPropW(Tray(), kWorkTop); });
    Expect("maximized app follows the expanded work area", [&] { return app(0, 1); });
    Need(ChangeShell(kRightGap, 39) && ChangeShell(kTopGap, 48), "shell reserves its own top edge again");
    Expect("the same shell can reclaim and release the exact strip after waking", [] {
        return ReadShell(kWorkWrites) == 2 && !GetPropW(Tray(), kWorkTop) &&
               UINT_PTR(GetPropW(Tray(), kWorkRight)) == 39;
    });
    Expect("one notification after reclaiming the edge", [&] { return app(0, 2); });
    Need(PostMessageW(Host(), WM_DISPLAYCHANGE, 0, 0) &&
             PostMessageW(Host(), WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0),
         "repeat wake and layout without a new reservation");
    Sleep(300);
    Need(ReadShell(kWorkWrites) == 2 && app(0, 2), "no repeated writes or notifications on an expanded edge");
    // Even one more request to hide can make the shell reserve its strip under every maximized window.
    const auto asked = ReadShell(kHideRequests);
    const HWND hidden = Find(own::kPillClass);
    const auto depth = GetPropW(hidden, own::kPillDepth);
    Values(R"(,"pill.edge":"top","size.taskbarHeight":24)", true);
    Expect("the hidden pill resizes on the borrowed edge", [&] {
        const DWORD pid = Pid(Host());
        return pid && Pid(hidden) == pid && depth && GetPropW(hidden, own::kPillDepth) != depth && Guard() &&
               UINT_PTR(GetPropW(Host(), own::kBarReadyProp)) == pid && UINT_PTR(GetPropW(Tray(), kVeil)) == pid &&
               Veiled(Tray());
    });
    Sleep(300);
    Need(ReadShell(kHideRequests) == asked && ReadShell(kWorkWrites) == 2 && app(0, 2) && !GetPropW(Tray(), kWorkTop),
         "resizing an overlay leaves the shell and maximized app untouched");
    auto guard = Watch(Guard());
    Need(ChangeShell(kRejectWork, 1), "disable only fake work area changes");
    End(owner, "end synthetic owner while work area changes fail");
    Expect("Windows is visible while the guard retains our retry record", [&] {
        return Bare() && guard.Running() && !Veiled(Tray()) && GetPropW(Tray(), L"PillTaskbar.Own.Veil.WorkEdge") &&
               ReadShell(kWorkWrites) == 2;
    });
    Need(ChangeShell(kRightGap, 57) && ChangeShell(kRejectWork, 0), "allow restoring with a changed right appbar");
    Expect("the surviving guard retries, keeps the new right inset and releases ownership", [&] {
        return Exited(guard, 0) && Restored(kFixed) && shape.Matches() && ReadShell(kWorkWrites) == 3 &&
               UINT_PTR(GetPropW(Tray(), kWorkTop)) == 48 && UINT_PTR(GetPropW(Tray(), kWorkRight)) == 57 &&
               !GetPropW(Tray(), L"PillTaskbar.Own.Veil.WorkEdge");
    });
    Expect("the guard returns the maximized app to the original top", [&] { return app(48, 3); });
    FinishWindows();
}

void FixedLoan() {
    Windows();
    Need(ChangeShell(kTop) && ChangeShell(kStayFixed, 1) && ChangeShell(kRightGap, 23), "fixed top with another inset");
    Values(R"(,"pill.edge":"top")", true);
    Start();
    Expect("fixed shell lends its strip", [] {
        return Guard() && Veiled(Tray()) && ReadShell(kWorkWrites) == 1 && !GetPropW(Tray(), kWorkTop) &&
               UINT_PTR(GetPropW(Host(), own::kBarReadyProp)) == Pid(Host());
    });
}

void ExternalHide() {
    FixedLoan();
    const auto attempts = ReadShell(kHideRequests);
    Need(ChangeShell(kExternalHide), "enable auto-hide on the real tray, bypassing the forwarding window");
    Expect("an external auto-hide change retires the fixed edge", [] {
        return ReadShell(kFlags) == kHidden && AtRest(Tray(), true) && !Veiled(Tray()) &&
               !GetPropW(Tray(), L"PillTaskbar.Own.Veil.WorkEdge");
    });
    Stop(kHidden);
    Need(ReadShell(kHideRequests) == attempts && ReadShell(kWorkWrites) == 1, "no write over the external setting");
    FinishWindows();
}

void NewGeometry(int height, bool narrow) {
    FixedLoan();
    auto guard = Watch(Guard());
    RECT r{};
    Need(GetWindowRect(Tray(), &r) && SetWindowPos(Tray(), nullptr, 0, 0, r.right - r.left - (narrow ? 9 : 0), height,
                                                   SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE),
         "resize the fake Windows taskbar without changing its work area");
    End(owner, "end the owner with changed tray geometry");
    Expect(narrow ? "a partial-width tray releases the guard without a write" : "restore the current tray height", [&] {
        return Exited(guard, 0) && Bare() && !ReadShell(kBroken) && ReadShell(kFlags) == kFixed && !Veiled(Tray()) &&
               !GetPropW(Tray(), kKeeper) && !GetPropW(Tray(), kUserState) && !GetPropW(Tray(), kVeil) &&
               !GetPropW(Tray(), L"PillTaskbar.Own.Veil.WorkEdge") && ReadShell(kWorkWrites) == (narrow ? 1 : 2) &&
               UINT_PTR(GetPropW(Tray(), kWorkTop)) == UINT_PTR(narrow ? 0 : height) &&
               UINT_PTR(GetPropW(Tray(), kWorkRight)) == 23;
    });
    FinishWindows();
}

void NewPrimary() {
    FixedLoan();
    auto guard = Watch(Guard());
    Need(SetPropW(Tray(), kNoLongerPrimary, HANDLE(1)), "the borrowed monitor is now secondary");
    End(owner, "end owner after switching primary display");
    Expect("no stale write on a secondary monitor and no surviving guard", [&] {
        return Exited(guard, 0) && Restored(kFixed) && !GetPropW(Tray(), L"PillTaskbar.Own.Veil.WorkEdge") &&
               ReadShell(kWorkWrites) == 1 && !GetPropW(Tray(), kWorkTop);
    });
    FinishWindows();
}

void Regions() {
    ExternalHide();
    NewGeometry(60, false);
    NewGeometry(48, true);
    NewPrimary();
    RenewWorkArea();
    WorkArea();
    FixedEdge();
    Windows();
    Values();
    const int count = GetSystemMetrics(SM_CMONITORS) >= 2 ? 2 : 1;
    if (count == 2) Need(ChangeShell(kSecondary, 1), "make a right-edge bar with a different shape");
    Shape shapes[2];
    for (int i = 0; i < count; ++i) shapes[i].Capture(i);
    const auto restored = [&] {
        for (int i = 0; i < count; ++i)
            if (!shapes[i].Matches()) return false;
        return true;
    };
    const auto veiled = [&] {
        const DWORD pid = Pid(Host());
        if (!pid || !Guard()) return false;
        for (int i = 0; i < count; ++i)
            if (!Veiled(shapes[i].bar) || UINT_PTR(GetPropW(shapes[i].bar, kVeil)) != pid) return false;
        return true;
    };
    const auto reveal = [&] {
        for (int i = 0; i < count; ++i) Need(ChangeShell(kReveal, i), "slide the shaped bar out");
        Expect("each shaped bar is actually veiled by its owner", veiled);
    };
    Start();
    Expect("each shaped monitor has a replacement", [&] { return Covered(count); });
    reveal();
    for (int i = 0; i < count; ++i) Need(ChangeShell(kRetract, i), "slide the shaped bar in");
    Expect("retraction restores each original region, including its hole",
           [&] { return Covered(count) && restored(); });
    reveal();
    auto previous = Watch(Host());
    Handle former = std::move(owner);
    Start();
    Expect("handover keeps each veil and changes its keeper", [&] {
        return Exited(previous, own::kHandedOver) && veiled() &&
               UINT_PTR(GetPropW(Host(), own::kBarReadyProp)) == Pid(Host());
    });
    End(former, "end previous owner after the veiled handover");
    auto bar = Watch(Host()), guard = Watch(Guard());
    Need(PostMessageW(Host(), own::kMsgHang, 0, 0), "stall the bar with its regions saved");
    Expect("bar cannot restore its own regions", [] { return Host() && Send(Host(), WM_NULL) == -1; }, 2000);
    End(owner, "stop synthetic owner while its shaped bar is stalled");
    Expect(
        "guard restores the exact region of every HWND",
        [&] { return Exited(bar, own::kStuck) && Exited(guard, 0) && Restored(kFixed) && restored(); }, 12000);
    FinishWindows();
}

void Rescue() {
    Windows();
    Values();
    Shape shape;
    shape.Capture(0);
    Start();
    Expect("owned bar ready for abrupt loss of both processes", [] { return Covered(); });
    Need(ChangeShell(kReveal), "expose the fake shell");
    Expect("bar covered before double loss", [] { return Veiled(Tray()) && GetPropW(Tray(), kUserState); });
    auto bar = Watch(Host()), guard = Watch(Guard());
    Need(PostMessageW(Host(), own::kMsgHang, 0, 0), "hold bar before ending its guard");
    Expect("the bar cannot launch a new guard", [] { return Host() && Send(Host(), WM_NULL) == -1; }, 2000);
    End(guard, "simulate guard loss");
    End(bar, "simulate simultaneous bar loss");
    End(owner, "stop synthetic owner");
    Expect("a missing owner is not a restored desktop",
           [] { return Bare() && Veiled(Tray()) && GetPropW(Tray(), kKeeper) && ReadShell(kFlags) == kHidden; });
    Values(R"(,"pill.enabled":false)");
    auto off = Serve();
    Expect("native mode rescues the orphaned auto-hide flag and exact region",
           [&] { return Exited(off, kNative) && Restored(kFixed) && shape.Matches(); });
    FinishWindows();
}

void SlowShell() {
    Windows();
    Values();
    Start();
    Expect("owned bar ready for a slow Windows taskbar", [] { return Covered(); });
    Need(ChangeShell(kStall), "stall the fake shell for 20 seconds");
    Expect("simulated Explorer stops responding", [] { return ReadShell(kFlags) == -1; }, 1500);
    End(owner, "stop during shell stall");
    // The guard must keep its recovery record until Explorer confirms the original bit.
    Expect("restore survives twenty seconds without a reply from Explorer", [] { return Restored(kFixed); }, 32000);
    FinishWindows();
}

void LateShell() {
    Windows();
    Compatibility island;
    island.StartLate();
    End(shellProcess, "end fake Explorer before losing the compatibility host");
    End(island.host, "lose compatibility host with Explorer absent");
    const auto listener = [] { return Find(own::guard::kRecoveryClass); };
    Expect("only the compatibility recovery listener survives",
           [&] { return Bare() && Pid(listener()) == island.guard.Pid(); });
    Need(WaitForSingleObject(island.guard.value, 3500) == WAIT_TIMEOUT && !Tray(),
         "the loan survives beyond the host's stop budget");
    shellProcess = Spawn(L"DrillWindows", L"hidden", true);
    Expect(
        "late Explorer is restored without a host or an active guard",
        [&] { return Exited(island.guard, 0) && Restored(kFixed); }, 12000);
    FinishWindows();

    const auto loseBoth = [] {
        Windows();
        Values();
        Start();
        Expect("fixed shell is temporarily hidden", [] { return Covered(); });
        auto bar = Watch(Host()), guard = Watch(Guard());
        End(shellProcess, "end fake Explorer before the owner");
        End(owner, "end owner without a Windows bar to restore");
        Expect("only recovery remains after the bar exits",
               [&] { return !Tray() && !bar.Running() && !Host() && guard.Running(); });
        return guard;
    };
    auto guard = loseBoth();
    const ULONGLONG returnAt = GetTickCount64() + 42000;
    Values(R"(,"pill.enabled":false)");
    auto off = Serve();
    Expect("a host cannot report a restored taskbar while Explorer is missing",
           [&] { return Exited(off, own::kFailed) && guard.Running(); });
    const DWORD before = Started();
    const ULONGLONG now = GetTickCount64();
    Need(WaitForSingleObject(guard.value, now < returnAt ? DWORD(returnAt - now) : 0) == WAIT_TIMEOUT &&
             Started() == before && Bare() && Pid(listener()) == guard.Pid(),
         "after 42 seconds one recovery process remains without a replacement or an active guard window");
    // This fake shell only notifies active bars. The backup timeout must work without a broadcast.
    shellProcess = Spawn(L"DrillWindows", L"hidden", true);
    Expect(
        "late Explorer loses the temporary bit and the recovery guard exits",
        [&] { return Exited(guard, 0) && Restored(kFixed); }, 12000);
    FinishWindows();

    guard = loseBoth();
    Expect("waiting recovery does not occupy the active guard slot",
           [&] { return Bare() && Pid(listener()) == guard.Pid(); });
    Start();
    Expect("a successor can start during recovery", [] { return Host() != nullptr; });
    shellProcess = Spawn(L"DrillWindows", L"hidden", true);
    Expect(
        "old recovery retires without undoing the new owner's claim", [&] { return Exited(guard, 0) && Covered(); },
        12000);
    Stop();
    FinishWindows();

    guard = loseBoth();
    Expect("recovery is listening for session end", [&] { return Pid(listener()) == guard.Pid(); });
    Need(PostMessageW(listener(), WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF), "notify only the private recovery window");
    Expect("session end releases recovery without a shell", [&] { return !guard.Running() && !listener(); });
}

void Changes() {
    Windows();
    const auto prefs = bloom::PrefsIn(R"({"transparency":"system","glassTransparency":74,"cardTransparency":69})");
    const own::Options theme{.glass = prefs.glass, .see = prefs.see, .cards = prefs.cards};
    const auto bar = own::LookOf(theme);
    const auto expected = bloom::GlassAt(bloom::LookFor(theme.style, theme.dark), 74, 69);
    Expect("the neutral pill tint preserves Bloom's glass and card levels",
           [&] { return bar.panel == expected.panel && bar.region.fill == expected.region.fill; });
    Need(ChangeShell(kTop) && ChangeShell(kZoomApp), "maximize an app below the top taskbar");
    const HWND zoomed = Find(kZoomWindow);
    const HWND placed = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"Drill.Placed",
                                        WS_POPUP | WS_VISIBLE, 50, 120, 300, 200, nullptr, nullptr, nullptr, nullptr);
    Values();
    Start();
    Expect("owned bar ready for settings changes", [] { return Covered(); });
    auto first = Watch(Host());
    const HWND pill = Pill(), guard = Guard();
    const auto asked = ReadShell(kHideRequests), writes = ReadShell(kWorkWrites), reservations = ReadShell(kRequests);
    RECT before{}, maximized{}, normal{};
    WINDOWPLACEMENT restore{sizeof(restore)};
    Need(GetWindowRect(pill, &before) && IsZoomed(zoomed) && GetWindowRect(zoomed, &maximized) &&
             GetWindowPlacement(zoomed, &restore) && GetWindowRect(placed, &normal),
         "measure the pill and both windows");
    ULONGLONG nextWrite = 0;
    int radius = 0;
    Expect("alignment moves the same pill during continuous edits without touching the shell", [&] {
        if (GetTickCount64() >= nextWrite) {
            Values(R"(,"pill.align":"left","pill.cornerRadius":)" + std::to_string(radius++ % 31));
            nextWrite = GetTickCount64() + 100;
        }
        if (radius < 2) return false;
        RECT after{};
        return GetWindowRect(pill, &after) && after.left < before.left && Pill() == pill && Guard() == guard &&
               Pid(Host()) == first.Pid() && ReadShell(kHideRequests) == asked && ReadShell(kWorkWrites) == writes;
    });
    Expect("the fixed pill keeps its reservation, maximized window and placed window", [&] {
        RECT current{};
        WINDOWPLACEMENT placement{sizeof(placement)};
        return Covered() && ReadShell(kRequests) == reservations && !GetPropW(zoomed, kZoomCount) && IsZoomed(zoomed) &&
               GetWindowRect(zoomed, &current) && EqualRect(&current, &maximized) &&
               GetWindowPlacement(zoomed, &placement) &&
               EqualRect(&placement.rcNormalPosition, &restore.rcNormalPosition) && GetWindowRect(placed, &current) &&
               EqualRect(&current, &normal);
    });
    const auto duringMiss = [&](HANDLE mode) {
        constexpr WPARAM kArrange = 5;
        Need(SetPropW(Tray(), kMissTray, mode) && Send(Host(), WM_TIMER, kArrange) == 0,
             "arrange during a missed tray lookup");
        RemovePropW(Tray(), kMissTray);
        return Pill() == pill && Covered() && GetPropW(Host(), own::kBarReadyProp) &&
               ReadShell(kRequests) == reservations && ReadShell(kWorkWrites) == writes &&
               !GetPropW(zoomed, kZoomCount);
    };
    const bool missedMain = duringMiss(HANDLE(1));
    const bool missedList = duringMiss(HANDLE(2));
    printf("tray lookup retained: main=%d list=%d\n", missedMain, missedList);
    Expect("a missed tray lookup preserves the pill, strip and work area", [&] { return missedMain && missedList; }, 0);
    const auto placements = ReadShell(kPlacements);
    const auto drag = GetTickCount64();
    for (int step = 0; step < 8; ++step) {
        const auto next = drag + 100 * step;
        const auto now = GetTickCount64();
        if (next > now) Sleep(DWORD(next - now));
        Values(R"(,"size.taskbarHeight":)" + std::to_string(57 + step));
    }
    Expect("eight height writes 100 ms apart reserve only the final height once", [&] {
        return Pill() == pill && ReadShell(kRequests) == reservations && ReadShell(kPlacements) == placements + 1 &&
               ReadShell(kHeight) == MulDiv(64, GetDpiForWindow(pill), 96);
    });
    Values(R"(,"size.taskbarHeight":72)");
    Expect("the last height wins in the running bar", [&] {
        RECT after{};
        if (Pid(Host()) != first.Pid() || !Covered() || ReadShell(kRequests) != reservations ||
            !GetWindowRect(pill, &after))
            return false;
        const LONG growth = (after.bottom - after.top) - (before.bottom - before.top);
        return std::abs(growth - MulDiv(72 - 56, GetDpiForWindow(pill), 96)) <= 1;
    });
    Expect("one height write moves the same strip once", [&] {
        return ReadShell(kRequests) == reservations && ReadShell(kPlacements) == placements + 2 &&
               ReadShell(kHeight) == MulDiv(72, GetDpiForWindow(pill), 96);
    });
    Values(R"(,"size.taskbarHeight":6)");
    Expect("a six-unit strip leaves two units of ink between its margins", [&] {
        RECT after{};
        return Covered() && GetWindowRect(pill, &after) &&
               after.bottom - after.top == MulDiv(2, GetDpiForWindow(pill), 96);
    });
    Expect("the original bar stays ready", [&] { return host::StandInReady(first.value, owner.Pid()); });
    DestroyWindow(placed);
    Stop();
    Expect("owner death drops a pending height and leaves no strip", [&] {
        return Exited(first, own::kStopped) && ReadShell(kPlacements) == placements + 2 && !ReadShell(kRegistered);
    });
    FinishWindows();
}

bool Overlay() {
    HWND tray = Tray();
    return tray && owner.Running() && Guard() && UINT_PTR(GetPropW(tray, kKeeper)) == Pid(Host()) &&
           AtRest(tray, true) && ReadShell(kFlags) == kHidden && ReadShell(kRegistered) == 0 &&
           ReadShell(kRequests) == 0 && ReadShell(kBroken) == 0;
}

void Hide() {
    Windows(true);
    Values();
    Start();
    Expect("Windows already auto-hides: no work area reserved",
           [] { return Overlay() && !Pill() && Visible(own::kEdgeClass).size() == 1; });
    const auto edges = Visible(own::kEdgeClass);
    RECT r{};
    Need(edges.size() == 1 && GetClientRect(edges.front(), &r) && r.bottom == 2 &&
             Send(edges.front(), WM_MOUSEMOVE, 0, MAKELPARAM(r.right / 2, 1)) == 0,
         "move over the fake reveal strip");
    Expect("revealed pill remains an overlay", [] { return Pill() && Overlay(); });
    Need(Send(Pill(), WM_MOUSELEAVE) == 0, "leave overlay");
    Expect("pill hides again without registering", [] { return !Pill() && Overlay(); });
    Stop(kHidden);
    Values(R"(,"autohide.enabled":false)");
    Start();
    // A fixed bar still shields the reveal line of the underlying Windows taskbar.
    Expect("explicitly fixed independent bar overrides auto-hide for this session only",
           [] { return Covered() && Pill() && Visible(own::kEdgeClass).size() == 1; });
    Need(Send(Pill(), WM_MOUSELEAVE) == 0, "leave fixed pill");
    Sleep(700);
    Expect("the reserved pill stays visible after the hide delay", [] { return Covered() && Pill(); });
    Stop(kHidden);
    FinishWindows();
}

LPARAM Item(HWND pill, WPARAM slot) {
    const LRESULT value = Send(pill, WM_GETOBJECT, slot, kItemPoint);
    return value > 0 ? LPARAM(value) : 0;
}

bool Order(const char* expected) {
    HWND pill = Pill();
    if (Send(pill, WM_GETOBJECT, 3, kItemPoint) != 4) return false;
    LONG before = -1;
    for (const char* p = expected; *p; ++p) {
        const LPARAM point = Item(pill, WPARAM(*p - 'A'));
        if (!point || LOWORD(point) <= before) return false;
        before = LOWORD(point);
    }
    return true;
}

void Drag(bool cancel) {
    HWND pill = Pill();
    const LPARAM from = Item(pill, 0), to = Item(pill, 2);
    Need(from && to && from != to && Send(pill, WM_LBUTTONDOWN, MK_LBUTTON, from) == 0 &&
             Send(pill, WM_MOUSEMOVE, MK_LBUTTON, to) == 0,
         "drag the first pin over the third");
    if (cancel) Need(Send(pill, WM_CANCELMODE) == 0, "cancel pin drag");
    Need(Send(pill, WM_LBUTTONUP, 0, to) == 0, "release pin drag");
}

void Pins() {
    Windows();
    Values();
    const auto file = Data() + L"\\standalone-pins.json";
    Start();
    Expect("command-line pin seed in order", [] { return Covered() && Order("ABC"); });
    Drag(true);
    Expect("cancelled preview neither reorders nor writes", [&] {
        return Order("ABC") && GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES &&
               GetLastError() == ERROR_FILE_NOT_FOUND;
    });
    Drag(false);
    Expect("committed rotation is drawn and saved to the fixture", [&] {
        const std::string bytes = own::ReadFileText(file);
        return Order("BCA") && bytes.find("\"Drill.B\"") < bytes.find("\"Drill.C\"") &&
               bytes.find("\"Drill.C\"") < bytes.find("\"Drill.A\"") && bytes.find("\"Drill.A\"") != bytes.npos;
    });
    Stop();
    Start();
    Expect("saved order wins over the original seed after restart", [] { return Covered() && Order("BCA"); });
    Stop();
    const auto saved = own::ReadFileText(file);
    Handle locked(CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    Need(locked.value != INVALID_HANDLE_VALUE, "simulate another program locking the pin file");
    Start();
    Expect("locked pin file shows a read-only fallback", [] { return Covered() && Order("ABC"); });
    Drag(false);
    Expect("dragging a fallback never commits it", [] { return Order("ABC"); });
    locked = {};
    Expect("the original order comes back without a restart",
           [&] { return Order("BCA") && own::ReadFileText(file) == saved; });
    Stop();
    Write(L"standalone-pins.json", R"({"version":1,"pins":[]})");
    Start();
    Expect("an explicit empty pin list suppresses the seed",
           [] { return Covered() && Send(Pill(), WM_GETOBJECT, 3, kItemPoint) == 1; });
    Stop();
    auto pin = [](WPARAM slot, bool allowed) {
        HWND pill = Pill();
        const LPARAM point = Item(pill, slot);
        Need(point && SetPropW(Tray(), L"Drill.PinMenu", HANDLE(1)) &&
                 Send(pill, WM_RBUTTONDOWN, MK_RBUTTON, point) == 0 && Send(pill, WM_RBUTTONUP, 0, point) == 0 &&
                 RemovePropW(Tray(), L"Drill.PinMenu") == (allowed ? HANDLE(3) : HANDLE(2)),
             "pin eligibility and command on the isolated menu");
    };
    Need(MoveFileW(file.c_str(), (file + L".empty").c_str()), "keep the empty fixture outside the active path");
    Need(SetPropW(Tray(), L"Drill.PinSource", HANDLE(4)), "supply duplicate Windows IDs");
    Start();
    Expect("duplicate pins cannot establish an order",
           [] { return Covered() && Send(Pill(), WM_GETOBJECT, 3, kItemPoint) == 2 && Item(Pill(), 1); });
    Need(SetPropW(Tray(), L"Drill.PinSource", HANDLE(1)), "keep Windows membership unconfirmed");
    Expect("mixed buttons are visible without a local file", [] { return Covered() && Order("ACB"); });
    Drag(false);
    pin(0, false);
    Need(GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND,
         "neither dragging nor a display-only button can start a list");
    pin(1, true);
    auto onlyRunning = [&] {
        const auto bytes = own::ReadFileText(file);
        return Covered() && Send(Pill(), WM_GETOBJECT, 3, kItemPoint) == 2 && Item(Pill(), 1) &&
               bytes.contains("Drill.B") && !bytes.contains("Drill.A") && !bytes.contains("Drill.C");
    };
    Expect("only the explicitly pinned running app starts the local list", onlyRunning);
    Need(SetPropW(Tray(), L"Drill.PinSource", HANDLE(2)), "restore Windows membership after the local edit");
    Stop();
    Start();
    Expect("the first local pin wins over Windows on restart", onlyRunning);
    Stop();
    const std::string follow = R"({"version":1,"windows":true})";
    Write(L"standalone-pins.json", follow);
    Need(SetPropW(Tray(), L"Drill.PinSource", HANDLE(3)), "interrupt the first pin read");
    Start();
    Expect("an incomplete list leaves only the running button",
           [] { return Covered() && Send(Pill(), WM_GETOBJECT, 3, kItemPoint) == 2 && Item(Pill(), 1); });
    Need(SetPropW(Tray(), L"Drill.PinSource", HANDLE(1)), "supply mixed taskbar buttons");
    Expect("unverified buttons are visible alongside the running app", [] { return Covered() && Order("ACB"); });
    pin(1, false);
    Need(own::ReadFileText(file) == follow, "a pre-existing follow choice cannot become a new local list");
    Drag(false);
    Expect("a drag cannot save unverified buttons", [&] { return Order("ACB") && own::ReadFileText(file) == follow; });
    Need(SetPropW(Tray(), L"Drill.PinSource", HANDLE(2)), "recover the pinned-list interface");
    Expect("a retry recovers pins but not the running button",
           [&] { return Order("CAB") && own::ReadFileText(file) == follow; });
    Drag(false);
    Expect("only verified pins are saved after recovery", [&] {
        const auto bytes = own::ReadFileText(file);
        return Order("ACB") && bytes.contains("Drill.A") && bytes.contains("Drill.C") && !bytes.contains("Drill.B");
    });
    Stop();
    RemovePropW(Tray(), L"Drill.PinSource");
    Write(L"standalone-pins.json", R"({"version":1,"pins":[{"id":"--bad"}]})");
    Start();
    Expect("an invalid list falls back to the isolated seed", [] { return Covered() && Order("ABC"); });
    Drag(false);
    Expect("damaged pins survive a drag until the file can be repaired",
           [&] { return Order("ABC") && own::ReadFileText(file) == R"({"version":1,"pins":[{"id":"--bad"}]})"; });
    Stop();
    FinishWindows();
}

// The program or library whose code a thread began in, for one that is still there.
std::wstring Began(HANDLE process, DWORD thread) {
    constexpr auto kWin32StartAddress = THREADINFOCLASS(9);
    using Query = NTSTATUS(NTAPI*)(HANDLE, THREADINFOCLASS, void*, ULONG, ULONG*);
    static const auto query =
        Query(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    void* start = nullptr;
    wchar_t file[MAX_PATH] = L"?";
    Handle handle(OpenThread(THREAD_QUERY_INFORMATION, FALSE, thread));
    if (handle.value && query && !query(handle.value, kWin32StartAddress, &start, sizeof(start), nullptr))
        K32GetMappedFileNameW(process, start, file, ARRAYSIZE(file));
    return PathFindFileNameW(file);
}

// A page that was told to close ends by itself. For one that stays, the log names every thread it has left, with
// Windows' own numbers for its state and for what it waits (KTHREAD_STATE and KWAIT_REASON). The window goes only
// after the page has asked Windows to end it, so without a window it is Windows that has not finished.
bool Ends(const Handle& page, HWND window) {
    if (WaitForSingleObject(page.value, kWait) == WAIT_OBJECT_0) return true;
    printf("the page that stays: window=%d open=%d", IsWindow(window), !!GetPropW(window, own::popups::kOpen));
    using Query = NTSTATUS(NTAPI*)(SYSTEM_INFORMATION_CLASS, void*, ULONG, ULONG*);
    const auto query =
        Query(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    std::vector<BYTE> list(16 << 20);
    Handle process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, page.Pid()));
    if (query && !query(SystemProcessInformation, list.data(), ULONG(list.size()), nullptr))
        for (const BYTE* at = list.data();;) {
            const auto& found = *reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(at);
            if (DWORD(UINT_PTR(found.UniqueProcessId)) == page.Pid()) {
                const auto threads = reinterpret_cast<const SYSTEM_THREAD_INFORMATION*>(&found + 1);
                printf(" handles=%lu threads=%lu", found.HandleCount, found.NumberOfThreads);
                for (ULONG i = 0; i < found.NumberOfThreads; ++i)
                    printf(" %ls:state=%lu,wait=%lu",
                           Began(process.value, DWORD(UINT_PTR(threads[i].ClientId.UniqueThread))).c_str(),
                           threads[i].ThreadState, threads[i].WaitReason);
            }
            if (!found.NextEntryOffset) break;
            at += found.NextEntryOffset;
        }
    printf("\n");
    return false;
}

// The spare starts on the primary monitor. Measure its own XAML popup, not the
// empty host strip, after the same press path used by the scripted folder actions.
void PreparedFolder() {
    const auto values = own::ReadFileText(Data() + L"\\values.json");
    const bool second = GetSystemMetrics(SM_CMONITORS) >= 2;
    for (UINT edge : {ABE_BOTTOM, ABE_LEFT, ABE_TOP}) {
        if (second && edge == ABE_LEFT) Need(ChangeShell(kSecondary, 1), "add the other monitor");
        const auto tray = second && edge != ABE_BOTTOM ? Find(own::kSecondTrayClass) : Tray();
        const auto target = HMONITOR(GetPropW(tray, L"TaskbarMonitor"));
        MONITORINFO info{sizeof(info)};
        Need(GetMonitorInfoW(target, &info), "locate the folder monitor");
        if (edge != ABE_BOTTOM)
            Write(L"values.json", values.substr(0, values.size() - 1) +
                                      (edge == ABE_LEFT ? R"(,"pill.edge":"left"})" : R"(,"pill.edge":"top"})"));
        HWND pill = nullptr, page = nullptr;
        RECT bar{};
        LPARAM point = 0;
        Await("move the group to its chosen edge", [&] {
            for (HWND w : Visible(own::kPillClass)) {
                if (MonitorFromWindow(w, MONITOR_DEFAULTTONULL) != target || !GetWindowRect(w, &bar)) continue;
                const auto& m = info.rcMonitor;
                const auto distance = edge == ABE_LEFT  ? bar.left - m.left
                                      : edge == ABE_TOP ? bar.top - m.top
                                                        : m.bottom - bar.bottom;
                if (distance >= 0 && distance < MulDiv(12, GetDpiForWindow(w), 96) && (point = Item(w, 7))) {
                    pill = w;
                    return true;
                }
            }
            return false;
        });
        Need(Item(pill, 9), "prepare a real folder page");
        Await("waiting page is not published", [&] {
            page = Find(own::kPageClass);
            return page && IsWindowVisible(page) && !GetPropW(page, own::popups::kOpen);
        });
        auto process = Watch(page);
        Need(Send(pill, WM_LBUTTONDOWN, MK_LBUTTON, point) == 0 && Send(pill, WM_LBUTTONUP, 0, point) == 0,
             "open a folder in the prepared process");
        Await("prepared folder touches the selected edge at the monitor DPI", [&] {
            if (GetPropW(page, own::popups::kOpen) != page) return false;
            for (HWND popup : Visible(L"Xaml_WindowedPopupClass")) {
                RECT box{};
                if (Pid(popup) != process.Pid() || MonitorFromWindow(popup, MONITOR_DEFAULTTONULL) != target ||
                    GetDpiForWindow(popup) != GetDpiForWindow(pill) || !GetWindowRect(popup, &box) || IsRectEmpty(&box))
                    continue;
                const auto gap = edge == ABE_LEFT  ? box.left - bar.right
                                 : edge == ABE_TOP ? box.top - bar.bottom
                                                   : bar.top - box.bottom;
                const auto center = edge == ABE_LEFT ? (box.top + box.bottom) / 2 - bar.top - HIWORD(point)
                                                     : (box.left + box.right) / 2 - bar.left - LOWORD(point);
                if (std::abs(gap) > 2 || std::abs(center) > 2) continue;
                printf("prepared edge %u, %u dpi, popup %ld,%ld to %ld,%ld\n", edge, GetDpiForWindow(popup), box.left,
                       box.top, box.right, box.bottom);
                return true;
            }
            return false;
        });
        Need(PostMessageW(page, WM_CLOSE, 0, 0) && Ends(process, page), "close the tested folder");
    }
    if (second) Need(ChangeShell(kSecondary, 0), "remove the other monitor");
    Write(L"values.json", values);
    Expect("prepared folders align on bottom, left and top, then release their strips",
           [] { return Covered() && !Find(own::kPageClass); });
}

bool FolderEdits(HWND page, bool& typed, const wchar_t* name) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IUIAutomation2> ui;
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationCondition> buttons;
    ComPtr<IUIAutomationElementArray> items;
    VARIANT type{};
    type.vt = VT_I4;
    type.lVal = UIA_ButtonControlTypeId;
    int count = 0;
    // A private desktop cannot take foreground focus from the input desktop.
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ui))) ||
        FAILED(ui->put_AutoSetFocus(FALSE)) || FAILED(ui->ElementFromHandle(page, &root)) ||
        FAILED(ui->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &buttons)) ||
        FAILED(root->FindAll(TreeScope_Descendants, buttons.Get(), &items)) || FAILED(items->get_Length(&count)))
        return false;
    ComPtr<IUIAutomationElement> rename;
    bool icon = false;
    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationElement> item;
        BSTR name = nullptr;
        BOOL enabled = FALSE;
        if (FAILED(items->GetElement(i, &item)) || FAILED(item->get_CurrentIsEnabled(&enabled)) || !enabled ||
            FAILED(item->get_CurrentName(&name)) || !name)
            continue;
        if (!wcscmp(name, L"이름 바꾸기") || !wcscmp(name, L"Rename")) rename = item;
        icon |= !wcscmp(name, L"아이콘 바꾸기") || !wcscmp(name, L"Change icon");
        SysFreeString(name);
    }
    ComPtr<IUIAutomationInvokePattern> invoke;
    if (!rename || !icon || FAILED(rename->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) ||
        !invoke || FAILED(invoke->Invoke()))
        return false;
    type.lVal = UIA_EditControlTypeId;
    ComPtr<IUIAutomationCondition> edit;
    if (FAILED(ui->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &edit))) return false;
    const auto until = GetTickCount64() + kWait;
    do {
        ComPtr<IUIAutomationElement> field;
        ComPtr<IUIAutomationValuePattern> value;
        if (SUCCEEDED(root->FindFirst(TreeScope_Descendants, edit.Get(), &field)) && field &&
            SUCCEEDED(field->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&value))) && value) {
            BSTR text = SysAllocString(name);
            typed = text && SUCCEEDED(value->SetValue(text));
            SysFreeString(text);
            break;
        }
        Sleep(20);
    } while (IsWindow(page) && GetTickCount64() < until);
    return true;
}

void SlowFolder() {
    folderBar = Watch(Host());
    HWND windows[8]{};
    for (auto& w : windows) {
        w = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"Drill.App", WS_POPUP | WS_VISIBLE, 50, 50,
                            200, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Need(w != nullptr, "supply desktop windows for live folder membership");
    }
    const auto pill = Pill();
    Expect(
        "deferred menus survive denied or pending focus but not a switch to another app",
        [&] {
            const auto prior = Tray();
            using own::app_menu::KeptForeground;
            const auto keep = [&](HWND front) { return KeptForeground(Pid(prior), front, Pid(pill)); };
            return keep(prior) && keep(pill) && keep(nullptr) && keep(windows[0]) && !keep(Guard()) &&
                   KeptForeground(Pid(Host()), pill, Pid(prior));
        },
        0);
    Expect(
        "a rejected rename can reopen only over its own page",
        [&] {
            using own::app_menu::CanRetryRename;
            return CanRetryRename(windows[0]) && !CanRetryRename(Tray()) && !CanRetryRename(pill) &&
                   !CanRetryRename(nullptr);
        },
        0);
    constexpr WPARAM kMinute = 2;
    // Queue both on the bar thread: the spare cannot be prepared before the minute tick.
    Need(
        Item(pill, 12) && PostMessageW(Host(), WM_TIMER, kMinute, 0) && PostMessageW(pill, WM_GETOBJECT, 9, kItemPoint),
        "enable real folder presses, advance the minute and prepare the first page");
    enum { kFolder, kMenu, kSlowBar, kUnpin };
    for (auto test : {kFolder, kSlowBar, kUnpin, kMenu}) {
        const bool menu = test == kMenu || test == kUnpin;
        HWND page = nullptr;
        Await(test == kFolder ? "the first folder helper is ready"
              : menu          ? "the folder menu helper is ready"
                              : "the slow bar's folder helper is ready",
              [&] {
                  if (!folderBar.Running()) Fail("folder bar exited while waiting for its helper");
                  page = Find(own::kPageClass);
                  return page && IsWindowVisible(page) && !GetPropW(page, own::popups::kOpen);
              });
        if (test == kFolder)
            Expect(
                "the same bar survives a minute tick with real folder presses enabled",
                [] { return Pid(Host()) == folderBar.Pid() && folderBar.Running(); }, 0);
        auto process = Watch(page);
        const auto at = Item(pill, 7);
        if (test == kSlowBar)
            Need(Item(pill, 13), "delay the first query on the pill");
        else
            Need(SetPropW(Tray(), L"Drill.SlowPrepare", HANDLE(1)), "delay the replacement helper");
        Need(at && !Send(pill, menu ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, menu ? MK_RBUTTON : MK_LBUTTON, at) &&
                 !Send(pill, menu ? WM_RBUTTONUP : WM_LBUTTONUP, 0, at),
             "press the folder");
        auto open = [&] {
            if (GetPropW(page, own::popups::kOpen) != page) return false;
            for (auto w : Visible(L"Xaml_WindowedPopupClass"))
                if (Pid(w) == process.Pid()) return true;
            return false;
        };
        if (test == kSlowBar) {
            Await("folder opens after a slow answer from the pill", open);
            Need(Item(pill, 16), "delay the live membership refresh");
            Sleep(650);
            Expect(
                "the folder survives a 950 ms opening reply and a 320 ms live query",
                [&] { return Item(pill, 14) && open(); }, 0);
        } else {
            Await(menu ? "folder menu opens" : "folder opens", open);
            Await("replacement preparation started", [] { return !GetPropW(Tray(), L"Drill.SlowPrepare"); });
            Sleep(650);  // the 320 ms launch and several live membership refreshes
            Need(open(), "slow replacement must not close the live folder");
        }
        if (menu) {
            // Keep UI Automation off the thread that owns the other test windows and synchronously sends presses.
            const auto desk = GetThreadDesktop(GetCurrentThreadId());
            bool edits = false, typed = false;
            std::thread([&] {
                if (!SetThreadDesktop(desk) || !Hidden(desktop) ||
                    FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
                    return;
                edits = FolderEdits(page, typed, test == kUnpin ? L"Across pins" : L"Drill renamed");
                CoUninitialize();
            }).join();
            const auto state = Data() + L"\\standalone\\state.json";
            if (test == kUnpin) {
                Need(edits, "open the name field of the folder menu");
                Need(typed, "set the folder name before unpinning");
                Need(own::ReadFileText(state).contains("Drill.A.lnk"), "find the unrelated shortcut on the bar");
                Need(Item(pill, 18), "unpin an unrelated shortcut with the name field open");
                Await("unpin published", [&] {
                    const auto current = own::ReadFileText(state);
                    return current.contains("Drill.B.lnk") && !current.contains("Drill.A.lnk");
                });
                Need(open() && PostMessageW(page, WM_CLOSE, 0, 0), "commit the name after unpinning");
                Expect("rename survives an unrelated pin change while editing",
                       [&] { return own::ReadFileText(state).contains("Across pins"); });
            } else {
                Expect(
                    "folder and menu survive a 320 ms helper start with Rename and Change icon enabled",
                    [&] { return edits; }, 0);
                Need(typed, "set the folder name through its value pattern");
                const auto running = Item(pill, 15);
                const auto ticket = GetPropW(pill, own::popups::kTicket);
                Need(running && !Send(pill, own::access::kRequest, running - 1) &&
                         GetPropW(pill, own::popups::kTicket) != ticket,
                     "switch directly from the name field to the running folder");
                Expect("invoking another folder commits the typed name",
                       [&] { return own::ReadFileText(state).contains("Drill renamed"); });
            }
        } else
            Need(PostMessageW(page, WM_CLOSE, 0, 0), "close the live folder");
        Need(Ends(process, page), "folder page exited");
    }
    folderBar = {};
    for (auto w : windows) DestroyWindow(w);
}

void GroupSettings(bool running = true, bool places = true) {
    const auto source = Data() + L"\\sources";
    Need(MakeFolder(source), "create isolated group root");
    std::wstring slash = source;
    std::replace(slash.begin(), slash.end(), L'\\', L'/');
    const int n = WideCharToMultiByte(CP_UTF8, 0, slash.data(), int(slash.size()), nullptr, 0, nullptr, nullptr);
    std::string path(n, ' ');
    Need(n > 0 &&
             WideCharToMultiByte(CP_UTF8, 0, slash.data(), int(slash.size()), path.data(), n, nullptr, nullptr) == n,
         "encode isolated group root");
    Write(L"values.json",
          std::string(R"({"taskbar.mode":"own","start.mode":"hidden","pill.theme":"dark",)") +
              R"("folders.enabled":true,"folders.mergeDelay":250,"folders.autoRunning":)" +
              (running ? "true," : "false,") + R"("taskbar.placeWindows":)" + (places ? "true," : "false,") +
              R"("media.enabled":false,"pill.glass":false,"autohide.slide":false,"island.enabled":false,)" +
              R"("usage.enabled":false,"folders.foldersPath":")" + path + R"("})");
}

// Exercise the actual input, background book, pin store and published order together.
// All shortcuts point at plain text fixtures. The fake shell cannot launch them.
void GroupDrill() {
    Windows();
    const auto explorer = own::identity::WindowKey(L"{F38BF404-1D43-42F2-9305-67DE0B28FC23}\\explorer.exe", {});
    const auto member = own::identity::Keys({.recorded = L"Microsoft.Windows.Explorer"});
    const auto folder =
        own::identity::Keys({.target = explorer, .recorded = L"Microsoft.Windows.Explorer", .arguments = true});
    Expect("a shell shortcut but not a folder command shares the known-folder window key", [&] {
        return std::ranges::find(member, explorer) != member.end() && folder.empty() &&
               own::identity::Keys({.recorded = L"Microsoft.Windows.Explorer", .arguments = true}).empty();
    });
    GroupSettings();
    for (const auto* name : {L"Drill.A.exe", L"Drill.B.exe", L"Drill.C.exe"}) Write(name, "fixture");
    Write(L"standalone-pins.json", R"({"version":1,"windows":true})");
    const auto store = Data() + L"\\standalone-pins.json", published = Data() + L"\\standalone\\state.json";
    const auto saved = own::ReadFileText(store);
    Need(SetPropW(Tray(), L"Drill.PinSource", HANDLE(5)), "select synthetic folder pins");
    Start();
    auto linkOrder = [&](const char* first, const char* last) {
        const auto state = own::ReadFileText(published);
        return state.find(first) < state.find(last) && state.contains(last);
    };
    auto drag = [&](WPARAM from, WPARAM to, bool cancel) {
        auto pill = Pill();
        const LPARAM a = Item(pill, from), b = Item(pill, to);
        Need(a && b && Send(pill, WM_LBUTTONDOWN, MK_LBUTTON, a) == 0 && Send(pill, WM_MOUSEMOVE, MK_LBUTTON, b) == 0,
             "start folder dwell");
        if (!cancel) Write(L"prefs.json", "{}");  // Unrelated writes must not cancel a held app.
        Sleep(430);                               // Includes both the merge dwell and the settings debounce.
        if (cancel) Need(Send(pill, WM_CANCELMODE) == 0, "cancel armed merge");
        Need(Send(pill, WM_LBUTTONUP, 0, b) == 0, "release over neighbour");
    };
    auto popup = [](WPARAM slot, UINT_PTR mode) {
        HWND pill = Pill();
        const LPARAM point = Item(pill, slot);
        Need(point && SetPropW(Tray(), L"Drill.FolderInput", HANDLE(mode)) &&
                 Send(pill, WM_LBUTTONDOWN, MK_LBUTTON, point) == 0 && Send(pill, WM_LBUTTONUP, 0, point) == 0,
             "ask for a folder page");
    };
    Expect("original three verified pins",
           [&] { return Covered() && Order("ABC") && linkOrder("Drill.A", "Drill.C"); });
    drag(0, 1, true);
    Expect("cancelling an armed merge leaves original pins",
           [&] { return Order("ABC") && own::ReadFileText(store) == saved; });
    drag(0, 1, false);
    Expect("two apps make a local folder and save once", [&] {
        return Item(Pill(), 7) && !Item(Pill(), 0) && !Item(Pill(), 1) && Item(Pill(), 2) &&
               linkOrder("Drill.B.lnk", "Drill.A.lnk") && own::ReadFileText(store) != saved;
    });
    const auto version = [&] {
        const auto order = own::ReadFileText(store);
        constexpr std::string_view prefix = "TaskbarFolders.Local.";
        const auto at = order.find(prefix);
        Need(at != order.npos, "find the generated folder in the saved order");
        const auto token = order.substr(at + prefix.size(), 32);
        return Data() + L"\\groups\\" + std::wstring(token.begin(), token.end());
    };
    const auto original = version();
    Need(GetFileAttributesW(original.c_str()) != INVALID_FILE_ATTRIBUTES, "original version exists");
    drag(2, 7, false);
    Expect("third app joins the same group",
           [&] { return Item(Pill(), 7) && !Item(Pill(), 2) && linkOrder("Drill.A.lnk", "Drill.C.lnk"); });
    popup(7, 1);
    Expect("popup order applied once and second use of the ticket ignored",
           [&] { return linkOrder("Drill.A.lnk", "Drill.B.lnk") && Send(Pill(), WM_GETOBJECT, 3, kItemPoint) == 2; });
    const auto grouped = own::ReadFileText(store);
    const auto extracted = version();
    PreparedFolder();
    Stop();
    Need(SetPropW(Tray(), L"Drill.Explorer", HANDLE(1)), "one unpinned Explorer window");
    Start();
    Expect("saved folder plus unpinned Explorer in Running, not on the bar", [&] {
        return Covered() && Item(Pill(), 7) && Item(Pill(), 8) && Send(Pill(), WM_GETOBJECT, 3, kItemPoint) == 3 &&
               own::ReadFileText(store) == grouped &&
               own::ReadFileText(published).contains("Microsoft.Windows.Explorer");
    });
    popup(8, 3);
    Expect("running group page sees a live membership revision", [] { return GetPropW(Tray(), L"Drill.SawRunning"); });
    Stop();
    RemovePropW(Tray(), L"Drill.Explorer");
    Start();
    Expect("last window closed removes only Running", [] { return Covered() && Item(Pill(), 7) && !Item(Pill(), 8); });
    popup(7, 2);
    Expect("index zero can be extracted without dissolving the two others", [&] {
        return Item(Pill(), 7) && Send(Pill(), WM_GETOBJECT, 3, kItemPoint) == 3 &&
               own::ReadFileText(store).contains("Drill.A.lnk") && linkOrder("Drill.B.lnk", "Drill.C.lnk");
    });
    Expect("a save retires the superseded version but keeps the separately pinned link's version", [&] {
        return GetFileAttributesW(original.c_str()) == INVALID_FILE_ATTRIBUTES &&
               GetLastError() == ERROR_FILE_NOT_FOUND &&
               GetFileAttributesW(extracted.c_str()) != INVALID_FILE_ATTRIBUTES;
    });
    Stop();
    // Try the same operation from the menu. A pin hiding an unchanged original is not an edit.
    Write(L"standalone-pins.json", grouped);
    Need(SetPropW(Tray(), L"Drill.Explorer", HANDLE(1)), "restore the second folder for the rename");
    Start();
    Expect("original three-member version still opens",
           [&] { return Covered() && Item(Pill(), 7) && linkOrder("Drill.A.lnk", "Drill.C.lnk"); });
    popup(7, 4);
    Expect("menu extraction persists a new two-member version", [&] {
        const std::string prefix = "TaskbarFolders.Local.";
        const auto start = grouped.find(prefix);
        const auto now = own::ReadFileText(store);
        return start != grouped.npos && now.contains(prefix) &&
               !now.contains(grouped.substr(start, prefix.size() + 32)) && now.contains("Drill.A.lnk") &&
               linkOrder("Drill.B.lnk", "Drill.C.lnk");
    });
    SlowFolder();
    struct Edit {
        std::wstring id;
        std::string text;

        std::wstring File(const wchar_t* type) const { return L"standalone\\inbox\\" + id + type; }
        bool Made() const {
            return own::ReadFileText(Data() + L"\\standalone\\outbox\\" + id + L".json").contains("\"ok\": true");
        }
    };
    // An edit of the folders as this bar has published them. The settings editor and the pages send the same request.
    const auto edit = [&](const std::string& verb, const std::string& args) {
        host::json::Value state;
        Await("the current owner has published its folders", [&] {
            return host::json::Parse(own::ReadFileText(published), state) && state.Get(L"pid").AsInt(0) == Pid(Host());
        });
        SYSTEMTIME now{};
        GetSystemTime(&now);
        const auto id = host::Format(L"%04u%02u%02uT%02u%02u%02u%03u-0001", now.wYear, now.wMonth, now.wDay, now.wHour,
                                     now.wMinute, now.wSecond, now.wMilliseconds);
        return Edit{id, R"({"id":")" + host::Narrow(id) + R"(","pid":)" + std::to_string(Pid(Host())) +
                            R"(,"revision":")" + host::Narrow(state.Get(L"revision").AsString()) + R"(","cmd":")" +
                            verb + R"(","args":)" + args + "}"};
    };
    // A page gives the file its final name, which is what wakes the bar, before it lets go of it.
    const auto renameHeld = [&](const std::string& from, const std::string& to, DWORD ms) {
        const auto sent = edit("rename", R"({"folder":")" + from + R"(","name":")" + to + R"("})");
        const auto folder = Data() + L"\\";
        bloom::StagedFile file(folder + sent.File(L".json"), folder + sent.File(L".tmp"));
        Need(file && file.Write(sent.text) && file.Rename(false), "send an edit and keep hold of its file");
        Sleep(ms);
        return sent;
    };
    constexpr DWORD kBrieflyMs = 100;
    constexpr DWORD kLongMs = 2000;  // more than the bar tries in one go, also if other changes wake it meanwhile
    const auto brief = renameHeld("Drill renamed", "Drill held", kBrieflyMs);
    Expect("an edit is made although its writer still holds the file", [&] { return brief.Made(); });
    const auto lasting = renameHeld("Drill held", "Drill renamed", kLongMs);
    Expect("an edit is made although its writer holds the file for long", [&] { return lasting.Made(); });
    RemovePropW(Tray(), L"Drill.Explorer");
    const auto renamed = own::ReadFileText(store);
    const auto removed = version();
    const auto link = removed + L"\\Drill renamed\\Drill.B.lnk";
    enum { kDelete, kDissolve, kUnpin, kWindows };
    for (auto action : {kDelete, kDissolve, kUnpin, kWindows}) {
        if (action != kDelete) {
            Write(L"standalone-pins.json", renamed);
            Start();
        }
        Await("the current owner has published the folder", [&] {
            host::json::Value state;
            const auto bytes = own::ReadFileText(published);
            return Covered() && Item(Pill(), 7) && bytes.contains("Drill renamed") && host::json::Parse(bytes, state) &&
                   state.Get(L"pid").AsInt(0) == Pid(Host());
        });
        if (action == kDelete || action == kDissolve) {
            const auto sent = edit(action == kDelete ? "delete" : "dissolve", R"({"folder":"Drill renamed"})");
            Write(sent.File(L".json").c_str(), sent.text);
            Await("the editor receives the folder change", [&] { return sent.Made(); });
        } else {
            Need(Item(Pill(), action == kUnpin ? 19 : 20), "unpin or restore through the bar keyboard handler");
        }
        Await("the saved and published orders no longer contain the folder", [&] {
            // Keyboard actions have no editor reply. Publication follows retirement on the folder worker.
            if (action == kUnpin || action == kWindows) {
                const auto snapshot = own::ReadFileText(published);
                if (snapshot.empty() || snapshot.contains("Drill renamed")) return false;
            }
            const auto order = own::ReadFileText(store);
            return !Item(Pill(), 7) && !order.empty() && !order.contains("TaskbarFolders.Local.") &&
                   (action != kWindows || (Order("ABC") && order.contains("\"windows\": true"))) &&
                   (action != kDissolve || order.contains("Drill.B.lnk"));
        });
        Stop();
        if (GetFileAttributesW(link.c_str()) == INVALID_FILE_ATTRIBUTES) break;
    }
    Expect(
        "delete, dissolve, unpin and Windows restore keep the folder and the extracted link's version",
        [&] {
            return GetFileAttributesW(link.c_str()) != INVALID_FILE_ATTRIBUTES &&
                   GetFileAttributesW(extracted.c_str()) != INVALID_FILE_ATTRIBUTES;
        },
        0);
    FinishWindows();
    // Local groups require this shell's PinSource. Keep the result without overriding the next shell's pin seed.
    Need(MoveFileW(store.c_str(), (store + L".groups").c_str()), "retire the group-only pin fixture");
}

// Folders like a real taskbar's: shortcuts to different Windows programs, some of them running, among windows of
// other apps. The page reads its own names, pictures and windows. Nothing in a folder is pressed or started.
struct OpeningFixture {
    static constexpr int kSizes[] = {3, 6, 9};
    static constexpr int kFolders = int(std::size(kSizes));
    static constexpr PCWSTR kPrograms[] = {
        L"notepad.exe", L"charmap.exe", L"cleanmgr.exe", L"control.exe",  L"dfrgui.exe",   L"eventvwr.exe",
        L"magnify.exe", L"mmc.exe",     L"msconfig.exe", L"msinfo32.exe", L"narrator.exe", L"osk.exe",
        L"perfmon.exe", L"resmon.exe",  L"taskmgr.exe",  L"mstsc.exe",    L"dxdiag.exe",   L"printui.exe"};
    // Apps every Windows has, for the folder of running apps.
    static constexpr wchar_t kSettings[] =
        L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel";
    static constexpr PCWSTR kOthers[] = {L"Microsoft.Windows.Explorer", L"Microsoft.Windows.ControlPanel",
                                         L"Microsoft.Windows.Shell.RunDialog", kSettings,
                                         L"Microsoft.Windows.AdministrativeTools"};
    static constexpr int kWindowsOfOthers = 4;
    std::vector<std::wstring> open;  // one app ID for each window
    std::thread apps;
    DWORD appsThread = 0;

    static std::wstring Id(int app) { return L"Drill.App." + std::to_wstring(app); }

    static bool Window(const std::wstring& id, size_t arrival) {
        using Microsoft::WRL::ComPtr;
        const HWND w = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOACTIVATE, L"STATIC", id.c_str(), WS_POPUP | WS_VISIBLE,
                                       50, 50, 200, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ComPtr<IPropertyStore> store;
        PROPVARIANT value{};
        value.vt = VT_LPWSTR;
        value.pwszVal = const_cast<PWSTR>(id.c_str());
        return w && SetPropW(w, kCrowd, HANDLE(arrival)) &&
               SUCCEEDED(SHGetPropertyStoreForWindow(w, IID_PPV_ARGS(&store))) &&
               SUCCEEDED(store->SetValue(PKEY_AppUserModel_ID, value)) && SUCCEEDED(store->Commit());
    }

    // The bar asks these windows for their icons while the driver waits for the bar, so they answer on their own
    // thread.
    void OpenWindows() {
        const auto desk = GetThreadDesktop(GetCurrentThreadId());
        Handle ready(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        bool made = false;
        apps = std::thread([&, all = open] {
            if (SetThreadDesktop(desk) && SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
                made = true;
                for (size_t i = 0; i < all.size(); ++i) made = made && Window(all[i], i + 1);
            }
            appsThread = GetCurrentThreadId();
            SetEvent(ready.value);
            // The windows go with their thread.
            for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) DispatchMessageW(&m);
        });
        Need(WaitForSingleObject(ready.value, kWait) == WAIT_OBJECT_0 && made, "supply the app windows");
    }

    static std::string Bytes(const std::wstring& text) {
        return {reinterpret_cast<const char*>(text.data()), text.size() * sizeof(wchar_t)};
    }

    static void Shortcut(const std::wstring& link, const std::wstring& program) {
        using Microsoft::WRL::ComPtr;
        ComPtr<IShellLinkW> shell;
        ComPtr<IPersistFile> file;
        Need(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell))) &&
                 SUCCEEDED(shell->SetPath(program.c_str())) && SUCCEEDED(shell.As(&file)) &&
                 SUCCEEDED(file->Save(link.c_str(), TRUE)),
             "write a shortcut of the timing folders");
    }

    static std::wstring Program(int index) {
        wchar_t system[MAX_PATH];
        Need(GetSystemDirectoryW(system, ARRAYSIZE(system)), "find the programs of Windows");
        return std::wstring(system) + L"\\" + kPrograms[index];
    }

    static std::wstring Place(int folder) {
        return L"groups\\" + std::wstring(32, wchar_t(L'a' + folder)) + L"\\Timing " + std::to_wstring(folder + 1);
    }

    // The first shortcut of the first folder starts another program.
    static void Change() { Shortcut(Data() + L"\\" + Place(0) + L"\\" + Id(0) + L".lnk", Program(1)); }

    void Build() {
        Need(MakeFolder(Data() + L"\\groups"), "create the timing folders");
        std::string pins;
        int app = 0;
        for (int folder = 0; folder < kFolders; ++folder) {
            const std::wstring place = Place(folder), version = place.substr(0, place.rfind(L'\\'));
            Need(MakeFolder(Data() + L"\\" + version) && MakeFolder(Data() + L"\\" + place), "create a timing folder");
            std::wstring order, ids;
            for (int i = 0; i < kSizes[folder]; ++i, ++app) {
                const std::wstring name = Id(app) + L".lnk";
                Shortcut(Data() + L"\\" + place + L"\\" + name, Program(app));
                order += name + L"\n";
                ids += name + L"\t" + Id(app) + L"\n";
                if (i % 2 == 0) open.push_back(Id(app));
            }
            Write((place + L"\\.order").c_str(), Bytes(order));
            Write((place + L"\\.appids").c_str(), Bytes(ids));
            Write((place + L"\\.icon").c_str(), Bytes(L"auto"));
            pins += std::string(pins.empty() ? "" : ",") + R"({"id":"TaskbarFolders.Local.)" +
                    std::string(32, char('a' + folder)) + R"("})";
        }
        for (const auto* id : kOthers)
            for (int i = 0; i < kWindowsOfOthers; ++i) open.push_back(id);
        OpenWindows();
        Write(L"standalone-pins.json", R"({"version":1,"pins":[)" + pins + "]}");
    }

    ~OpeningFixture() {
        if (!apps.joinable()) return;
        PostThreadMessageW(appsThread, WM_QUIT, 0, 0);
        apps.join();
    }
};

double Percentile(std::vector<double> values, double share) {
    if (values.empty()) return 0;
    std::ranges::sort(values);
    return values[size_t(share * double(values.size() - 1) + 0.5)];
}

// A bar with the folders of the fixture, whose presses open the real page.
template <class Run>
void WithOpeningFolders(Run run) {
    Need(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "prepare the shell for the timing folders");
    Windows();
    GroupSettings();
    {
        OpeningFixture fixture;
        fixture.Build();
        Need(SetPropW(Tray(), L"Drill.PinSource", HANDLE(5)) && SetPropW(Tray(), kCrowd, HANDLE(1)),
             "select the timing fixture");
        Start();
        Expect("the timing folders and the folder of running apps are on the bar", [] {
            return Covered() && Send(Pill(), WM_GETOBJECT, OpeningFixture::kFolders - 1, kFolderItem) > 0 &&
                   Item(Pill(), 8);
        });
        Need(Item(Pill(), 12) && Item(Pill(), 9), "enable real folder presses and prepare the first page");
        folderBar = Watch(Host());
        run(fixture);
        folderBar = {};
        Stop();
        for (auto name : {kCrowd, kOpenFolder, L"Drill.PinSource"}) RemovePropW(Tray(), name);
    }
    FinishWindows();
    CoUninitialize();
}

// When a folder's popup was on the screen, seen from outside while a test presses.
struct PopupWatch {
    struct Change {
        ULONGLONG at;
        bool shown;
    };
    std::vector<Change> changes;  // read them once the watch has ended
    std::atomic<bool> end = false;
    std::thread thread;

    static bool Shown() {
        for (HWND popup = nullptr; (popup = FindWindowExW(nullptr, popup, L"Xaml_WindowedPopupClass", nullptr));)
            if (IsWindowVisible(popup) && Member(Pid(popup))) return true;
        return false;
    }

    PopupWatch() {
        thread = std::thread([this, desk = GetThreadDesktop(GetCurrentThreadId())] {
            if (!SetThreadDesktop(desk)) return;
            for (bool before = false; !end; Sleep(2))
                if (const bool now = Shown(); now != before) changes.push_back({GetTickCount64(), before = now});
        });
    }
    void End() {
        end = true;
        if (thread.joinable()) thread.join();
    }
    ~PopupWatch() { End(); }
};

// Presses one item so many times, `apart` ms from one to the next, and tells when each was let go.
std::vector<ULONGLONG> Tap(HWND pill, LPARAM point, int presses, DWORD apart) {
    constexpr DWORD kHeldMs = 40;
    std::vector<ULONGLONG> released;
    const auto start = GetTickCount64();
    ULONGLONG last = 0;
    bool twice = false;
    for (int i = 0; i < presses; ++i) {
        const auto due = start + ULONGLONG(i) * apart;
        while (GetTickCount64() < due) Sleep(1);
        // Windows makes the second of two close presses a double-click, and the third a press again.
        const auto now = GetTickCount64();
        twice = !twice && last && now - last <= GetDoubleClickTime();
        last = now;
        Need(!Send(pill, twice ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN, MK_LBUTTON, point), "press the item");
        Sleep(kHeldMs);
        Need(!Send(pill, WM_LBUTTONUP, 0, point), "release the item");
        released.push_back(GetTickCount64());
    }
    return released;
}

void CloseFolder() {
    for (HWND page = nullptr; (page = FindWindowExW(nullptr, page, own::kPageClass, nullptr));)
        if (GetPropW(page, own::popups::kOpen)) PostMessageW(page, WM_CLOSE, 0, 0);
}

// Every press on a folder is to turn its popup over, however soon it follows, so an odd number must leave it open.
void Taps() {
    constexpr DWORD kApart[] = {60, 90, 180, 400};  // from one press to the next
    constexpr int kMost = 5;
    constexpr DWORD kSettleMs = 1000;
    WithOpeningFolders([&](OpeningFixture&) {
        const auto rest = [&] {
            CloseFolder();
            Await("a page waits for the first press", [] {
                const auto page = Find(own::kPageClass);
                return !PopupWatch::Shown() && page && IsWindowVisible(page) && !GetPropW(page, own::popups::kOpen);
            });
            Sleep(kSettleMs);
        };
        bool all = true;
        for (const DWORD apart : kApart) {
            int right = 0, shown = 0, asked = 0;
            std::vector<double> waits;
            for (int presses = 2; presses <= kMost; ++presses) {
                rest();
                const auto pill = Pill();
                // One with files of its own, and in turn the folder of running apps, which needs no lookup.
                const LPARAM point = presses % 4 < 2 ? Item(pill, 8) : Send(pill, WM_GETOBJECT, 1, kFolderItem);
                Need(point > 0, "find the folder to press");
                PopupWatch watch;
                const auto start = GetTickCount64();
                const auto released = Tap(pill, point, presses, apart);
                Sleep(kSettleMs);
                watch.End();
                const bool open = PopupWatch::Shown(), wanted = presses % 2;
                right += open == wanted;
                asked += (presses + 1) / 2;
                printf("  %3lu ms apart, %d presses: %s%s |", apart, presses, open ? "open" : "closed",
                       open == wanted ? "" : " WRONG");
                for (const auto& change : watch.changes) {
                    printf(" %s%lld", change.shown ? "+" : "-", (long long)(change.at - start));
                    if (!change.shown) continue;
                    ++shown;
                    const auto from = std::ranges::upper_bound(released, change.at);
                    if (from != released.begin()) waits.push_back(double(change.at - *std::prev(from)));
                }
                printf("\n");
                fflush(stdout);
                all &= open == wanted;
            }
            printf("%3lu ms apart: %d of %d end as pressed, %d of %d openings seen, %.0f / %.0f ms after the release\n",
                   apart, right, kMost - 1, shown, asked, Percentile(waits, 0.5), Percentile(waits, 0.9));
            fflush(stdout);
        }
        Expect("the last press of a folder decides whether it is open", [&] { return all; }, 0);
        rest();
        const auto pill = Pill();
        const LPARAM point = Send(pill, WM_GETOBJECT, 1, kFolderItem);
        const auto press = [&] {
            Need(!Send(pill, WM_LBUTTONDOWN, MK_LBUTTON, point) && !Send(pill, WM_LBUTTONUP, 0, point),
                 "press the folder");
        };
        press();
        Await("the folder opens", [] { return PopupWatch::Shown(); });
        Need(Item(pill, 21), "let the next lookup of a folder take long");
        press();
        press();
        Sleep(kSettleMs);
        Expect("a press opens a folder again while the last lookup still runs", [] { return PopupWatch::Shown(); }, 0);
        rest();
    });
}

// The page of an open folder carries an app of it past its own window and asks the bar what letting go would do there.
void Carries() {
    using own::folder_drag::Landing;
    using own::folder_drag::Spot;
    WithOpeningFolders([](OpeningFixture&) {
        const auto pill = Pill();
        const auto place = [&](WPARAM folder) { return Send(pill, WM_GETOBJECT, folder, kFolderItem); };
        const auto middle = [&](WPARAM folder) {
            const LPARAM point = place(folder);
            POINT at{short(LOWORD(point)), short(HIWORD(point))};
            Need(point > 0 && ClientToScreen(pill, &at), "find a folder on the screen");
            return at;
        };
        const POINT open = middle(0), other = middle(1);
        Need(!Send(pill, WM_LBUTTONDOWN, MK_LBUTTON, place(0)) && !Send(pill, WM_LBUTTONUP, 0, place(0)),
             "press the folder");
        Await("the folder opens", [] { return PopupWatch::Shown(); });
        const auto ticket = LPARAM(GetPropW(Tray(), kOpenFolder));
        const auto over = [&](POINT at, LPARAM with) {
            return Spot::Read(UINT_PTR(Send(pill, own::app_menu::kCarried, WPARAM(DWORD(MAKELONG(at.x, at.y))), with)));
        };
        const auto same = [](POINT a, POINT b) { return abs(a.x - b.x) <= 1 && abs(a.y - b.y) <= 1; };
        Expect(
            "an app over its own folder goes back",
            [&] {
                const auto spot = over(open, ticket);
                return spot.landing == Landing::kBack && same(spot.at, open);
            },
            0);
        Expect(
            "over the middle of another folder it goes into that one",
            [&] {
                const auto spot = over(other, ticket);
                return spot.landing == Landing::kInto && same(spot.at, other);
            },
            0);
        const LONG pitch = other.x - open.x;
        Expect(
            "near the edge of a button it goes between two",
            [&] {
                const auto spot = over({other.x - pitch * 2 / 5, other.y}, ticket);
                return spot.landing == Landing::kBetween && spot.at.x > open.x && spot.at.x < other.x;
            },
            0);
        Expect(
            "off the bar it goes beside its folder",
            [&] {
                const auto spot = over({other.x, other.y - 4 * pitch}, ticket);
                return spot.landing == Landing::kBeside && spot.at.x > open.x && spot.at.x < other.x;
            },
            0);
        Expect("another page gets no answer", [&] { return over(other, ticket + 1).landing == Landing::kUnknown; }, 0);
    });
}

// The windows of one app on the driver's thread, in the order they came.
std::vector<HWND> AppWindows(const std::wstring& id) {
    std::vector<HWND> found;
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"STATIC", id.c_str()));)
        if (GetPropW(w, kCrowd)) found.push_back(w);
    std::ranges::sort(found, {}, [](HWND w) { return UINT_PTR(GetPropW(w, kCrowd)); });
    return found;
}

// Without the border that nobody sees.
RECT Seen(HWND window) {
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) GetWindowRect(window, &r);
    return r;
}

// A running app that is held off the bar shows where its window would go, and the window goes there when it is let go.
void Places() {
    using own::folder_drag::Held;
    using own::folder_drag::Landing;
    using own::folder_drag::Spot;
    struct Hold {
        float x, y;                      // shares of the screen
        float left, top, right, bottom;  // of the room that other bars leave on it
    };
    constexpr Hold kToLeft{.1f, .5f, 0, 0, .5f, 1}, kToTop{.5f, .15f, 0, 0, 1, .5f}, kToRight{.9f, .5f, .5f, 0, 1, 1},
        kToBottom{.5f, .8f, 0, .5f, 1, 1}, kToMiddle{.4f, .6f, 0, 0, 1, 1};
    constexpr LONG_PTR kTopRoom = 48, kRightRoom = 62;
    constexpr DWORD kSettleMs = 300;
    WithOpeningFolders([&](OpeningFixture&) {
        MONITORINFO info{sizeof(info)};
        Need(GetMonitorInfoW(MonitorFromWindow(Pill(), MONITOR_DEFAULTTONEAREST), &info) &&
                 SetPropW(Tray(), kWorkTop, HANDLE(kTopRoom)) && SetPropW(Tray(), kWorkRight, HANDLE(kRightRoom)),
             "leave room for other bars");
        const RECT& screen = info.rcMonitor;
        const RECT room{screen.left, screen.top + LONG(kTopRoom), screen.right - LONG(kRightRoom), screen.bottom};
        const auto share = [](LONG from, LONG to, float part) { return from + LONG(float(to - from) * part); };
        const auto at = [&](const Hold& hold) {
            return POINT{share(screen.left, screen.right, hold.x), share(screen.top, screen.bottom, hold.y)};
        };
        const auto place = [&](const Hold& hold) {
            return RECT{share(room.left, room.right, hold.left), share(room.top, room.bottom, hold.top),
                        share(room.left, room.right, hold.right), share(room.top, room.bottom, hold.bottom)};
        };
        const auto same = [](const RECT& a, const RECT& b) { return bool(EqualRect(&a, &b)); };
        const auto shown = [](RECT& plate) {
            const auto from = UINT_PTR(GetPropW(Tray(), kPlateFrom)), to = UINT_PTR(GetPropW(Tray(), kPlateTo));
            plate = {short(LOWORD(from)), short(HIWORD(from)), short(LOWORD(to)), short(HIWORD(to))};
            return from && to;
        };
        const auto shows = [&](const Hold& hold) {
            RECT plate;
            return shown(plate) && same(plate, place(hold));
        };
        const auto none = [&] {
            RECT plate;
            return !shown(plate) && Visible(L"PillTaskbar.Own.HeldIcon").empty();
        };
        const auto frame = [](HWND window, DWORD style) {
            SetWindowLongPtrW(window, GWL_STYLE, LONG_PTR(style | WS_VISIBLE));
            Need(SetWindowPos(window, nullptr, 300, 300, 640, 420, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE),
                 "give an app window its frame");
        };

        // An app that the page of its open folder carries.
        const HWND member = AppWindows(OpeningFixture::Id(0)).front(),
                   stranger = AppWindows(OpeningFixture::Id(3)).front();
        frame(member, WS_OVERLAPPEDWINDOW);
        const auto order = own::ReadFileText(Data() + L"\\standalone-pins.json");
        const LPARAM folder = Send(Pill(), WM_GETOBJECT, 0, kFolderItem);
        Need(folder > 0 && !Send(Pill(), WM_LBUTTONDOWN, MK_LBUTTON, folder) && !Send(Pill(), WM_LBUTTONUP, 0, folder),
             "press the folder");
        Await("the folder opens", [] { return PopupWatch::Shown(); });
        const auto ticket = LPARAM(GetPropW(Tray(), kOpenFolder));
        const auto ask = [&](POINT point, HWND window) {
            const auto answer = Send(Pill(), own::app_menu::kCarried, Held{point, window}.Pack(), ticket);
            return Spot::Read(UINT_PTR(answer)).landing;
        };
        Expect(
            "an app that is carried out of its folder shows where its window would go",
            [&] {
                return std::ranges::all_of(
                    std::array{kToLeft, kToTop, kToRight, kToBottom, kToMiddle},
                    [&](const Hold& hold) { return ask(at(hold), member) == Landing::kScreen && shows(hold); });
            },
            0);
        POINT other{};
        const LPARAM next = Send(Pill(), WM_GETOBJECT, 1, kFolderItem);
        other = {short(LOWORD(next)), short(HIWORD(next))};
        Need(next > 0 && ClientToScreen(Pill(), &other), "find another folder");
        const auto beside = [&](POINT point, HWND window, Landing landing) {
            return ask(at(kToLeft), member) == Landing::kScreen && ask(point, window) == landing && none();
        };
        Expect(
            "over another folder, without a window and for one that is not of this folder no place is shown",
            [&] {
                return beside(other, member, Landing::kInto) && beside(at(kToLeft), nullptr, Landing::kBeside) &&
                       beside(at(kToLeft), stranger, Landing::kBeside);
            },
            0);
        Need(ask(at(kToRight), member) == Landing::kScreen &&
                 !Send(Pill(), own::app_menu::kDrop, own::app_menu::kOnScreen, ticket),
             "let go of the app over the right side");
        Expect("its window goes there and to the front",
               [&] { return same(Seen(member), place(kToRight)) && GetPropW(member, kFronted) && none(); });
        Expect(
            "and the app stays in its folder",
            [&] { return !order.empty() && own::ReadFileText(Data() + L"\\standalone-pins.json") == order; }, 0);

        // An app with a button of its own.
        CloseFolder();
        Await("the folder closes", [] { return !PopupWatch::Shown(); });
        const auto windows = AppWindows(OpeningFixture::kOthers[0]);
        const HWND last = windows.at(2);
        frame(last, WS_OVERLAPPEDWINDOW);
        Need(SetPropW(last, kRank, HANDLE(1)), "choose the window that was used last");
        const auto button = [&] { return LPARAM(Send(Pill(), WM_GETOBJECT, WPARAM(last), kWindowItem)); };
        GroupSettings(false);
        Await("the running apps have buttons of their own", [&] { return !Item(Pill(), 8) && button() > 0; });
        const auto move = [&](const Hold& hold) {
            POINT to = at(hold);
            Need(ScreenToClient(Pill(), &to) &&
                     !Send(Pill(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(short(to.x), short(to.y))),
                 "move the app over the screen");
        };
        const auto hold = [&](const Hold& over) {
            const LPARAM from = button();
            Need(from > 0 && !Send(Pill(), WM_LBUTTONDOWN, MK_LBUTTON, from), "press the running app");
            move(over);
        };
        const auto letGo = [&](const Hold& over) {
            POINT to = at(over);
            Need(ScreenToClient(Pill(), &to) && !Send(Pill(), WM_LBUTTONUP, 0, MAKELPARAM(short(to.x), short(to.y))),
                 "let go of the app");
        };
        const RECT before = Seen(windows.front());
        for (const auto& [what, over] :
             {std::pair{"near the left side the window that was used last takes the left half", kToLeft},
              std::pair{"near the top the upper half", kToTop},
              std::pair{"near the right side the right half", kToRight},
              std::pair{"near the bottom the lower half", kToBottom}}) {
            hold(over);
            const bool told = shows(over) && Visible(L"PillTaskbar.Own.HeldIcon").size() == 1;
            letGo(over);
            const bool ended = none();
            Expect(what, [&] { return told && ended && same(Seen(last), place(over)); });
        }
        hold(kToMiddle);
        const bool whole = shows(kToMiddle);
        letGo(kToMiddle);
        Expect("the middle of the screen maximises it", [&] { return whole && IsZoomed(last); });
        hold(kToLeft);
        letGo(kToLeft);
        Expect("a maximised window goes to a half",
               [&] { return !IsZoomed(last) && same(Seen(last), place(kToLeft)); });
        ShowWindow(last, SW_MINIMIZE);
        Await("the window is minimised", [&] { return bool(IsIconic(last)); });
        hold(kToRight);
        letGo(kToRight);
        Expect("a minimised window opens in its place",
               [&] { return !IsIconic(last) && same(Seen(last), place(kToRight)); });
        frame(last, WS_CAPTION | WS_SYSMENU);
        const RECT size = Seen(last), half = place(kToLeft);
        hold(kToLeft);
        letGo(kToLeft);
        Expect("a window of a fixed size keeps it, in the middle of the place", [&] {
            const RECT now = Seen(last);
            return now.right - now.left == size.right - size.left && now.bottom - now.top == size.bottom - size.top &&
                   abs(now.left + now.right - half.left - half.right) <= 1 &&
                   abs(now.top + now.bottom - half.top - half.bottom) <= 1;
        });

        frame(last, WS_OVERLAPPEDWINDOW);
        const RECT rest = Seen(last);
        const auto stays = [&] {
            Sleep(kSettleMs);
            return none() && same(Seen(last), rest) && same(Seen(windows.front()), before);
        };
        hold(kToLeft);
        const LPARAM home = button();
        Need(!Send(Pill(), WM_MOUSEMOVE, MK_LBUTTON, home), "carry the app back");
        const bool gone = none();
        Need(!Send(Pill(), WM_LBUTTONUP, 0, home), "let go of it on its button");
        Expect("back on the bar the place is no longer shown and the window stays", [&] { return gone && stays(); }, 0);
        hold(kToLeft);
        Need(!Send(Pill(), WM_CANCELMODE), "cancel");
        letGo(kToLeft);
        Expect("a cancelled drag leaves the window", stays, 0);
        GroupSettings(false, false);
        Await("the setting is read", [&] {
            hold(kToLeft);
            const bool off = none();
            Need(!Send(Pill(), WM_CANCELMODE), "cancel");
            letGo(kToLeft);
            return off;
        });
        hold(kToLeft);
        letGo(kToLeft);
        Expect("with the setting off the bar places no window", stays, 0);
        for (const auto name : {kWorkTop, kWorkRight}) RemovePropW(Tray(), name);
    });
}

// Not part of `all`: it takes minutes, and its numbers are for comparing two builds on one PC.
void OpeningTimes() {
    constexpr int kRounds = 15;
    constexpr DWORD kRestMs = 1200;   // about as long as a spare has between two folders opened in passing
    constexpr DWORD kNoRest = 0;      // a press on a spare that has only just appeared
    constexpr DWORD kGlanceMs = 600;  // a popup told to close while it still opens can stay
    constexpr const char* kPhases[] = {"lookup", "wake", "layout", "members", "model", "show", "opened"};
    const auto log = Data() + L"\\runtime.log";
    WithOpeningFolders([&](OpeningFixture& fixture) {
        auto lines = [&] {
            std::vector<std::string> found;
            const auto text = own::ReadFileText(log);
            for (size_t at = 0; (at = text.find("folder route=", at)) != text.npos;) {
                const auto end = std::min(text.find('\r', at), text.size());
                found.push_back(text.substr(at, end - at));
                at = end;
            }
            return found;
        };
        std::vector<double> memory;  // of the waiting page, in MB
        HWND page = nullptr;
        const auto next = [&](DWORD rest) {
            Await("the next page is ready", [&] {
                page = Find(own::kPageClass);
                return page && IsWindowVisible(page) && !GetPropW(page, own::popups::kOpen);
            });
            Sleep(rest);
        };
        const auto press = [&](int folder, DWORD rest) {
            next(rest);
            auto process = Watch(page);
            PROCESS_MEMORY_COUNTERS_EX used{sizeof(used)};
            Need(
                K32GetProcessMemoryInfo(process.value, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&used), sizeof(used)),
                "measure the waiting page");
            memory.push_back(double(used.PrivateUsage) / (1 << 20));
            const auto pill = Pill();
            const LPARAM point = folder < OpeningFixture::kFolders
                                     ? Send(pill, WM_GETOBJECT, WPARAM(folder), kFolderItem)
                                     : Item(pill, 8);
            const auto before = lines().size();
            Need(point > 0 && !Send(pill, WM_LBUTTONDOWN, MK_LBUTTON, point) && !Send(pill, WM_LBUTTONUP, 0, point),
                 "press a timing folder");
            Await("the bar logs the opening", [&] { return lines().size() > before; });
            auto line = lines().back();
            Need(line.contains("route=ready ") && line.contains("outcome=shown "), "the folder opened");
            Sleep(kGlanceMs);
            Need(PostMessageW(page, WM_CLOSE, 0, 0), "close the timed folder");
            if (!Ends(process, page)) {
                printf("its line: %s\n", line.c_str());
                Fail("the timed folder closes");
            }
            return line;
        };
        for (const DWORD rest : {kRestMs, kNoRest}) {
            memory.clear();
            std::vector<std::string> results[OpeningFixture::kFolders + 1];
            for (int round = 0; round < kRounds; ++round)
                for (int folder = 0; folder <= OpeningFixture::kFolders; ++folder)
                    results[folder].push_back(press(folder, rest));
            printf("folder openings, %d each, page ready for %lu ms before the press; median / p90 in ms\n", kRounds,
                   rest);
            printf("  %-9s", "folder");
            for (const auto* phase : kPhases) printf(" %13s", phase);
            printf(" %13s  last line\n", "to show");
            for (int folder = 0; folder <= OpeningFixture::kFolders; ++folder) {
                const auto& mine = results[folder];
                auto value = [](const std::string& line, const char* name) {
                    const auto at = line.find(std::string(" ") + name + "=");
                    return at == line.npos ? 0 : atof(line.c_str() + at + strlen(name) + 2);
                };
                const auto name = folder < OpeningFixture::kFolders
                                      ? std::to_string(OpeningFixture::kSizes[folder]) + " apps"
                                      : std::string("running");
                printf("  %-9s", name.c_str());
                std::vector<double> total(mine.size());
                for (const auto* phase : kPhases) {
                    std::vector<double> times;
                    for (size_t i = 0; i < mine.size(); ++i) {
                        times.push_back(value(mine[i], phase));
                        if (strcmp(phase, "opened")) total[i] += times.back();
                    }
                    printf(" %5.1f / %5.1f", Percentile(times, 0.5), Percentile(times, 0.9));
                }
                printf(" %5.1f / %5.1f  %s\n", Percentile(total, 0.5), Percentile(total, 0.9), mine.back().c_str());
            }
            printf("  memory of the waiting page: %.1f / %.1f MB\n", Percentile(memory, 0.5), Percentile(memory, 0.9));
            fflush(stdout);
        }
        const std::string all = " ahead=" + std::to_string(OpeningFixture::kSizes[0]) + " ",
                          others = " ahead=" + std::to_string(OpeningFixture::kSizes[0] - 1) + " ";
        const std::string running = " ahead=" + std::to_string(std::size(OpeningFixture::kOthers)) + " ";
        Expect("a folder shows what the waiting page read of it", [&] { return press(0, kRestMs).contains(all); }, 0);
        Expect(
            "so does the folder of running apps",
            [&] { return press(OpeningFixture::kFolders, kRestMs).contains(running); }, 0);
        next(kRestMs);
        fixture.Change();
        Expect(
            "a shortcut that changed after that is read again", [&] { return press(0, kRestMs).contains(others); }, 0);
    });
}

HWND Islands(UINT edge) {
    const auto windows = Visible(own::kIslandClass);
    MONITORINFO info{sizeof(info)};
    if (windows.size() != 3 || !GetMonitorInfoW(HMONITOR(GetPropW(Tray(), L"TaskbarMonitor")), &info)) return nullptr;
    const RECT& m = info.rcMonitor;
    const bool side = edge == ABE_LEFT || edge == ABE_RIGHT;
    const LONG start = side ? m.top : m.left, end = side ? m.bottom : m.right;
    struct Span {
        HWND window;
        LONG first, last;
    };
    std::vector<Span> spans;
    for (HWND w : windows) {
        RECT r{}, visible{};
        if (Pid(w) != Pid(Host()) || !GetWindowRect(w, &r) || !IntersectRect(&visible, &m, &r) ||
            !EqualRect(&visible, &r))
            return nullptr;
        const bool flush = edge == ABE_TOP     ? r.top == m.top
                           : edge == ABE_LEFT  ? r.left == m.left
                           : edge == ABE_RIGHT ? r.right == m.right
                                               : r.bottom == m.bottom;
        if (!flush || (side ? r.right - r.left : r.bottom - r.top) != MulDiv(35, int(GetDpiForWindow(w)), 96))
            return nullptr;
        spans.push_back({w, side ? r.top : r.left, side ? r.bottom : r.right});
    }
    std::sort(spans.begin(), spans.end(), [](auto& a, auto& b) { return a.first < b.first; });
    if (spans[0].first != start || spans[2].last != end || spans[0].last >= spans[1].first ||
        spans[1].last >= spans[2].first || std::abs(spans[1].first + spans[1].last - start - end) > 1)
        return nullptr;
    return spans[0].window;
}

void SlideDrill() {
    Windows();
    Values();
    Need(SetPropW(Tray(), L"Drill.RejectFrame", HANDLE(1)), "refuse the first layered update");
    Start();
    Expect("a failed first frame leaves the original tray accessible",
           [] { return GetPropW(Tray(), L"Drill.FrameFailed") && !Host() && Restored(kFixed); });
    Stop();
    Need(RemovePropW(Tray(), L"Drill.RejectFrame") != nullptr, "allow a new frame");
    Start();
    Expect("the bar takes over once a frame is available", [] { return Covered() && Pill(); });
    Stop();
    FinishWindows();
    Write(L"settings.json", R"({"animation":"on","language":"en"})");
    for (std::string edge : {"top", "bottom", "left", "right"}) {
        Windows(true);
        Values(R"(,"autohide.animation":700,"autohide.hideDelay":20,"pill.edge":")" + edge + "\"", false, true);
        Start();
        printf("moving edge: %s\n", edge.c_str());
        RECT strip{};
        MONITORINFO info{sizeof(info)};
        Need(GetMonitorInfoW(HMONITOR(GetPropW(Tray(), L"TaskbarMonitor")), &info), "read reveal monitor");
        const RECT m = info.rcMonitor;
        HWND reveal = nullptr;
        Expect("auto-hidden pill has a reveal strip on its configured edge", [&] {
            if (!Overlay() || Pill()) return false;
            // There can also be a shield on the Windows taskbar's own edge.
            for (HWND w : Visible(own::kEdgeClass)) {
                RECT r{};
                if (!GetWindowRect(w, &r)) continue;
                bool side = edge == "left" || edge == "right";
                if (side != (r.right - r.left < r.bottom - r.top)) continue;
                if (edge == "top"      ? r.top != m.top
                    : edge == "bottom" ? r.bottom != m.bottom
                    : edge == "left"   ? r.left != m.left
                                       : r.right != m.right)
                    continue;
                reveal = w;
                return GetClientRect(w, &strip) != FALSE;
            }
            return false;
        });
        auto inset = [&](HWND bar) {
            RECT r{}, clipped{};
            Need(GetWindowRect(bar, &r) && IntersectRect(&clipped, &r, &m) && EqualRect(&r, &clipped),
                 "a moving frame escaped its own monitor");
            return edge == "top"      ? r.top - m.top
                   : edge == "bottom" ? m.bottom - r.bottom
                   : edge == "left"   ? r.left - m.left
                                      : m.right - r.right;
        };
        Need(Send(reveal, WM_MOUSEMOVE, 0, MAKELPARAM(strip.right / 2, strip.bottom / 2)) == 0, "reveal a moving bar");
        HWND bar = nullptr;
        Expect("a clipped top-level layered frame is visible", [&] {
            bar = Pill();
            return bar && inset(bar) == 0 && (GetWindowLongPtrW(bar, GWL_EXSTYLE) & WS_EX_LAYERED) &&
                   !GetWindow(bar, GW_CHILD);
        });
        if (edge == "top") Need(Send(bar, WM_GETOBJECT, 4, kItemPoint) == 1, "delay the drawing thread during reveal");
        Expect("the slide finishes even after a delayed frame", [&] { return IsWindowVisible(bar) && inset(bar) > 0; });
        Need(Send(bar, WM_MOUSELEAVE) == 0, "dismiss a moving bar");
        Expect("the returning frame stays on the same edge", [&] { return IsWindowVisible(bar) && inset(bar) == 0; });
        Expect("the hidden window parks inside the monitor", [&] {
            const LONG distance = inset(bar);
            return !IsWindowVisible(bar) && distance > 0 && Overlay();
        });
        Stop(kHidden);
        FinishWindows();
    }
    Write(L"settings.json", R"({"animation":"off","language":"en"})");
}

void IslandDrill() {
    using namespace own::island_position;
    const auto prefs = Data() + L"\\prefs.json";
    const std::string newer = R"({"usageHidden":["a"],"islandPositions":{"screen":{"y":811}}})";
    Write(L"prefs.json", "{}");
    {
        host::Handle other(CreateFileW((prefs + L".tmp").c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr));
        Move(L"screen", L"Screen", false, 260);
        Need(other && !Flush(Data()) && !Flush(Data()), "hold the lock across both island save attempts");
        Write(L"prefs.json", newer);
    }
    Move(L"second", L"Second", true, 620);
    Expect(
        "the next island save keeps a blocked edit and the other writer's fields",
        [&] {
            Value saved;
            std::string bytes;
            if (!Flush(Data()) || !own::island_position::Read(prefs, saved, bytes)) return false;
            const auto& positions = saved.Get(kPositions);
            return positions.Get(L"screen").Get(L"x").AsInt(0) == 260 &&
                   positions.Get(L"screen").Get(L"y").AsInt(0) == 811 &&
                   positions.Get(L"second").Get(L"y").AsInt(0) == 620 && bytes.contains("usageHidden");
        },
        0);
    Move(L"conflict", L"Conflict", false, 300);
    Move(L"conflict", L"Conflict", true, 400);
    Write(L"prefs.json", R"({"islandPositions":{"conflict":{"x":600}}})");
    Expect(
        "a new drag starts from the saved axis after a conflict or a successful save",
        [&] {
            Value saved;
            std::string bytes;
            const auto savedAt = [&](int y) {
                return Flush(Data()) && own::island_position::Read(prefs, saved, bytes) &&
                       saved.Get(kPositions).Get(L"conflict").Get(L"y").AsInt(0) == y;
            };
            if (!own::island_position::Read(prefs, saved, bytes)) return false;
            Observe(saved.Get(kPositions));
            if (Place(L"conflict", false, 600, kMiddle) != 600) return false;
            Write(L"prefs.json", R"({"islandPositions":{"conflict":{"x":600,"y":700}}})");
            if (!savedAt(700)) return false;
            Move(L"conflict", L"Conflict", true, 710);
            Move(L"conflict", L"Conflict", true, 720);
            if (!savedAt(720)) return false;
            Move(L"conflict", L"Conflict", true, 730);
            return savedAt(730);
        },
        0);
    Write(L"prefs.json", R"({"islandPositions":{"broken":42}})");
    Move(L"broken", L"Broken", false, 300);
    Move(L"valid", L"Valid", true, 400);
    Expect(
        "a malformed monitor does not prevent a different island from being saved",
        [&] {
            Value saved;
            std::string bytes;
            return Flush(Data()) && own::island_position::Read(prefs, saved, bytes) &&
                   saved.Get(kPositions).Get(L"broken").AsInt(0) == 42 &&
                   saved.Get(kPositions).Get(L"valid").Get(L"y").AsInt(0) == 400;
        },
        0);
    struct Look {
        const char* name;
        UINT edge;
        bool click;
    };
    for (const auto& look : {Look{"bottom", ABE_BOTTOM, false}, Look{"top", ABE_TOP, true},
                             Look{"left", ABE_LEFT, false}, Look{"right", ABE_RIGHT, true}}) {
        Windows();
        Values(std::string(R"(,"island.showClock":true,"island.clockAt":"center","island.showCpu":true,)") +
                   R"("island.cpuAt":"left","island.showMemory":true,"island.memoryAt":"right","pill.edge":")" +
                   look.name + R"(","island.reveal":")" + (look.click ? "click" : "hover") + "\"",
               true);
        Start();
        printf("edge: %s\n", look.name);
        Expect("three non-overlapping islands at both corners and center, zero strips",
               [&] { return Overlay() && !Pill() && Islands(look.edge); });
        if (look.edge == ABE_BOTTOM) {
            const auto mid = Item(Find(own::kPillClass), 17);
            int backdrops = 0;
            for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"PillTaskbar.Own.Backdrop", nullptr));)
                if (Pid(w) == Pid(Host())) ++backdrops;
            int opaque = 0;
            for (const auto* suffix : {L".island.bmp", L".island-start.bmp", L".island-end.bmp"}) {
                const auto bytes = own::ReadFileText(root + L"\\pill.bmp" + suffix);
                BITMAPINFOHEADER info{};
                if (bytes.size() < sizeof(BITMAPFILEHEADER) + sizeof(info)) continue;
                std::memcpy(&info, bytes.data() + sizeof(BITMAPFILEHEADER), sizeof(info));
                // The last row of the top-down DIB meets the bottom edge, clear of letters and curved ends.
                if (info.biWidth > 0 && bytes.size() >= size_t(info.biWidth) * 4 &&
                    BYTE(bytes[bytes.size() - (info.biWidth / 2) * 4 - 1]) == 255)
                    ++opaque;
            }
            printf("glass: %d opaque islands, %d backdrops, quarter-frame alpha %lld\n", opaque, backdrops, mid);
            Expect(
                "glass stays on the bar while all island bodies and their transition stay opaque",
                [&] { return mid == 255 && opaque == 3 && backdrops == 1; }, 0);
        }
        const HWND corner = Islands(look.edge);
        RECT client{};
        Need(corner && GetClientRect(corner, &client), "read corner bounds");
        const LPARAM point = MAKELPARAM(client.right / 2, client.bottom / 2);
        Need(Send(corner, WM_MOUSEMOVE, 0, point) == 0, "hover over a corner");
        if (look.click) {
            // A synchronous barrier after the island's posted message is not
            // sufficient: sent messages can overtake posted ones.
            Sleep(350);
            Need(!Pill() && Islands(look.edge) && Overlay(), "click-only island must ignore hover");
            Need(Send(corner, WM_LBUTTONUP, 0, point) == 0, "click corner");
        }
        Expect("corner reveals pill without reserving space",
               [] { return Overlay() && Pill() && Visible(own::kIslandClass).empty(); });
        HWND above = nullptr;
        if (look.edge == ABE_TOP) {
            above = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"Drill.Top",
                                    WS_POPUP | WS_VISIBLE, 0, 0, 48, 48, nullptr, nullptr, GetModuleHandleW(nullptr),
                                    nullptr);
            Need(above != nullptr, "place a topmost window over the hidden island");
        }
        Need(Send(Pill(), WM_MOUSELEAVE) == 0, "leave pill");
        Expect("all islands return to the same edge", [&] { return Overlay() && !Pill() && Islands(look.edge); });
        if (above) {
            Expect(
                "the returning island rises above a newer topmost window",
                [&] {
                    for (HWND w = GetWindow(above, GW_HWNDPREV); w; w = GetWindow(w, GW_HWNDPREV))
                        if (w == corner) return (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
                    return false;
                },
                0);
            DestroyWindow(above);
        }
        Stop();
        FinishWindows();
        const std::wstring edge(look.name, look.name + strlen(look.name));
        for (const auto* suffix : {L".island.bmp", L".island-start.bmp", L".island-end.bmp"}) {
            const auto picture = root + L"\\pill.bmp" + suffix;
            Need(MoveFileW(picture.c_str(), (root + L"\\" + edge + suffix).c_str()) != 0,
                 "retain a distinct drawing for every island");
        }
    }
}

// A client of the private shell only. Use the wire layout, not Shell_NotifyIcon:
// under no circumstances should the drill register an icon with the real shell.
struct NotifyPacket {
    DWORD signature = 0x34753423, message;
    DWORD size = 956, window, id, flags = NIF_MESSAGE | NIF_ICON | NIF_TIP, callback = WM_APP + 51, icon;
    wchar_t tip[128];
    DWORD state, mask;
    wchar_t info[256];
    DWORD version = NOTIFYICON_VERSION_4;
    wchar_t title[64];
    DWORD infoFlags;
    GUID guid;
    DWORD balloon;
};
struct PlacePacket {
    DWORD signature = 0x34753423, part, size = 40, pad, window, id;
    GUID guid;
};
static_assert(sizeof(NotifyPacket) == 964 && sizeof(PlacePacket) == 40);

HWND Front() {
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, own::kTrayClass, nullptr));)
        if (Pid(w) == Pid(Host()) && Member(Pid(w)) && GetPropW(w, own::kOursProp)) return w;
    return nullptr;
}

struct ClientIcon {
    HWND window;
    DWORD id;
    RECT box{};
    explicit ClientIcon(const wchar_t* name) : id(1) {
        WNDCLASSW type{};
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpfnWndProc = DefWindowProcW;
        type.lpszClassName = name;
        Need(RegisterClassW(&type) != 0, "register private icon class");
        window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, name, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                 type.hInstance, nullptr);
        Need(window != nullptr, "create hidden client");
    }
    ClientIcon(HWND w, DWORD number) : window(w), id(number) {}
    template <class Packet>
    LRESULT Copy(ULONG_PTR kind, Packet& packet) const {
        packet.window = HandleToULong(window);
        packet.id = id;
        COPYDATASTRUCT data{kind, sizeof(packet), &packet};
        const auto result = Send(Front(), WM_COPYDATA, WPARAM(window), LPARAM(&data));
        Need(result != -1, "deliver to this drill's replacement taskbar");
        return result;
    }
    void Tell(UINT message, bool hide = false) const {
        NotifyPacket packet{};
        packet.message = message;
        packet.icon = HandleToULong(LoadIconW(nullptr, IDI_APPLICATION));
        wcscpy_s(packet.tip, L"Drill");
        if (message == NIM_MODIFY) {
            packet.flags = NIF_STATE;
            packet.mask = NIS_HIDDEN;
            packet.state = hide ? NIS_HIDDEN : 0;
        }
        Copy(1, packet);
    }
    bool Locate() {
        PlacePacket packet{};
        packet.part = 1;
        const LRESULT at = Copy(3, packet);
        packet.part = 2;
        const LRESULT size = Copy(3, packet);
        box.left = short(LOWORD(at));
        box.top = short(HIWORD(at));
        box.right = box.left + LOWORD(size);
        box.bottom = box.top + HIWORD(size);
        return !IsRectEmpty(&box);
    }
    POINT Middle() const { return {(box.left + box.right) / 2, (box.top + box.bottom) / 2}; }
    void Pointer(UINT message, int delta = 0, HWND pill = nullptr) const {
        if (!pill) pill = Pill();
        POINT where = Middle();
        if (message != WM_MOUSEWHEEL) Need(ScreenToClient(pill, &where), "map client point");
        Need(Send(pill, message, MAKEWPARAM(0, delta), MAKELPARAM(where.x, where.y)) != -1, "send to own pill");
    }
    bool Received(UINT what) const {
        MSG m{};
        if (!PeekMessageW(&m, window, WM_APP + 51, WM_APP + 51, PM_REMOVE)) return false;
        const auto point = Middle();
        return HIWORD(m.lParam) == id && LOWORD(m.lParam) == what && m.wParam == MAKEWPARAM(point.x, point.y);
    }
};

HWND Flyout() {
    const auto windows = Visible(own::kTrayFlyoutClass);
    return windows.size() == 1 && Pid(windows.front()) == Pid(Host()) ? windows.front() : nullptr;
}

LPARAM Chevron() {
    return Send(Pill(), WM_GETOBJECT, 5, kItemPoint);
}

void ToggleTray() {
    const auto point = Chevron();
    Need(point && point != -1 && Send(Pill(), WM_LBUTTONDOWN, MK_LBUTTON, point) == 0 &&
             Send(Pill(), WM_LBUTTONUP, 0, point) == 0,
         "press the only named tray chevron");
}

// A click that the bar only learns of when it asks Windows for the pointer.
void PressAt(POINT at) {
    Need(SetPropW(Tray(), kPress, HANDLE(UINT_PTR(MAKELONG(at.x, at.y)))), "press the mouse button");
    Sleep(150);
    RemovePropW(Tray(), kPress);
}

// The usage page that shows, not one that is on its way in or out.
HWND UsagePage() {
    for (HWND page = nullptr; (page = FindWindowExW(nullptr, page, own::kPageClass, nullptr));)
        if (GetPropW(page, L"Bloom.Usage.Pill") == Pill()) return page;
    return nullptr;
}

// The meter as Taps has it for a folder, whether a page waits for the first press or each one starts its own.
void TapMeter() {
    constexpr DWORD kApart[] = {60, 180, 400};  // from one press to the next
    constexpr int kMost = 4;
    constexpr DWORD kSettleMs = 1000;
    const auto rest = [] {
        for (HWND page = nullptr; (page = FindWindowExW(nullptr, page, own::kPageClass, nullptr));)
            PostMessageW(page, WM_CLOSE, 0, 0);
        Await("no usage page is left", [] { return !Find(own::kPageClass); });
    };
    bool all = true;
    for (const bool ready : {true, false})
        for (const DWORD apart : kApart)
            for (int presses = 2; presses <= kMost; ++presses) {
                rest();
                if (ready) {
                    Need(Item(Pill(), 9), "prepare the usage page");
                    Await("the usage page waits", [] {
                        const auto page = Find(own::kPageClass);
                        return page && IsWindowVisible(page);
                    });
                }
                const auto point = Item(Pill(), 10);
                Need(point, "find the usage meter");
                Tap(Pill(), point, presses, apart);
                Sleep(kSettleMs);
                const bool open = UsagePage() != nullptr, wanted = presses % 2;
                printf("  %s page, %3lu ms apart, %d presses: %s%s\n", ready ? "ready" : "cold", apart, presses,
                       open ? "open" : "closed", open == wanted ? "" : " WRONG");
                fflush(stdout);
                all &= open == wanted;
            }
    rest();
    RemovePropW(Tray(), L"Drill.UsagePid");
    Expect("the last press of the usage meter decides whether its page is open", [&] { return all; }, 0);
}

void SwitchPopups(ClientIcon& icon) {
    Write(
        L"ai-usage.json",
        R"({"v":1,"online":true,"accounts":[{"id":"local","name":"Test","kind":"claude","limits":[{"mins":10080,"used":41}]}]})");
    Write(L"values.json", R"({"taskbar.mode":"own","start.mode":"hidden","pill.theme":"dark","pill.glass":false,)"
                          R"("folders.enabled":false,"media.enabled":false,"island.enabled":false,)"
                          R"("usage.enabled":true,"usage.sessions":true,"usage.chat":true})");
    const HWND strip = Find(own::popups::kWidgets[2].strip);
    auto widget = [&] { return GetPropW(strip, own::popups::kOpen) == icon.window; };
    auto pressWidget = [&] {
        Need(icon.Locate(), "locate the widget beside the meter");
        icon.Pointer(WM_LBUTTONDOWN);
        icon.Pointer(WM_LBUTTONUP);
    };
    Await("usage meter ready", [] { return Item(Pill(), 10) != 0; });
    auto pressMeter = [] {
        auto point = Item(Pill(), 10);
        Need(point && !Send(Pill(), WM_LBUTTONDOWN, MK_LBUTTON, point) && !Send(Pill(), WM_LBUTTONUP, 0, point),
             "press the usage meter");
    };
    pressWidget();
    Await("widget open beside the meter", widget);
    bool repeated = false;
    for (bool invoke : {false, true}) {
        if (invoke) {
            Need(icon.Locate(), "locate the widget for a context press");
            icon.Pointer(WM_RBUTTONDOWN);
            icon.Pointer(WM_RBUTTONUP);
        }
        HWND page = nullptr;
        Need(Item(Pill(), 9), "prepare the usage page");
        Await("usage page waiting", [&] {
            page = Find(own::kPageClass);
            return page && IsWindowVisible(page) && !GetPropW(page, own::popups::kOpen);
        });
        if (invoke) {
            Need(widget(), "the widget's own context press keeps its open panel");
            const LPARAM index = Item(Pill(), 11);
            Need(index && !Send(Pill(), own::access::kRequest, index - 1), "invoke the usage meter");
        } else
            pressMeter();
        if (!repeated) {
            // A prepared strip takes its title before XAML can show the flyout. A second press that comes then
            // takes the page back, and a third opens another.
            const auto limit = GetTickCount64() + kWait;
            while (!GetWindowTextLengthW(page) && GetTickCount64() < limit) Sleep(1);
            if (GetWindowTextLengthW(page) && !GetPropW(page, L"Bloom.Usage.Pill")) {
                const bool early = GetPropW(page, own::popups::kOpen) != nullptr;
                const auto first = Watch(page);
                pressMeter();
                const bool taken = !GetPropW(Pill(), own::popups::kTicket);
                Expect("a second press after strip setup takes the unpublished usage flyout back",
                       [&] { return !early && taken && !first.Running() && !UsagePage(); });
                pressMeter();
                repeated = true;
            }
        }
        Await("usage page is visible", [&] { return (page = UsagePage()) != nullptr; });
        Await("usage replaces the widget", [&] { return !widget(); });
        pressWidget();
        Await("widget replaces usage", [&] { return widget() && !IsWindow(page); });
        printf("widget to usage via %s and back\n", invoke ? "invoke" : "press");
    }
    pressWidget();
    Need(repeated, "observe a prepared strip before the usage flyout is visible");
    Expect("usage and the widget replace each other, then a second press closes the widget", [&] { return !widget(); });

    bool exclusive = true;
    for (bool meterFirst : {true, false}) {
        if (!meterFirst) {
            Need(SetPropW(strip, L"Drill.Loading", HANDLE(1)), "delay widget publication");
            pressWidget();
        }
        DWORD pid = 0;
        Handle usage;
        const auto start = [&] {
            pressMeter();
            pid = DWORD(UINT_PTR(RemovePropW(Tray(), L"Drill.UsagePid")));
            usage = Handle(Open(SYNCHRONIZE, FALSE, pid));
            Need(usage.Running(), "the mouse press started a cold page");
        };
        start();
        if (meterFirst) {
            Need(!GetPropW(Find(own::kPageClass), own::popups::kOpen), "usage has not published");
            pressMeter();
            Need(!GetPropW(Pill(), own::popups::kTicket), "a second press takes the cold page back");
            start();
            pressWidget();
        } else
            Need(GetPropW(strip, L"Drill.Loading"), "widget has not published");
        auto showing = [&] {
            HWND page = Find(own::kPageClass);
            return Pid(page) == pid && GetPropW(page, L"Bloom.Usage.Pill") == Pill();
        };
        Await("both mouse presses delivered", [&] {
            return !GetPropW(strip, L"Drill.Loading") && (meterFirst ? widget() : showing()) &&
                   (showing() || !usage.Running());
        });
        Sleep(250);  // allow a late dismissal to reach the other UI thread
        printf("cold %s first: usage=%d widget=%d\n", meterFirst ? "usage" : "widget", showing(), widget());
        exclusive &= meterFirst ? widget() && !usage.Running() : showing() && !widget();
        if (showing()) PostMessageW(Find(own::kPageClass), WM_CLOSE, 0, 0);
        if (widget()) pressWidget();
        Await("dismiss the remaining popup", [&] { return !widget() && !usage.Running(); });
    }
    Expect("only the last press survives when usage or a widget is still loading", [&] { return exclusive; }, 0);
    TapMeter();
    Need(icon.Locate(), "locate the widget beside the cold page");
    pressMeter();
    Need(GetPropW(Pill(), own::popups::kTicket), "the cold page has a ticket");
    icon.Pointer(WM_RBUTTONDOWN);
    icon.Pointer(WM_RBUTTONUP);
    Need(!GetPropW(Pill(), own::popups::kTicket), "a tray press cancels the unpublished page");
}

void TrayExpiry() {
    Windows();
    Values();
    Start();
    Expect("private shell ready", [] { return Covered() && Front(); });
    Handle app;
    HWND widget{}, ordinary{};
    auto client = [&] {
        app = Spawn(L"DrillExpiry", L"--no-launch", true);
        Need(app.Running(), "start isolated notification client");
        Expect("find both private hidden owner windows", [&] {
            widget = Find(L"Bloom.Addon.Widget.memory-clean", L"PrivateExpiry");
            ordinary = Find(L"Drill.NotifyClient", L"PrivateExpiry");
            return Pid(widget) == app.Pid() && Pid(ordinary) == app.Pid() && !IsWindowVisible(ordinary);
        });
    };
    auto count = [] { return Send(Pill(), WM_GETOBJECT, 0, kTrayCount); };
    auto grid = [] { return Flyout() ? Send(Flyout(), WM_GETOBJECT, 0, kTrayCount) : 0; };
    auto publish = [](HWND w, UINT id = 1) {
        ClientIcon item(w, id);
        item.Tell(NIM_ADD);
        item.Tell(NIM_SETVERSION);
    };
    int failures = 0, checks = 0;
    auto check = [&](const char* name, auto test) {
        constexpr DWORD kWatchMs = 1500;
        const ULONGLONG until = GetTickCount64() + kWatchMs;
        bool ok = test();
        while (!ok && GetTickCount64() < until) {
            Sleep(20);
            ok = test();
        }
        printf("%s %s (widgets=%lld, grid=%lld)\n", ok ? "PASS" : "FAIL", name, count(), grid());
        fflush(stdout);
        ++checks;
        failures += !ok;
    };
    client();
    ClientIcon first(L"Drill.Expiry.First");
    publish(first.window);
    publish(ordinary);
    publish(widget, 1);
    publish(widget, 2);
    Expect("a pair of memory widgets and the collapsed tray", [&] { return Chevron() && count() == 2; });
    ToggleTray();
    Expect("the flyout opens with two ordinary icons", [&] { return grid() == 2 && first.Locate(); });
    first.Pointer(WM_LBUTTONDOWN, 0, Flyout());
    Expect("the first icon received the down", [&] { return first.Received(WM_LBUTTONDOWN); });
    first.Tell(NIM_DELETE);
    publish(first.window);
    Expect("the same HWND/id registers again in the last cell", [&] {
        ClientIcon live(ordinary, 1);
        return grid() == 2 && first.Locate() && live.Locate() && first.box.left > live.box.left;
    });
    first.Pointer(WM_LBUTTONUP, 0, Flyout());
    MSG m{};
    const bool crossed = PeekMessageW(&m, first.window, WM_APP + 51, WM_APP + 51, PM_REMOVE);
    check("a release cannot cross DELETE/ADD of the same identity", [&] { return !crossed; });
    Need(Send(ordinary, WM_CLOSE) == 0 && !IsWindow(ordinary) && app.Running(), "remove HWND only");
    check("owner HWND destroyed while flyout open, without another tray message", [&] { return grid() == 1; });
    first.Tell(NIM_SETVERSION);
    check("owner HWND absent after next refresh; survivor still locatable",
          [&] { return grid() == 1 && first.Locate(); });
    Need(DestroyWindow(first.window), "retire remaining flyout owner without NIM_DELETE");
    Need(Send(Host(), own::kMsgRefresh) == 0, "next normal shell refresh");
    check("last dead owner closes open flyout and removes chevron", [&] { return !Flyout() && !Chevron(); });
    End(app, "end fake widget owner without NIM_DELETE");
    check("abrupt thread and process exit drops both slots before any further notification",
          [&] { return count() == 0; });
    client();
    publish(widget, 1);
    publish(widget, 2);
    ClientIcon one(widget, 1), two(widget, 2);
    Expect("both restart slots are placed", [&] { return one.Locate() && two.Locate(); });
    // The second registration can move the first slot between the two initial reads.
    check("restart keeps only the two new slots, not four",
          [&] { return count() == 2 && one.Locate() && two.Locate() && one.box.right <= two.box.left; });
    SwitchPopups(one);
    one.Tell(NIM_DELETE);
    two.Tell(NIM_DELETE);
    check("no dead registrations remain", [&] { return count() == 0 && !Chevron() && !Flyout(); });
    End(app, "end private client");
    Stop();
    FinishWindows();
    printf("EXPIRY %d/%d passed\n", checks - failures, checks);
    fflush(stdout);
    Need(!failures, "tray expiry contract");
}

void TrayEdges() {
    ClientIcon icon(L"Drill.TrayEdge");
    for (std::string edge : {"top", "bottom", "left", "right"}) {
        Windows(true);
        Values(R"(,"autohide.hideDelay":20,"pill.edge":")" + edge + "\"");
        Start();
        printf("tray edge: %s\n", edge.c_str());
        Expect("hidden bar ready", [] { return Overlay() && Front() && !Pill() && Find(own::kPillClass); });
        icon.Tell(NIM_ADD);
        Need(Send(Find(own::kPillClass), own::kMsgIsland, own::kIslandPressed) == 0, "reveal the private bar");
        Expect("grouped icon on auto-hide bar", [] { return Pill() && Chevron(); });
        ToggleTray();
        Expect("popup opens inward, stays on its monitor and scales with the bar", [&] {
            RECT panel{}, bar{}, clipped{};
            MONITORINFO info{sizeof(info)};
            if (!GetWindowRect(Flyout(), &panel) || !GetWindowRect(Pill(), &bar) || !icon.Locate() ||
                !GetMonitorInfoW(MonitorFromWindow(Pill(), MONITOR_DEFAULTTOPRIMARY), &info) ||
                !IntersectRect(&clipped, &panel, &info.rcMonitor) || !EqualRect(&clipped, &panel) ||
                !PtInRect(&panel, icon.Middle()) || GetDpiForWindow(Flyout()) != GetDpiForWindow(Pill()))
                return false;
            return edge == "top"      ? panel.top >= bar.bottom
                   : edge == "bottom" ? panel.bottom <= bar.top
                   : edge == "left"   ? panel.left >= bar.right
                                      : panel.right <= bar.left;
        });
        // The ADD was painted with the legacy wire format. The very next hover must use version four.
        icon.Tell(NIM_SETVERSION);
        Need(Send(Pill(), WM_MOUSELEAVE) == 0, "leave the bar for the flyout");
        icon.Pointer(WM_MOUSEMOVE, 0, Flyout());
        Sleep(90);
        Expect("entering the popup keeps both surfaces past the hide delay",
               [&] { return Pill() && Flyout() && Overlay() && icon.Received(WM_MOUSEMOVE); });
        Need(Send(Flyout(), WM_MOUSELEAVE) == 0, "leave the two surfaces");
        Sleep(90);
        Expect("leaving both keeps them", [&] { return Pill() && Flyout() && icon.Locate() && Overlay(); }, 0);
        MONITORINFO info{sizeof(info)};
        Need(GetMonitorInfoW(MonitorFromWindow(Pill(), MONITOR_DEFAULTTOPRIMARY), &info), "find the screen of the bar");
        PressAt({(info.rcMonitor.left + info.rcMonitor.right) / 2, (info.rcMonitor.top + info.rcMonitor.bottom) / 2});
        Expect("a press elsewhere hides both and clears the icon rectangle",
               [&] { return !Flyout() && !Pill() && !icon.Locate() && Overlay(); });
        Stop(kHidden);
        FinishWindows();
    }
    // A press can arrive on a still visible slice of the bar after hiding has begun.
    Write(L"settings.json", R"({"animation":"on","language":"en"})");
    Windows(true);
    Values(R"(,"autohide.animation":700,"autohide.hideDelay":20,"pill.edge":"top")", false, true);
    Start();
    Expect("animated tray bar ready", [] { return Overlay() && Front() && !Pill() && Find(own::kPillClass); });
    HWND bar = Find(own::kPillClass);
    MONITORINFO info{sizeof(info)};
    Need(GetMonitorInfoW(MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST), &info), "locate the moving bar");
    icon.Tell(NIM_ADD);
    icon.Tell(NIM_SETVERSION);
    Need(Send(bar, own::kMsgIsland, own::kIslandPressed) == 0, "bring the animated tray into view");
    const auto resting = [&] {
        RECT r{};
        return Pill() && Chevron() && GetWindowRect(bar, &r) && r.top > info.rcMonitor.top;
    };
    Expect("tray button reached its resting position", resting);
    Need(Send(bar, WM_MOUSELEAVE) == 0, "start hiding the tray button");
    Expect("bar moving out but button still visible", [&] {
        RECT r{};
        return Pill() && GetWindowRect(bar, &r) && r.top == info.rcMonitor.top;
    });
    ToggleTray();
    Expect("tray opens during motion", [] { return Flyout() != nullptr; });
    Sleep(800);
    Need(resting() && Flyout() && icon.Locate(), "opening the tray reverses the slide and holds the pair");
    const LRESULT item = Send(bar, WM_GETOBJECT, 6, kItemPoint);
    Need(item > 0, "locate the tray button in the accessibility tree");
    PressAt({(info.rcMonitor.left + info.rcMonitor.right) / 2, (info.rcMonitor.top + info.rcMonitor.bottom) / 2});
    Expect("a press elsewhere closes the tray and the bar hides",
           [&] { return !Pill() && !Flyout() && !icon.Locate() && Overlay(); });
    Need(Send(bar, own::access::kRequest, WPARAM(item - 1)) == 0 && !Flyout() && !icon.Locate(),
         "a stale request cannot open the tray on a hidden bar");
    Stop(kHidden);
    FinishWindows();
    Write(L"settings.json", R"({"animation":"off","language":"en"})");
    DestroyWindow(icon.window);
}

void Widgets() {
    Windows();
    Values();
    Start();
    Expect("private notification area ready", [] { return Covered() && Front(); });
    ClientIcon other(L"Drill.NonWidget"), level(L"Bloom.Addon.Widget.brightness"),
        coffee(L"Bloom.Addon.Widget.keep-awake"), ram(L"Bloom.Addon.Widget.memory-clean"), second(ram.window, 2);
    ClientIcon* clients[] = {&other, &second, &coffee, &ram, &level};
    for (const auto c : clients) {
        if (c == &level) {
            // A picture arrives before the previous instance hands over the registration.
            NotifyPacket picture{};
            picture.message = NIM_MODIFY;
            picture.flags = NIF_ICON;
            picture.icon = HandleToULong(LoadIconW(nullptr, IDI_APPLICATION));
            c->Copy(1, picture);
            struct Passed {
                DWORD owner, id, callback, version, icon, hidden;
                GUID guid;
                WCHAR tip[128];
            } previous{HandleToULong(c->window), c->id, WM_APP + 51, NOTIFYICON_VERSION_4, picture.icon};
            wcscpy_s(previous.tip, L"Drill brightness");
            COPYDATASTRUCT data{own::kCopyIcons, sizeof(previous), &previous};
            Need(Send(Host(), WM_COPYDATA, 0, LPARAM(&data)) == 1, "adopt registration after an early icon update");
            continue;
        }
        c->Tell(NIM_ADD);
        c->Tell(NIM_SETVERSION);
    }
    auto count = [] { return Send(Pill(), WM_GETOBJECT, 0, kTrayCount); };
    Expect("four widgets stay on the bar, a single regular icon is grouped", [&] {
        if (count() != 4 || !Chevron() || other.Locate()) return false;
        for (auto c : {&level, &coffee, &ram, &second})
            if (!c->Locate()) return false;
        POINT more{short(LOWORD(Chevron())), short(HIWORD(Chevron()))};
        return ClientToScreen(Pill(), &more) && more.x <= level.box.left && level.box.right <= coffee.box.left &&
               coffee.box.right <= ram.box.left && ram.box.right <= second.box.left;
    });
    auto fits = [](const ClientIcon& icon, int length) {
        return std::abs(icon.box.right - icon.box.left - MulDiv(length, GetDpiForWindow(Pill()), 96)) <= 1;
    };
    Expect("click boxes use each widget's length",
           [&] { return fits(level, 41) && fits(coffee, 34) && fits(ram, 39) && fits(second, 39); });
    coffee.Pointer(WM_LBUTTONUP);
    second.Pointer(WM_RBUTTONUP);
    MSG stray{};
    Expect("unpaired button releases do not activate widgets", [&] {
        return !PeekMessageW(&stray, coffee.window, WM_APP + 51, WM_APP + 51, PM_NOREMOVE) &&
               !PeekMessageW(&stray, second.window, WM_APP + 51, WM_APP + 51, PM_NOREMOVE);
    });
    coffee.Pointer(WM_LBUTTONDOWN);
    coffee.Pointer(WM_LBUTTONUP);
    Expect("one selection at the screen point", [&] {
        return coffee.Received(WM_LBUTTONDOWN) && coffee.Received(WM_LBUTTONUP) && coffee.Received(NIN_SELECT);
    });
    second.Pointer(WM_RBUTTONDOWN);
    second.Pointer(WM_RBUTTONUP);
    Expect("context menu delivered to the second ID", [&] {
        return second.Received(WM_RBUTTONDOWN) && second.Received(WM_RBUTTONUP) && second.Received(WM_CONTEXTMENU);
    });
    Need(Send(Pill(), WM_GETOBJECT, 2, kUseTrayItem) == 1, "invoke real tray item");
    Expect("keyboard invocation uses the first memory ID", [&] { return ram.Received(NIN_KEYSELECT); });
    const UINT wheel = RegisterWindowMessageW(L"Bloom.Widget.Wheel");
    Need(wheel != 0, "register wheel event");
    MSG m{};
    level.Pointer(WM_MOUSEWHEEL, WHEEL_DELTA);
    Expect("wheel not delivered before ready", [&] { return !PeekMessageW(&m, nullptr, wheel, wheel, PM_REMOVE); });
    for (auto c : clients) Need(SetPropW(c->window, L"Bloom.Widget.Ready", HANDLE(1)), "mark test widget ready");
    for (const auto& c : {&coffee, &ram}) c->Pointer(WM_MOUSEWHEEL, WHEEL_DELTA);
    Expect("only the brightness widget can receive the wheel",
           [&] { return !PeekMessageW(&m, nullptr, wheel, wheel, PM_REMOVE); });
    for (int delta : {-WHEEL_DELTA, WHEEL_DELTA}) {
        level.Pointer(WM_MOUSEWHEEL, delta);
        const auto point = level.Middle();
        Expect("wheel keeps sign and screen point and follows a local move", [&] {
            return level.Received(WM_MOUSEMOVE) && PeekMessageW(&m, level.window, wheel, wheel, PM_REMOVE) &&
                   LONG(m.wParam) == delta && m.lParam == MAKELPARAM(point.x, point.y);
        });
    }
    level.Tell(NIM_MODIFY, true);
    Expect("a hidden widget leaves no click box", [&] { return count() == 3 && !level.Locate(); });
    level.Tell(NIM_MODIFY);
    Expect("restoring the widget restores its slot", [&] { return count() == 4 && level.Locate(); });
    other.Tell(NIM_MODIFY, true);
    Expect("no chevron for hidden clients", [&] { return !Chevron() && !other.Locate() && count() == 4; });
    other.Tell(NIM_MODIFY);
    Expect("restoring a regular icon restores only one button", [&] { return Chevron() && count() == 4; });
    RECT before{};
    Need(GetWindowRect(Pill(), &before), "measure the bar with one grouped icon");
    constexpr DWORD last = 62;
    for (DWORD id = 2; id <= last; ++id) ClientIcon(other.window, id).Tell(NIM_ADD);
    ClientIcon two(other.window, 2), tail(other.window, last);
    two.Tell(NIM_SETVERSION);
    tail.Tell(NIM_SETVERSION);
    Need(Send(Host(), WM_TIMER, 1) == 0, "gather the complete private tray before measuring pages");
    Expect("adding 61 more icons changes neither the bar width nor the app or widget slots", [&] {
        RECT bar{};
        return GetWindowRect(Pill(), &bar) && EqualRect(&before, &bar) && count() == 4 && Chevron() &&
               Send(Pill(), WM_GETOBJECT, 3, kItemPoint) == 4 && level.Locate() && !tail.Locate();
    });
    level.Pointer(WM_MOUSEWHEEL, -WHEEL_DELTA);
    Expect("brightness consumes its wheel without paging",
           [&] { return PeekMessageW(&m, level.window, wheel, wheel, PM_REMOVE) && level.Locate() && !tail.Locate(); });
    ToggleTray();
    Expect("private popup is visible and exposes the first page",
           [] { return Flyout() && Send(Flyout(), WM_GETOBJECT, 0, kTrayCount) > 1; });
    Expect("named regular icons have distinct popup addresses and widgets stay outside", [&] {
        RECT popup{}, overlap{};
        return Flyout() && GetWindowRect(Flyout(), &popup) && !IntersectRect(&overlap, &popup, &before) &&
               other.Locate() && two.Locate() && PtInRect(&popup, other.Middle()) && PtInRect(&popup, two.Middle()) &&
               !IntersectRect(&overlap, &other.box, &two.box) && !tail.Locate() && level.Locate() &&
               !PtInRect(&popup, level.Middle());
    });
    other.Pointer(WM_LBUTTONDOWN, 0, Flyout());
    other.Pointer(WM_LBUTTONUP, 0, Flyout());
    Expect("regular left click reaches only its ID at its own screen point", [&] {
        return other.Received(WM_LBUTTONDOWN) && other.Received(WM_LBUTTONUP) && other.Received(NIN_SELECT);
    });
    two.Pointer(WM_RBUTTONDOWN, 0, Flyout());
    two.Pointer(WM_RBUTTONUP, 0, Flyout());
    Expect("regular right click and context menu use the second cell",
           [&] { return two.Received(WM_RBUTTONDOWN) && two.Received(WM_RBUTTONUP) && two.Received(WM_CONTEXTMENU); });
    // Both cells have one owner, so nothing may be left in its queue.
    auto quiet = [&] { return !PeekMessageW(&m, other.window, WM_APP + 51, WM_APP + 51, PM_NOREMOVE); };
    other.Pointer(WM_LBUTTONUP, 0, Flyout());
    other.Pointer(WM_RBUTTONUP, 0, Flyout());
    Expect("a release without its press reaches no icon", quiet);
    two.Pointer(WM_LBUTTONDOWN, 0, Flyout());
    other.Pointer(WM_LBUTTONUP, 0, Flyout());
    Expect("a press on one icon and a release over another activates neither",
           [&] { return two.Received(WM_LBUTTONDOWN) && quiet(); });
    two.Pointer(WM_RBUTTONDOWN, 0, Flyout());
    two.Pointer(WM_LBUTTONUP, 0, Flyout());
    Expect("another button's release does not finish the press",
           [&] { return two.Received(WM_RBUTTONDOWN) && quiet(); });
    two.Pointer(WM_RBUTTONUP, 0, Flyout());
    Expect("its own release still does", [&] { return two.Received(WM_RBUTTONUP) && two.Received(WM_CONTEXTMENU); });
    two.Pointer(WM_RBUTTONDBLCLK, 0, Flyout());
    two.Pointer(WM_RBUTTONUP, 0, Flyout());
    Expect("a quick second right click opens the menu too", [&] {
        return two.Received(WM_RBUTTONDBLCLK) && two.Received(WM_RBUTTONUP) && two.Received(WM_CONTEXTMENU);
    });
    two.Pointer(WM_LBUTTONDOWN, 0, Flyout());
    Need(Send(Flyout(), WM_MOUSELEAVE) == 0, "leave with the button down");
    two.Pointer(WM_LBUTTONUP, 0, Flyout());
    Expect("a press that left the popup is over", [&] { return two.Received(WM_LBUTTONDOWN) && quiet(); });
    Need(Send(Flyout(), WM_GETOBJECT, 1, kFocusItem) == 1, "focus the second cell for a client");
    Expect("the keyboard is on that cell and keeps the popup open",
           [&] { return Send(Flyout(), WM_GETOBJECT, 0, kFocused) == 2 && Flyout() && quiet(); });
    Need(Send(Flyout(), WM_KEYDOWN, VK_RETURN) == 0, "activate the focused cell");
    Expect("Return goes to the cell the client focused",
           [&] { return two.Received(WM_LBUTTONDOWN) && two.Received(WM_LBUTTONUP) && two.Received(NIN_SELECT); });
    const LRESULT cells = Send(Flyout(), WM_GETOBJECT, 0, kTrayCount);
    Need(Send(Flyout(), WM_GETOBJECT, cells, kFocusItem) == 2 && Send(Flyout(), WM_GETOBJECT, 0, kFocused) == 2,
         "a page button takes no focus and says so");
    Need(Send(Flyout(), own::access::kRequest, 0) == 0, "press the first cell for a client");
    Expect("a client's request needs no pointer message", [&] {
        return other.Received(WM_LBUTTONDOWN) && other.Received(WM_LBUTTONUP) && other.Received(NIN_SELECT);
    });
    other.Pointer(WM_MOUSEWHEEL, -WHEEL_DELTA, Flyout());
    Expect("wheel pages within the popup, not the bar", [&] { return !other.Locate() && level.Locate(); });
    Need(Send(Flyout(), WM_KEYDOWN, VK_END) == 0, "end in the private tray");
    Expect("last icon reachable by keyboard without losing the widgets",
           [&] { return level.Locate() && !other.Locate() && tail.Locate(); });
    Need(Send(Flyout(), WM_KEYDOWN, VK_RETURN) == 0, "activate the last regular icon");
    Expect("keyboard dispatch uses the last icon ID and rectangle",
           [&] { return tail.Received(WM_LBUTTONDOWN) && tail.Received(WM_LBUTTONUP) && tail.Received(NIN_SELECT); });
    Need(Send(Flyout(), WM_KEYDOWN, VK_HOME) == 0, "home in the private tray");
    Expect("first page reachable by keyboard", [&] { return other.Locate() && !tail.Locate(); });
    const RECT first = other.box;
    other.Pointer(WM_LBUTTONDOWN, 0, Flyout());
    Expect("hold the first icon", [&] { return other.Received(WM_LBUTTONDOWN); });
    other.Tell(NIM_MODIFY, true);
    Expect("a hidden icon loses its address and its neighbour moves into place",
           [&] { return Flyout() && !other.Locate() && two.Locate() && EqualRect(&two.box, &first); });
    two.Pointer(WM_LBUTTONUP, 0, Flyout());
    Expect("the neighbour does not get the release of a press that was not its own", quiet);
    other.Tell(NIM_MODIFY);
    Expect("restored icon returns without reopening", [&] { return Flyout() && other.Locate(); });
    Send(Flyout(), WM_KEYDOWN, VK_ESCAPE);
    Expect("Escape dismisses the popup and retires addresses",
           [&] { return !Flyout() && !other.Locate() && !two.Locate() && level.Locate() && Chevron(); });
    ToggleTray();
    Expect("reopen the tray", [] { return Flyout() != nullptr; });
    ToggleTray();
    Expect("pressing the chevron again dismisses it", [] { return !Flyout(); });
    ToggleTray();
    Need(Flyout() && Send(Flyout(), WM_KEYDOWN, VK_END) == 0, "open the tray on its last page");
    ClientIcon beside(other.window, last - 1);
    Expect("the last icons have addresses there", [&] { return tail.Locate() && beside.Locate() && !other.Locate(); });
    const RECT pressed = tail.box;
    tail.Pointer(WM_RBUTTONDOWN, 0, Flyout());
    tail.Pointer(WM_RBUTTONUP, 0, Flyout());
    Expect("the last icon is asked for its menu", [&] {
        return tail.Received(WM_RBUTTONDOWN) && tail.Received(WM_RBUTTONUP) && tail.Received(WM_CONTEXTMENU);
    });
    // The icon's program comes to the front to show its menu.
    constexpr DWORD kLookMs = 600;
    const auto giveWay = [] {
        const HWND popup = Flyout();
        Send(popup, WM_ACTIVATE, WA_INACTIVE);
        Send(popup, WM_KILLFOCUS);
    };
    const auto inFront = [](HWND window) { Need(SetPropW(Tray(), kInFront, window), "say which window is in front"); };
    const auto stays = [&] {
        Sleep(kLookMs);
        return Flyout() && tail.Locate() && EqualRect(&tail.box, &pressed) && beside.Locate();
    };
    inFront(other.window);
    giveWay();
    Need(Flyout() && Send(Flyout(), WM_MOUSELEAVE) == 0, "go from the icon to its menu");
    Expect("the icons stay with their addresses beside the menu of one of them", stays, 0);
    MONITORINFO info{sizeof(info)};
    Need(GetMonitorInfoW(MonitorFromWindow(Flyout(), MONITOR_DEFAULTTONEAREST), &info), "find the screen of the popup");
    const POINT middle{(info.rcMonitor.left + info.rcMonitor.right) / 2,
                       (info.rcMonitor.top + info.rcMonitor.bottom) / 2};
    const auto window = [&](DWORD style, LONG x, DWORD frame = 0) {
        const HWND made = CreateWindowExW(style, L"Drill.NonWidget", L"", WS_POPUP | WS_VISIBLE | frame, x, middle.y,
                                          60, 60, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Need(made != nullptr, "show a window of the icon's program");
        return made;
    };
    const HWND menu = window(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, middle.x);
    PressAt({middle.x + 30, middle.y + 30});
    Expect("a press in the menu leaves them open", stays, 0);
    PressAt(tail.Middle());
    Expect("and so does one on the icons", stays, 0);
    PressAt({middle.x + 200, middle.y + 30});
    Expect("a press anywhere else closes them", [&] { return !Flyout(); });
    DestroyWindow(menu);
    const auto askAgain = [&] {
        RemovePropW(Tray(), kInFront);
        ToggleTray();
        Need(Flyout() && Send(Flyout(), WM_KEYDOWN, VK_END) == 0 && tail.Locate(), "open the last page again");
        tail.Pointer(WM_RBUTTONDOWN, 0, Flyout());
        tail.Pointer(WM_RBUTTONUP, 0, Flyout());
        Need(tail.Received(WM_RBUTTONDOWN) && tail.Received(WM_RBUTTONUP) && tail.Received(WM_CONTEXTMENU),
             "ask for the menu again");
    };
    askAgain();
    const HWND own = window(0, middle.x);
    inFront(own);
    giveWay();
    Expect("a program that shows its menu from its own window leaves them open too", stays, 0);
    const HWND next = window(0, middle.x + 80);
    inFront(next);
    Expect("another window of it closes them and the icon pressed keeps its address for that",
           [&] { return !Flyout() && tail.Locate() && EqualRect(&tail.box, &pressed) && !beside.Locate(); });
    askAgain();
    ShowWindow(own, SW_SHOWMINNOACTIVE);
    inFront(own);
    giveWay();
    Expect("its minimised window leaves them open", stays, 0);
    ShowWindow(own, SW_SHOWNOACTIVATE);
    Expect("until that window is back", [&] { return !Flyout(); });
    askAgain();
    inFront(other.window);
    giveWay();
    Expect("the icons are beside the menu again", stays, 0);
    const HWND high = window(WS_EX_TOPMOST, middle.x + 160, WS_CAPTION);
    PressAt({middle.x + 190, middle.y + 30});
    Expect("a press in a window of it that is always on top closes them", [&] { return !Flyout(); });
    askAgain();
    inFront(other.window);
    giveWay();
    Expect("and once more", stays, 0);
    inFront(high);
    Expect("that window in front closes them", [&] { return !Flyout(); });
    askAgain();
    inFront(Tray());
    giveWay();
    Expect("another program in front closes them", [&] { return !Flyout(); });
    for (HWND done : {own, next, high}) DestroyWindow(done);
    RemovePropW(Tray(), kInFront);
    ToggleTray();
    Need(Flyout() && Send(Flyout(), WM_KEYDOWN, VK_END) == 0 && tail.Locate(), "open the last page for a left click");
    tail.Pointer(WM_LBUTTONDOWN, 0, Flyout());
    tail.Pointer(WM_LBUTTONUP, 0, Flyout());
    Expect("the last icon gets a left click",
           [&] { return tail.Received(WM_LBUTTONDOWN) && tail.Received(WM_LBUTTONUP) && tail.Received(NIN_SELECT); });
    // The icon's program comes to the front, which closes the popup, and only then asks where its icon is.
    Need(Send(Flyout(), WM_ACTIVATE, WA_INACTIVE) == 0, "the popup gives way to the icon's program");
    Expect("the icon pressed keeps its address for its window and the others retire theirs",
           [&] { return !Flyout() && tail.Locate() && EqualRect(&tail.box, &pressed) && !beside.Locate(); });
    // Some programs ask where their icon is with no window and no GUID. The press just made is what they mean.
    ClientIcon nameless(nullptr, 0xFFFFFFFF);
    Expect("a request that names no icon is answered with the icon just pressed",
           [&] { return nameless.Locate() && EqualRect(&nameless.box, &pressed); });
    ToggleTray();
    Expect("the next opening gives addresses to the icons it shows only",
           [&] { return Flyout() && other.Locate() && !tail.Locate(); });
    // Back on the page of the icon pressed before: it has an address again, but nothing was pressed in this opening.
    Need(Send(Flyout(), WM_KEYDOWN, VK_END) == 0, "turn to the last page again");
    Expect("and a request that names no icon has no answer once that press is over",
           [&] { return tail.Locate() && !nameless.Locate(); });
    ToggleTray();
    Expect("and dismissing it leaves none", [&] { return !Flyout() && !other.Locate() && !tail.Locate(); });
    for (DWORD id = 2; id <= last; ++id) ClientIcon(other.window, id).Tell(NIM_DELETE);
    // The arrow stands before the icons that stay out, so the keyboard walks to it from the first button.
    const LRESULT arrow = Send(Pill(), WM_GETOBJECT, 6, kItemPoint);
    Need(arrow > 0 && Send(Pill(), WM_KEYDOWN, VK_HOME) == 0, "the first button takes the keyboard");
    for (LRESULT step = 1; step < arrow; ++step)
        Need(Send(Pill(), WM_KEYDOWN, VK_RIGHT) == 0, "walk to the tray's arrow");
    Need(Send(Pill(), WM_KEYDOWN, VK_RIGHT) == 0 && Send(Pill(), WM_KEYDOWN, VK_RIGHT) == 0 && coffee.Locate() &&
             Send(Pill(), WM_KEYDOWN, VK_APPS) == 0,
         "ask for the coffee widget's menu");
    Expect("the menu key reaches the focused widget at its visible position", [&] {
        return coffee.Received(WM_RBUTTONDOWN) && coffee.Received(WM_RBUTTONUP) && coffee.Received(WM_CONTEXTMENU);
    });
    Need(Send(Pill(), WM_KEYDOWN, VK_LEFT) == 0 && Send(Pill(), WM_KEYDOWN, VK_LEFT) == 0,
         "return to the tray's arrow");
    Need(Send(Pill(), WM_KEYDOWN, VK_SPACE) == 0, "open by keyboard from the tray's arrow");
    Expect("a single regular icon remains grouped", [&] {
        return Flyout() && count() == 4 && other.Locate() && Send(Flyout(), WM_GETOBJECT, 0, kTrayCount) == 1;
    });
    Need(Send(Flyout(), WM_KEYDOWN, VK_ESCAPE) == 0, "leave the tray by keyboard");
    Expect("Escape gives the keyboard back to the button on the bar", [&] {
        GUITHREADINFO info{sizeof(info)};
        return !Flyout() && !other.Locate() && Pill() &&
               GetGUIThreadInfo(GetWindowThreadProcessId(Pill(), nullptr), &info) && info.hwndFocus == Pill();
    });
    Need(Send(Pill(), WM_KEYDOWN, VK_SPACE) == 0, "open it again from there");
    Expect("the button still had the keyboard", [&] { return Flyout() && other.Locate(); });
    Send(Flyout(), WM_ACTIVATE, WA_INACTIVE);
    Expect("outside activation dismisses the tray", [] { return !Flyout(); });
    ToggleTray();
    for (auto c : clients) c->Tell(NIM_DELETE);
    Expect("removed widgets leave no tray items or addresses", [&] {
        return !Flyout() && !Chevron() && count() == 0 && !level.Locate() && !ram.Locate() && !second.Locate();
    });
    for (auto w : {other.window, coffee.window, ram.window, level.window}) {
        RemovePropW(w, L"Bloom.Widget.Ready");
        DestroyWindow(w);
    }
    Stop();
    FinishWindows();
    TrayEdges();
}

int Run(const std::vector<std::wstring>& args) {
    struct Test {
        const wchar_t* name;
        void (*run)();
        bool inAll = true;
    };
    constexpr Test tests[] = {{L"host", HostDrill},     {L"guard", GuardDrill},
                              {L"settings", Changes},   {L"hide", Hide},
                              {L"island", IslandDrill}, {L"pins", Pins},
                              {L"widgets", Widgets},    {L"rescue", Rescue},
                              {L"slow", SlowShell},     {L"startup", GuardLaunch},
                              {L"regions", Regions},    {L"late", LateShell},
                              {L"slides", SlideDrill},  {L"groups", GroupDrill},
                              {L"expiry", TrayExpiry},  {L"openings", OpeningTimes, false},
                              {L"taps", Taps},          {L"carries", Carries},
                              {L"places", Places}};
    if (args.size() != 4 || args[3] != L"--no-launch" ||
        (args[2] != L"all" &&
         std::none_of(std::begin(tests), std::end(tests), [&](auto& t) { return args[2] == t.name; }))) {
        fputs(
            "Usage: drill.exe <scratch> "
            "host|guard|settings|hide|pins|island|widgets|rescue|slow|startup|regions|late|slides|groups|expiry|"
            "openings|taps|carries|places|all --no-launch\n",
            stderr);
        return 2;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        if (!Prepare(args[1])) {
            fprintf(stderr,
                    "Refused: need offstage.exe, own/drill/isolated.sh build and short local scratch path (%lu)\n",
                    GetLastError());
            return 2;
        }
        // The driver sends synchronous presses without a message loop. Its input service can hold
        // the desktop's MSCTF mutex while the bar or page is taking focus. Only the children edit text.
        ImmDisableIME(DWORD(-1));
        printf("private run: %ls\n", desktop.c_str());
        for (const Test& test : tests) {
            if (args[2] != test.name && (args[2] != L"all" || !test.inAll)) continue;
            printf("suite: %ls\n", test.name);
            test.run();
            Expect("no surviving children", [] {
                JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
                return QueryInformationJobObject(job.value, JobObjectBasicAccountingInformation, &info, sizeof(info),
                                                 nullptr) &&
                       !info.ActiveProcesses;
            });
        }
        printf("%d checks passed\n", passed);
        return 0;
    } catch (Failure&) {
        if (job.value) TerminateJobObject(job.value, 1);
        return 1;
    }
}

}  // namespace
}  // namespace drill
#endif

int main() {
    int count = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv) return 2;
    const std::vector<std::wstring> args(argv, argv + count);
    LocalFree(argv);
#ifdef PILL_DRILL_CHILD
    if (!args.empty() && (args[0] == L"DrillCompat" || args[0] == L"DrillRecovery" || args[0] == L"DrillUnveil"))
        return drill::CompatibilityChild(args);
    if (!args.empty() && args[0] == L"DrillExpiry") return drill::TrayClient(args);
    return drill::Child(args);
#else
    return drill::Run(args);
#endif
}
