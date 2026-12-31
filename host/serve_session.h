// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <deque>
#include <utility>

#include "addon_protocol.h"
#include "guard.h"
#include "lineage.h"
#include "names.h"
#include "autohide.h"
#include "commands.h"
#include "eventlog.h"
#include "inject.h"
#include "panel.h"
#include "pe.h"
#include "ported.h"
#include "recovery.h"
#include "standin.h"
#include "state.h"
#include "symbol_repair.h"
#include "symbols.h"
#include "taskbar.h"
#include "taskbar_mode.h"
#include "util.h"
#include "widget.h"
#include "windhawk.h"

namespace host::serving {

inline constexpr DWORD kBloomGraceMs = 10000;
// This overlaps the XAML readiness gate. A delayed Application Error event
// gets one more chance to arrive before another process is touched.
inline constexpr DWORD kAfterCrashDelayMs = 1000;
inline constexpr DWORD kRetryStartMs = 1000;
inline constexpr DWORD kLateLoadGraceMs = 30000;
inline constexpr DWORD kRebuildSettleMs = 350;
inline constexpr DWORD kRuntimeStartMs = 60000;
inline constexpr DWORD kTaskbarPollMs = 1000;
// How often a new taskbar is looked at while it is not ready yet.
inline constexpr DWORD kTaskbarReadyPollMs = 250;
// How often a stand-in taskbar that is on its way is looked for.
inline constexpr DWORD kStandInPollMs = 100;
// The successor waits for its predecessor to exit before publishing readiness.
// Debounce only that overlap; a slow hand-over must still show as waiting.
inline constexpr DWORD kHandOverGraceMs = 1000;
// Finding the first edge and settling the shell each have a layout budget.
// Allow for the guard, handover and the time to bring up the window as well.
inline constexpr DWORD kStandInStartMs =
    kStandInBackMs + 2 * own::kLayoutGraceMs + own::guard::kStartMs + own::kStuckMs + own::kForwardMs;
// How long a stand-in that this host did not start gets to go. One that is stuck is ended
// by its guard, which then brings it back once more before it leaves.
inline constexpr DWORD kOldStandInMs = 10000;
// How often a runtime that did not leave explorer in time is looked for again.
inline constexpr DWORD kLeftRuntimePollMs = 5000;
// A values.json that is being replaced can be out of reach for a moment.
inline constexpr int kModeTries = 5;
inline constexpr DWORD kModeRetryMs = 100;
// While the runtime is in, the host waits for a change in the data folder or in
// Windhawk's registry (Look) and nothing ticks. This is how often it looks by the
// clock for what no wait can be put on: the same mod is on in Windhawk's registry and
// windhawk.exe may start, or its service be set to start by itself, at any moment. Also
// the pace of every look while one of the two waits could not be had.
inline constexpr DWORD kWindhawkPollMs = 5000;
// Host::lookAt_ when nothing is looked at by the clock.
inline constexpr ULONGLONG kNoLook = ~0ull;
// After a look one of the two waits asked for, how long both are left out of the main
// wait: a state file replaced through a temporary one or a log being written is a
// burst of changes, and it gets one more look when this is over, not one each.
inline constexpr DWORD kWatchQuietMs = 1000;
// ShellHost not there: looked for again 5, 10 and 20 seconds after a try that left no
// runtime in it, then every 60. A Windows build without ShellHost.exe is so asked once
// a minute, not every 5 seconds. The first is also the least time between any two tries.
inline constexpr DWORD kPanelRetryMs[] = {5000, 10000, 20000, 60000};
// From one try to the next after `misses` tries in a row that left no runtime in it.
constexpr DWORD PanelRetryMs(size_t misses) {
    return kPanelRetryMs[std::min<size_t>(misses ? misses - 1 : 0, ARRAYSIZE(kPanelRetryMs) - 1)];
}
static_assert(PanelRetryMs(0) == 5000 && PanelRetryMs(1) == 5000 && PanelRetryMs(2) == 10000 &&
              PanelRetryMs(3) == 20000 && PanelRetryMs(4) == 60000 && PanelRetryMs(1000) == 60000);
// Returned by steps that leave the main loop running.
inline constexpr int kContinue = -100;
// How long the runtime in ShellHost gets to bring the mod up.
inline constexpr DWORD kPanelStartMs = 15000;
// How long a new host waits for one that is stopping (or stepping down for an update)
// to exit: a host that has decided to end takes its runtimes out within one
// kUnloadWaitMs budget (Leave), so a little more.
inline constexpr DWORD kOldHostExitMs = 15000;

bool OpenBloom(DWORD pid, const std::wstring& exe, Handle& out, std::wstring& why);
std::wstring FullPath(const std::wstring& p);
uint64_t ExitTicks(HANDLE process);

// A wait handle that is signaled when a file right in a folder is made, renamed, removed
// or written. runtime-state.json is replaced through a temporary file (a rename); the
// write filter is there for a file written in place.
class FolderWatch {
public:
    FolderWatch() = default;
    FolderWatch(const FolderWatch&) = delete;
    FolderWatch& operator=(const FolderWatch&) = delete;
    ~FolderWatch() { Close(); }
    explicit operator bool() const { return h_ != nullptr; }
    HANDLE get() const { return h_; }

