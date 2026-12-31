// SPDX-License-Identifier: GPL-3.0-only
// The pages over the pill: a folder's apps, an app's menu and the details of the usage. They are the add-on's own XAML
// pages in a program of their own (own/pages/main.cpp). Each process handles one request.
#pragma once

#include <windows.h>

#include <string>

#include "folder_timing.h"
#include "options.h"

namespace own::pages {

enum class Page { kFolder, kFolderMenu, kApp, kUsage, kSong, kCall, kShowUsage };

// Keep one unpublished XAML island ready for the next press, shared across monitors. It reads the pinned folders and
// running apps from what the bar published in `data`, with pictures for a pill of this DPI.
void Prepare(const std::wstring& data, UINT dpi, bool retry = false);

struct FolderPress {
    DWORD start = 0, hold = 0, prepare = MAXDWORD;
    PCWSTR route = nullptr;
    LONGLONG pressed = 0, sent = 0;  // folder_timing's clock
    unsigned folder = 0;             // folder_timing::Tag

    void Begin(const std::wstring& id, DWORD release, DWORD held);
    void Repeated() const;
    void Finish(PCWSTR outcome, DWORD tick = GetTickCount(), const folder_timing::Timing& timing = {});
};

// `button` is what was pressed, on the screen; `what` the folder, or the app's ID, and `name` how it is called. A press
// on what the open page is about closes that page and opens none. `windows` is a folder's FirstView. Returns the new
// page's PID, or zero for a toggle or failure.
DWORD Open(HWND bar,
           const Options& options,
           Page page,
           Edge edge,
           RECT button,
           const std::wstring& what,
           const std::wstring& name,
           FolderPress* press = nullptr,
           const std::wstring& windows = {});
// A button of the mouse goes down on the pill, before an open page closes for it.
void Pressed();

// Only direct usage launches are eligible. Checking a PID never adopts an existing window.
bool UsageChild(DWORD pid);
void ReapUsage();

}  // namespace own::pages
