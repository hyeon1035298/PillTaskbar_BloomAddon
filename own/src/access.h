// SPDX-License-Identifier: GPL-3.0-only
// What a screen reader and other programs see of a pill through UI Automation: a toolbar with a button for each item,
// its name, its state in the name, its place, and Invoke. The library behind it is loaded when somebody first asks.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace own {
struct Item;

namespace access {

// Both native surfaces expose only the buttons on their current page.
struct Toolbar {
    virtual ~Toolbar() = default;
    virtual const wchar_t* Name() const { return L"Taskbar"; }
    virtual HWND Window() const = 0;
    virtual POINT Source() const = 0;
    virtual const std::vector<Item>& Items() const = 0;
    virtual int Focused() const = 0;
    virtual void Invoke(int item) = 0;
    // Tells an item apart across a refresh. Empty where its part and index already do.
    virtual std::wstring Identity(int) const { return {}; }
    // Brings the keyboard to an item and announces it; false when it did not arrive there.
    virtual bool Focus(int) { return false; }
};

// To a toolbar's own window, which hands it to Act: a press through UI Automation. Pointer messages stay the pointer's.
inline constexpr UINT kRequest = WM_APP + 42;
void Act(Toolbar& pill, WPARAM request);

// The answer to WM_GETOBJECT, 0 when it is not for UI Automation.
LRESULT Give(Toolbar& pill, WPARAM w, LPARAM l);
void Came(Toolbar& pill);             // its window is there, before anything is told about it
void Changed(HWND window);            // the items are others now
void Focused(HWND window, int item);  // the keyboard is on that one
void Gone(HWND window);               // the pill leaves

}  // namespace access
}  // namespace own
