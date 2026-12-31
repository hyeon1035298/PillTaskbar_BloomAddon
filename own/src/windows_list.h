// SPDX-License-Identifier: GPL-3.0-only
// Which windows the taskbar shows, and when that changes. The list is always read anew from Windows, never carried on
// from events, so a missed event is made good by the next one.
//
// Changes come as shell hook messages, the flashing of a window among them. Windows sends those only while a shell is
// running, so for as long as explorer is down WinEvents stand in for them.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace own {

struct AppWindow {
    HWND handle;
    std::wstring app;   // its AppUserModelID, or its program's path in the shape Windows gives one
    std::wstring path;  // its program
    std::wstring title;
    HMONITOR monitor;
    bool active, flashing;
    DWORD process = 0;
    UINT_PTR arrival = 0;  // stable for the lifetime of this window and app
};

namespace windows_list {

// `host` gets the shell hook messages (IsShellHook) and kMsgRefresh.
// Notify the owner of other per-window data before the deferred refresh.
void Watch(HWND host, void (*retire)(HWND));
void Unwatch();
void ExplorerIs(bool up);

// Tells every window on the list that the taskbar has a button for it, as a new shell does. An app that keeps an
// ITaskbarList from before still sends its progress past this program; on this message it makes a new one.
void Announce();

// Takes a message of the host window; whether the list may have changed.
bool OnMessage(UINT message, WPARAM w, LPARAM l);

std::vector<AppWindow> Read();

// A modal popup belongs to the nearest task, not necessarily its outermost
// owner. An owned APPWINDOW and a window with a hidden owner have their own buttons.
inline HWND TaskOf(HWND window) {
    while (window && !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_APPWINDOW)) {
        const HWND owner = GetWindow(window, GW_OWNER);
        if (!owner || !IsWindowVisible(owner)) break;
        window = owner;
    }
    return window;
}

// A shell notification can retire a handle before the next refresh reaches the pill.
// A higher rank means a more recent foreground window, with Z order as the initial tie-breaker.
bool Current(const AppWindow& window, LONGLONG* rank = nullptr);
void Activate(HWND window);           // or minimises it when it is the active one
void Show(HWND window);               // brings it to the front, also when it is there already
void Front(const AppWindow& window);  // the same, but a minimised one stays so; its open dialog gets the keys
void CloseIt(HWND window);

}  // namespace windows_list
}  // namespace own
