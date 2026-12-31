// SPDX-License-Identifier: GPL-3.0-only
//
// The stand-in: the pill as a program of its own (own/). It loads nothing into explorer
// and needs no symbols. The host shows it where the settings ask for it (taskbar_mode.h)
// and, with the injected one chosen, where that one cannot run. Only with --stand-in.

#pragma once

#include <windows.h>

#include <string>

#include "names.h"
#include "util.h"

namespace host {

// host-state reason, with phase running, while the stand-in is there for an injected pill
// that cannot run.
constexpr wchar_t kStandInReason[] = L"standIn";
// A stand-in that lasted this long is started again when it ends.
constexpr ULONGLONG kStandInSettledMs = 60000;
// How long its own guard gets to bring it back before the host counts it as gone.
constexpr DWORD kStandInBackMs = 5000;
// While symbols are what is missing: how often the injected one is tried again. The same
// as Bloom's own pause after such an end, which never comes while this host stays.
constexpr ULONGLONG kStandInRetryMs = 30 * 60 * 1000;

// Whether this add-on ships the stand-in. Every add-on's host is built from this source, and
// only the one that brings the program may start or end it.
bool HasStandIn();

// Whether the stand-in takes over from an injected pill that ended with this exit code.
// runtimeLeft: a runtime stayed in explorer, so its pill may still be there.
bool StandsIn(bool asked, int code, bool runtimeLeft);
bool StandInStartsAgain(ULONGLONG lastedMs);
// 0: this end stays as it is until the next host.
ULONGLONG StandInRetryMs(int code);
// owner: the process the stand-in leaves with, so that none outlives its host.
std::wstring StandInArguments(std::wstring bloomLocal, DWORD owner);

// Keep the process even before there is a window to tell to stop.
Handle StartStandIn(const std::wstring& exeDir, const std::wstring& bloomLocal);
// The host owns the event for this launch only, including any later handovers.
Handle StartStandIn(const std::wstring& exeDir, const std::wstring& bloomLocal, Handle& event);
// Only keeps the compatibility host's temporary setting recoverable.
Handle StartIslandGuard();
// A replacement can still be starting. A stop also looks for earlier versions, without an owner.
Handle OpenStandIn(DWORD owner = 0);
// During handover both bars can have a window. The one that is ready must be
// the very process the host waits for, under the same owner.
inline bool StandInReady(HANDLE process, DWORD owner) {
    const DWORD pid = process ? GetProcessId(process) : 0;
    if (!pid || !owner) return false;
    const std::wstring title = std::to_wstring(owner);
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, own::kHostClass, title.c_str()));) {
        DWORD actual = 0;
        if (GetWindowThreadProcessId(w, &actual) && actual == pid)
            return GetPropW(w, own::kBarReadyProp) == HANDLE(UINT_PTR(pid)) &&
                   WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    }
    return false;
}
// Called after the stand-in and guard have stopped. Refuses a live successor and
// repairs only changes marked on the Windows taskbar by an earlier owner.
bool RecoverTaskbar();
// Gives Windows its taskbar back. The bar, guard and temporary changes must all be gone.
bool StopStandIn(HANDLE process = nullptr);

}  // namespace host
