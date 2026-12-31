// SPDX-License-Identifier: GPL-3.0-only
// The pill's side of PillGuard.exe (guard/main.cpp), the second process, which has the pill ready to be seen when this
// one ends or gets stuck.
#pragma once

#include <windows.h>

#include <string>

namespace own {
class Deadman;
}

namespace own::guard {

inline constexpr DWORD kStartMs = 6500;
// A recovery listener is not an active guard. It never blocks a new host's startup checks.
inline constexpr wchar_t kRecoveryClass[] = L"PillTaskbar.Own.Recovery";
inline constexpr wchar_t kIslandOnly[] = L"--island-recovery";

// The event a guard sets once it watches over `pill`.
inline std::wstring ReadyName(DWORD pill) {
    return L"Local\\PillTaskbar.Own." + std::to_wstring(pill) + L".Guarded";
}

// Held by the compatibility host. Unlike a bar, it has no kHostClass window.
inline std::wstring IslandName(DWORD host) {
    return ReadyName(host) + L".Island";
}

inline std::wstring StopName(DWORD pill) {
    return ReadyName(pill) + L".Stopping";
}
inline std::wstring TransferName(DWORD pill) {
    return ReadyName(pill) + L".Transferred";
}

// Starts a guard for this process and returns the guard's process, null when it did not come up.
HANDLE Start(const std::wstring& pillArguments, int deaths, DWORD owner, Deadman* ui, HANDLE ownerProcess);
inline HANDLE Start(const std::wstring& pillArguments, int deaths, DWORD owner) {
    return Start(pillArguments, deaths, owner, nullptr, nullptr);
}

// Pill `number` was drawn anew.
void Tell(int number, int turn);
// Stop intent survives an unresponsive message loop on either side.
void RequestStop(DWORD pill);
bool Stopping();
void Leave(int code);
// The guards of instances before this one show their copies until they hear that this one's pill can be seen.
void ReleaseOthers();

}  // namespace own::guard
