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
};

namespace windows_list {

// `host` gets the shell hook messages (IsShellHook) and kMsgRefresh.
void Watch(HWND host);
void Unwatch();
void ExplorerIs(bool up);

// Tells every window on the list that the taskbar has a button for it, as a new shell does. An app that keeps an
// ITaskbarList from before still sends its progress past this program; on this message it makes a new one.
void Announce();

// Takes a message of the host window; whether the list may have changed.
bool OnMessage(UINT message, WPARAM w, LPARAM l);

std::vector<AppWindow> Read();

void Activate(HWND window);  // or minimises it when it is the active one
void Show(HWND window);      // brings it to the front, also when it is there already
void CloseIt(HWND window);

}  // namespace windows_list
}  // namespace own