    bool Open(const std::wstring& dir) {
        Close();
        HANDLE h = FindFirstChangeNotificationW(dir.c_str(), FALSE,
                                                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
        if (h != INVALID_HANDLE_VALUE) h_ = h;
        return h_ != nullptr;
    }
    // After the handle was signaled: asks for the next change. One made since the signal
    // counts, so nothing between two looks is lost. A folder that can no longer be
    // watched (removed) is let go.
    void Next() {
        if (h_ && !FindNextChangeNotification(h_)) Close();
    }
    void Close() {
        if (h_) FindCloseChangeNotification(h_);
        h_ = nullptr;
    }

private:
    HANDLE h_ = nullptr;
};

class Host {
public:
    explicit Host(const Args& a) : args_(a), choosesMode_(kPill && a.standIn) {
        exeDir_ = ExeDir();
        args_.standIn &= HasStandIn();
        dataDir_ = FullPath(DataDirFor(a.bloomLocal));
    }

    int Serve();
    int DryRun();
    bool RepairStopped() const { return repair_.Stopped(); }

    // Window procedure side. False refuses the line.
    bool OnCommand(std::wstring line);
    LRESULT QueryStandIn(UINT message, WPARAM w, LPARAM l);
    void OnTaskbarCreated() { taskbarCreated_ = true; }
    void OnSettingsChange() {
        int mode = GetSystemMetrics(SM_CONVERTIBLESLATEMODE);
        if (std::exchange(slateMode_, mode) != mode) OnTaskbarCreated();
    }
    UINT taskbarCreatedMsg = 0;

private:
    int Run();
    // The rest of Run for TaskbarMode::Own and Native, up to the exit code. Neither
    // prepares symbols, puts anything into explorer or writes Windows' auto-hide.
    int Own();
    int Native();
    // The rest of Run for --widget, up to the exit code: the same for the add-on's own
    // program. One that cannot run ends the host; the runtime never goes in for it.
    int Widget();
    // Keeps the program up until Bloom or a command ends it.
    int KeepWidget();
    // Closes the program, within the budget of Leave, and ends the host.
    int EndWidget(int code);
    // Waits until explorer's taskbar has nothing of the add-on in it, and for Own until
    // that taskbar is built. kContinue, or the exit code.
    int AwaitPlainTaskbar();
    // The injected pill is in this explorer: its runtime, or a mod image left behind.
    bool PillIn(DWORD explorerPid) const;
    // Whether Windhawk has or can load the same mod; says when to ask again (lookAt_).
    bool WindhawkTakesOver(const std::vector<std::wstring>& explorerModules);
    // Whether the stand-in takes over from an injected pill that ended with this code.
    bool FallsBack(int code) const {
        return mode_ == TaskbarMode::Windows && StandsIn(args_.standIn, code, ex_.runtimeIn);
    }
    // Shows the stand-in taskbar for an injected one that ended with this code, until Bloom
    // or a command ends it. The exit code, or kContinue: try the injected one again.
    int StandIn(int code);
    // Keeps the stand-in up. shown: the host-state reason meanwhile. code, reason: the end
    // when there is none to show. retryAt: the tick to return kContinue at, 0 for never.
    int KeepStandIn(const wchar_t* shown, int code, const std::wstring& reason, ULONGLONG retryAt);
    // Ends every stand-in and makes sure of it. False: one is still there, or a stop came.
    bool ClearStandIn();
    // A wait that a stop, Bloom's end and the end of its grace time cut short.
    int WaitWithBloom(std::vector<HANDLE> handles, DWORD ms);
    // Bloom's process ended: a new one gets kBloomGraceMs to take this host over.
    void OnBloomExit();
    bool BloomStaysAway() const { return graceStart_ && GetTickCount64() - graceStart_ >= kBloomGraceMs; }
    int AcquireInstance();
    bool CreateHostWindow();
    void ProcessCommands();
    bool StopPending();
    int Wait(const std::vector<HANDLE>& handles, DWORD ms, bool honorStop);
    WaitFn Waiter() {
        return [this](const std::vector<HANDLE>& h, DWORD ms, bool stop) { return Wait(h, ms, stop); };
    }

