// SPDX-License-Identifier: GPL-3.0-only
//
// host-state.json and runtime-state.json (docs/addon-protocol.md section 1) and the
// crash rules that decide when safe mode turns on.

#pragma once

#include <windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace host {

struct LoadedRecord {
    DWORD pid = 0;
    uint64_t created = 0;  // explorer process creation time, FILETIME
    uint64_t at = 0;       // when the host wrote it, just before injecting
    uint64_t attachedAt = 0;  // most recent addition, never the handshake clock
    DWORD groups = 0;
    DWORD added = 0;
    bool embedded = false;
    std::wstring viewKey = {};
    std::wstring trayKey = {};
    uint64_t Attachment() const { return attachedAt ? attachedAt : at; }
};

struct HostState {
    std::wstring version;
    DWORD pid = 0;
    std::wstring phase = L"starting";
    std::wstring reason;
    uint64_t done = 0, total = 0;
    bool safeMode = false;
    std::optional<LoadedRecord> loaded;
    std::vector<uint64_t> crashes;  // FILETIME of each counted crash
    std::vector<uint64_t> addonCrashes;
    uint64_t retryAfter = 0;
    DWORD lastFaultGroup = 0, heldGroup = 0;
    // Pruning the short diagnostic history must not clear a tripped breaker.
    DWORD trips = 0, tripGroup = 0, disabledGroup = 0, panelTrips = 0;
    std::wstring disabledKey;  // physical image of the disabled logical group
    // "pdb" or "ported" for available tables, "partial" or "none" for
    // independent operation, empty before preparation.
    std::wstring symbolsSource;
    std::wstring portedFrom;  // file versions or "layout", comma separated
    uint64_t at = 0;
};

// host-state reason for an exit code when nothing more precise is known.
const wchar_t* ExitReason(int code);

std::string SerializeHostState(const HostState& s);
bool ParseHostState(const std::string& utf8, HostState& out);

struct RuntimeState {
    std::wstring version;
    DWORD pid = 0;
    std::wstring state;
    std::wstring reason;
    // While running: modules whose required symbols were missing, so the mod left
    // them unhooked (lower-case file names).
    std::vector<std::wstring> degraded;
    uint64_t at = 0;
};
bool ParseRuntimeState(const std::string& utf8, RuntimeState& out);

// The data-folder files. Load returns defaults when the file is missing or broken.
class StateFile {
public:
    void Init(const std::wstring& dataDir, bool readOnly);
    HostState& state() { return state_; }
    void Load();
    // Stamps version, pid and time, drops crashes older than the window, writes.
    bool Save();
    void SetPhase(const std::wstring& phase, const std::wstring& reason = {});
    // panel: the ShellHost runtime's file.
    bool ReadRuntime(RuntimeState& out, bool panel = false) const;

private:
    std::wstring path_, runtimePath_, panelRuntimePath_;
    bool readOnly_ = false;
    HostState state_;
};

// Crash rules: a crash counts when explorer died with an NTSTATUS
// error code or left an Application Error event, within 5 minutes of injecting, or at
// any time after injecting when that event names one of the add-on's own DLLs as the
// faulting module. A reattached group starts its own five-minute window.
constexpr uint64_t kCrashAfterInjectWindow = 5 * 60 * 10000000ull;
constexpr uint64_t kCrashCountWindow = 10 * 60 * 10000000ull;
constexpr size_t kCrashesForSafeMode = 2;
constexpr uint64_t kHealthyRun = 6 * kCrashCountWindow;

bool IsCrashExitCode(DWORD code);
// inAddon: the crash event's faulting module is one of the add-on's DLLs.
bool CrashCounts(uint64_t injectedAt, uint64_t diedAt, bool inAddon = false);
// Whether a faulting module name is one of dlls (file names, empty ones skipped) or
// a reload copy of one ("<name>.r<digits>.dll").
bool IsAddonModule(const std::wstring& module, const std::vector<std::wstring>& dlls);
void PruneCrashes(std::vector<uint64_t>& crashes, uint64_t now);
// Adds a counted crash and says whether the circuit breaker trips.
bool RecordCrash(HostState& s, uint64_t diedAt, uint64_t now);
// A late event may identify an exit already recorded from its NTSTATUS.
HostState AfterCrash(HostState state,
                     uint64_t injectedAt,
                     uint64_t diedAt,
                     uint64_t now,
                     bool inAddon,
                     bool alreadyCounted = false,
                     DWORD group = 0,
                     DWORD previousGroup = 0);
DWORD CrashPauseMs(const HostState& state, uint64_t now);
void HealthyRun(HostState& s, const LoadedRecord& loaded, uint64_t until);
// Count a failed attachment once, including after a restart of the host.
HostState AttachmentCrash(HostState state,
                          const LoadedRecord& loaded,
                          uint64_t diedAt,
                          uint64_t now,
                          bool inAddon,
                          DWORD group);
void ResetBreakers(HostState& s);
bool RefreshDisabledGroup(HostState& s, std::wstring_view version, std::wstring_view key = {});

}  // namespace host
