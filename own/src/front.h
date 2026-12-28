// SPDX-License-Identifier: GPL-3.0-only
// The window apps find when they look for the taskbar. Windows' DLLs inside an app send it tray icons (WM_COPYDATA from
// Shell_NotifyIcon), reserved screen edges (from SHAppBarMessage) and progress, overlay icons and thumbnail buttons
// (from ITaskbarList). It reads what the pill shows and passes everything on to Windows' own taskbar, whose answer the
// app gets, so that taskbar is complete at any moment and takes over by itself when this window is gone: FindWindow
// then finds it again.
//
// The window has a thread of its own, so that no app waits for the pill's drawing.
#pragma once

#include <windows.h>
#include <shellapi.h>

#include <map>
#include <string>
#include <vector>

namespace own {

struct TrayIcon {
    HWND owner = nullptr;
    UINT id = 0;
    GUID guid{};           // of an icon that is told apart by it, else zeros
    UINT callback = 0;     // the message its owner gets for clicks
    UINT version = 0;      // NIM_SETVERSION's
    HICON icon = nullptr;  // a copy of its own
    std::wstring tip;
    bool hidden = false;
    RECT place{};  // where the pill shows it, on the screen
};

// A button an app has under its window's preview.
struct ThumbButton {
    UINT id = 0, flags = 0;  // THUMBBUTTONFLAGS
    HICON icon = nullptr;    // a copy of its own
    std::wstring tip;
};

struct Badge {
    HICON overlay = nullptr;  // a copy of its own
    std::wstring overlayText;
    UINT progressState = 0;  // TBPFLAG
    int progress = 0;        // 0 to 100
    std::vector<ThumbButton> buttons;
    bool noTab = false;  // taken out with ITaskbarList::DeleteTab
};

namespace front {

// Starts the thread; `host` gets kMsgIcons, kMsgBadge and kMsgWindowsBar. Returns when the window is there.
void Start(HWND host);
void Stop();

// Asks the apps to add their icons again, as a new explorer does.
void AskForIcons();
void Adopt(const COPYDATASTRUCT& icons);  // from the instance before
void SendIcons(HWND to);

// Copies; the handles in them stay the front's and are good until its next change of that icon.
std::vector<TrayIcon> Icons();
std::map<HWND, Badge> Badges();
void Forget(HWND window);  // it is gone

void SetPlace(HWND owner, UINT id, RECT place);
// A mouse message on an icon, as its owner's version expects it.
void Click(const TrayIcon& icon, UINT message, POINT at);
// A press on a button under the preview of `window`.
void Press(HWND window, UINT button);

}  // namespace front
}  // namespace own