    // Marks the host leaving and starts the one budget its runtimes get to unload in.
    void Leave();
    int Finish(int code, const std::wstring& reason = {});
    // code: the exit code when nothing else decides it (safe mode asked wins).
    int Shutdown(int code = addon::kExitOk);
    // True when it quarantined ported offsets (an explorer crash the last host missed).
    bool CountLeftoverLoaded();
    int Symbols(const std::vector<std::wstring>& explorerModules, bool forDryRun);
    // After an explorer crash: quarantines the ported offsets the guard holds.
    bool QuarantineOnCrash();
    // initFailed for symbols while ported offsets are in: 14 pdbMissing, not 11.
    int PortedSymbolsFailed();
    // A crash-disabled group is distinct from a missing table.
    void ShowDegraded(const RuntimeState& rs);
    int StartExplorer(const Taskbar& t);
    int Inject();
    int WaitRuntimeReady();
    int AwaitExplorer(const std::wstring& reason, bool retry = false);
    void LateUnload();
    bool TrayStillCurrent();
    bool PublishTaskbar(bool rebuild = false);
    void Rebuild();
    void RequestRepair(DWORD groups, DWORD delay);
    void BeginRepair();
    void EndRepair();
    int OnExplorerExit();
    int RecheckPendingCrash();
    bool FaultInAddon(const AppCrash& c) const;
    DWORD CrashGroup(const LoadedRecord& l, const AppCrash& c) const;
    // With a runtime in: reads its state and Windhawk's registry again. kContinue, or the
    // exit code when the runtime had to come out.
    int Look();
    bool SyncIsland();
    // An add-on for ShellHost too whose runtime is not in it yet and may still go in.
    bool PanelWanted() {
        return addon::kInShellHost && !havePanel_ && !panelOff_ && haveExplorer_ && ex_.runtimeIn &&
               !args_.mod.empty() && state_.state().phase == L"running";
    }
    ULONGLONG PanelDue() const { return std::max(panelResumeAt_, panelTriedAt_ + PanelRetryMs(panelMisses_)); }
    void StartPanel();
    void WatchPanel(Explorer panel);
    void OnPanelExit();
    void StopPanel(DWORD timeoutMs = addon::kUnloadWaitMs);
    bool TaskbarReady(const Taskbar& t);
    bool TakeOverBloom(DWORD pid, const std::wstring& exe);
    addon::Config MakeConfig() const;
    std::wstring RuntimePath() const { return JoinPath(exeDir_, addon::kRuntimeDll); }
    std::wstring ModPath() const { return args_.mod.empty() ? std::wstring() : JoinPath(exeDir_, args_.mod); }
    // The add-on's DLL file names, as event log records name them.
    std::vector<std::wstring> AddonDlls() const { return {addon::kRuntimeDll, addon::kModDll, FileName(ModPath())}; }

