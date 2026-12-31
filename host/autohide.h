// SPDX-License-Identifier: GPL-3.0-only
//
// The island needs Windows' own taskbar auto-hide. Activation borrows it until
// deactivation or shutdown; later user changes are not constantly overridden.

#pragma once

#include <windows.h>

#include <string>

#include "json.h"
#include "util.h"

namespace host {

// True when the mod runs the island: island.enabled and autohide.enabled both on.
// values.json leaves out a value at its default, so a missing key takes the
// default from the settings schema (groups[].items[].default).
bool IslandWanted(const json::Value& values, const json::Value& schema);

// One-shot check for callers without a live settings watch.
void KeepAutoHideForIsland(const std::wstring& dataDir);

class IslandAutoHide {
public:
    // Called from the runtime's folder watch. False asks for a retry after a transient failure.
    bool Sync(const std::wstring& dataDir, bool choosesMode, HWND tray);
    // Wait for readiness alongside host commands, not under the shell lock. Once
    // armed, watch the process instead so even an idle host notices guard loss.
    HANDLE RecoveryWait() const { return starting_ ? ready_.get() : recovery_.get(); }
    void RecoverySignalled();
    void ForgetTray() { tray_ = nullptr; }

private:
    bool Apply(HWND bar, bool wanted);
    bool Guarded() const;
    bool CheckRecovery();
    void Arm();
    Handle recovery_, ready_;
    bool starting_ = false;
    // Cache only the two defaults, not the whole settings schema.
    bool defaultsRead_ = false, islandDefault_ = false, hideDefault_ = false;
    HWND tray_ = nullptr;
    bool wanted_ = false, retry_ = false;
};

}  // namespace host
