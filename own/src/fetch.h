// SPDX-License-Identifier: GPL-3.0-only
// Names, programs and pictures of apps, and the order Windows' own taskbar has them in. A process that lives for a
// moment reads them: UI Automation and the shell's app folder would stay in the memory of whoever loads them.
#pragma once

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace own {

struct App {
    std::wstring id, name, path;
    bool folder = false;           // the add-on's button for a folder of apps, whose path it then has
    std::wstring members;          // a folder's apps, their IDs and programs, one on a line
    int size = 0;                  // of the picture, in pixels
    std::vector<uint32_t> pixels;  // premultiplied, top down
};

namespace fetch {

inline constexpr wchar_t kProgram = L'|';  // between an ID and its program; no path has one

// Runs in the helper's process: writes the apps to standard output. Without IDs, those of Windows' taskbar in order. An
// ID may also be a picture file (.svg and what Windows can read). `folders`: where the add-on's folders of apps are.
int Run(int size, const std::wstring& folders, std::vector<std::wstring> ids);

// Reads Windows' taskbar on the desktop the user works on and prints how much of it was understood, without names.
int Probe();

// Starts the helper; `done` runs on a thread of its own when it has ended.
void Start(int size,
           const std::wstring& folders,
           const std::vector<std::wstring>& ids,
           std::function<void(std::vector<App>)> done);

}  // namespace fetch
}  // namespace own