    Args args_;
    const bool choosesMode_;  // the settings say which taskbar (ReadTaskbarMode's offered)
    TaskbarMode mode_ = TaskbarMode::Windows;
    // A stand-in this host started may be up. Any other one belongs to a host that is
    // gone and is on its way out, so it is never taken over.
    Handle standIn_;
    Handle standInEvent_;
    bool standInVerified_ = false;
    WidgetProcess widget_;  // with --widget: the one this host started
    std::wstring exeDir_, dataDir_;
    StateFile state_;
    Handle mutex_, stopEvent_, bloom_;
    HWND window_ = nullptr;
    std::deque<std::wstring> commands_;
    bool stopAsked_ = false, safeModeAsked_ = false;
    // Set when the host has decided to end, before anything is torn down; from then on a
    // forwarded --serve is refused, so the host that sent it waits for this one to exit
    // and serves that Bloom itself.
    bool leaving_ = false;
    ULONGLONG leaveBy_ = 0;  // with leaving_: every unload on the way out ends by then
    bool taskbarCreated_ = false;
    int slateMode_ = GetSystemMetrics(SM_CONVERTIBLESLATEMODE);
    ULONGLONG rebuildAt_ = kNoLook;
    ULONGLONG resumeGroupAt_ = kNoLook;
    bool settlingRebuild_ = false;
    bool wakeOnTaskbar_ = false;  // only the main loop's wait returns on TaskbarCreated

    Explorer ex_;
    bool haveExplorer_ = false;
    bool waitingUnload_ = false;
    ULONGLONG missingLoadAt_ = kNoLook;
    bool retriedStart_ = false;
    SymbolReport symbols_;   // the last PrepareSymbols
    std::wstring approved_;  // the exact notice committed before injection
    SymbolRepair repair_;
    bool waitForRepair_ = false;
    DWORD degraded_ = 0, repairGroups_ = 0;
    ULONGLONG repairAt_ = kNoLook;
    bool retriedDownload_ = false;
    bool delayNext_ = false;  // the last explorer crashed: wait after the new taskbar
    ULONGLONG injectNotBefore_ = 0;
    DWORD settlingPid_ = 0;     // the explorer whose new taskbar is not ready yet
    ULONGLONG graceStart_ = 0;  // Bloom went away at this tick; 0 when Bloom runs
    // With a runtime in: the tick of the next Look by the clock (0: at once, after a
    // runtime went in), kNoLook while only the two waits below ask for one.
    ULONGLONG lookAt_ = 0;
    FolderWatch dataWatch_;  // the data folder, for runtime-state.json and values.json
    IslandAutoHide island_;
    WindhawkWatch windhawkWatch_;    // Windhawk's mods in the registry
    ULONGLONG watchQuietUntil_ = 0;  // both stay out of the main wait until this tick
    struct Pending {
        LoadedRecord loaded;
        HostState before;
        uint64_t diedAt = 0;
        bool resetSinceExit = false;
    } pendingCrash_;  // an exit whose crash event may still be on its way

    // ShellHost, for Quick Settings (panel.h). Its taskbar field holds ShellHost's window.
    Explorer panel_;
    bool havePanel_ = false;  // panel_ is watched, even after a refusal
    bool panelOff_ = false;   // given up on for this host run
    ULONGLONG panelTriedAt_ = 0;
    ULONGLONG panelResumeAt_ = 0;
    size_t panelMisses_ = 0;  // tries in a row that left no runtime in ShellHost
};

}  // namespace host::serving
