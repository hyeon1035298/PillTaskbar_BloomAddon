// SPDX-License-Identifier: GPL-3.0-only
// The taskbar as a whole: a pill on every monitor, what they show, and the order in which things come and go so that
// there is a taskbar at every moment. Windows' is put away last, after the pill can be seen and a guard watches over
// it.
#pragma once

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "pill.h"

namespace own {

struct Start {
    Options options;
    std::function<Options()> read;     // the options as the settings files say them now
    std::wstring arguments;            // as given, for the guard to start it again with
    std::vector<std::wstring> pinned;  // instead of the order of Windows' taskbar
    int deaths = 0;
    DWORD owner = 0;  // optional host process, not the launcher that handed it off
    bool askForIcons = true;
};

// Shows the taskbar until it is told to stop; returns the exit code.
int RunBar(const Start& start);

// The running instance's host window, or null.
HWND FindRunning();

}  // namespace own
