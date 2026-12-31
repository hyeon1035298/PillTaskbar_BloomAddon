// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <string>

namespace own {

std::wstring SelfPath();

// Starts a program on the same desktop and returns its process. `output` (or null) becomes its standard output;
// `thread` (or null) gets its first thread.
HANDLE StartProgram(const std::wstring& path,
                    const std::wstring& arguments,
                    HANDLE output = nullptr,
                    HANDLE* thread = nullptr);

// Only a bar and its guard pass on the host's event. Never use this for pages or apps.
HANDLE StartKeeper(const std::wstring& path, const std::wstring& arguments);

// The name of the desktop this thread is on.
std::wstring DesktopName();

}  // namespace own
