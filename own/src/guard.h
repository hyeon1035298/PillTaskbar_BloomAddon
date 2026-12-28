// SPDX-License-Identifier: GPL-3.0-only
// The pill's side of PillGuard.exe (guard/main.cpp), the second process, which has the pill ready to be seen when this
// one ends or gets stuck.
#pragma once

#include <windows.h>

#include <string>

namespace own::guard {

// The event a guard sets once it watches over `pill`.
inline std::wstring ReadyName(DWORD pill) {
    return L"Local\\PillTaskbar.Own." + std::to_wstring(pill) + L".Guarded";
}

// Starts a guard for this process and returns the guard's process, null when it did not come up.
HANDLE Start(const std::wstring& pillArguments, int deaths);

// Pill `number` was drawn anew.
void Tell(int number, int turn);
// This process ends in order; the guard then goes without doing anything.
void Leave(int code);
// The guards of instances before this one show their copies until they hear that this one's pill can be seen.
void ReleaseOthers();

}  // namespace own::guard
