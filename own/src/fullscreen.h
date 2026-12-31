// SPDX-License-Identifier: GPL-3.0-only
// Fullscreen can change without a new foreground window or an AppBar reservation.
#pragma once

#include <windows.h>

#include <map>

namespace own::fullscreen {

inline constexpr UINT_PTR kTimer = 0x46554C4C;

void Changed();
bool Take();
bool Current(HWND window);
void Follow(HWND owner, HWND window, DWORD process, DWORD thread);
void Keep(HWND front, const std::map<HMONITOR, HWND>& covered);
void Stop();

}  // namespace own::fullscreen
