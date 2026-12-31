// SPDX-License-Identifier: GPL-3.0-only
// Temporary state lives on the taskbar windows and in memory, not in settings. At rest Windows owns the reveal line;
// only a taskbar that is out and covered by a pill gets a temporary empty region.
#pragma once

#include <windows.h>

#include <functional>
#include <vector>

#include "edge.h"

namespace own {
class Deadman;
}

namespace own::windows_bar {

struct Position {
    HWND bar;
    HMONITOR monitor;
    Edge edge;
    bool operator==(const Position&) const = default;
};

std::vector<Position> Positions();
// A bad rectangle does not invalidate the other monitors. Main() can be missing from this list.
std::vector<Position> Positions(bool& complete);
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
// The guard keeps the temporary auto-hide marker alive even across a crash of the pill.
bool HoldState();
void Protect(Deadman* ui, std::function<bool()> guarded);
// The front thread can observe a move before the UI thread has made a pill for that monitor.
bool Cover(HWND host, const std::vector<Position>& positions);
void Changed(bool display = false);
// For an explicit auto-hide choice when the temporary bit is already on.
void UserSetAutoHide(HWND bar, bool hide);
void Keep(HWND bar);

// Both operations verify the state on the same Windows taskbar before reporting success.
bool PutAway(HWND bar);
// A pill that hides is an overlay, including while temporarily revealed.
bool Overlay(HMONITOR monitor, Edge edge, bool hides);
// Pixels already reserved by a fixed Windows bar on this edge. Called on the pill UI thread.
int FixedRoom(HMONITOR monitor, Edge edge);
bool Transfer(HWND next);
// A late guard must not restore over a successor. Zero (--unveil) refuses a running instance.
bool BringBack(DWORD pill = 0);
// Whether the user's own setting is to hide it.
bool UserHides();

}  // namespace own::windows_bar
