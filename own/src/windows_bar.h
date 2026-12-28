// SPDX-License-Identifier: GPL-3.0-only
// Windows' own taskbar as seen from outside its process. While the pill stands it rests: Windows itself hides it at its
// edge (ABM_SETSTATE, which changes the running taskbar only and is not stored). At rest nothing of this program is on
// it, so a pill that ends in any way, its guard with it, leaves a taskbar that comes out when the pointer reaches the
// edge or Start opens. No process has to act for that.
//
// Only while Windows brings it out (Start opens, a window flashes) its window gets an empty region, so that it is
// neither seen nor clicked beside the pill. That ends by itself too: explorer takes a region off when its taskbar goes
// in or comes out.
#pragma once

#include <windows.h>

#include <vector>

#include "edge.h"

namespace own::windows_bar {

// Windows' taskbar windows on this desktop, the first monitor's first.
std::vector<HWND> Find();
// The first monitor's, or null while explorer is down.
HWND Main();
bool Is(HWND window);
// The edge it rests at on `monitor`, the bottom where it has none.
Edge EdgeOn(HMONITOR monitor);

// Whether more of it is on the screen than the line that waits for the pointer.
bool Out(HWND bar);
bool Veiled(HWND bar);
// An empty region while it is out, none at rest.
void Keep(HWND bar);
void KeepAll();

// Lets Windows hide its taskbar. How the user had it is kept on the taskbar's window, where the next instance finds it.
void PutAway();
// Gives it back as the user had it.
void BringBack();
// Whether the user's own setting is to hide it.
bool UserHides();

}  // namespace own::windows_bar
