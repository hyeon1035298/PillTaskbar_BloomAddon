// SPDX-License-Identifier: GPL-3.0-only
// What a screen reader and other programs see of a pill through UI Automation: a toolbar with a button for each item,
// its name, its state in the name, its place, and Invoke. The library behind it is loaded when somebody first asks.
#pragma once

#include <windows.h>

namespace own {
class Pill;

namespace access {

// The answer to WM_GETOBJECT, 0 when it is not for UI Automation.
LRESULT Give(Pill& pill, WPARAM w, LPARAM l);
void Changed(HWND window);            // the items are others now
void Focused(HWND window, int item);  // the keyboard is on that one
void Gone(HWND window);               // the pill leaves

}  // namespace access
}  // namespace own
