// SPDX-License-Identifier: GPL-3.0-only
// The live pictures of an app's windows over its button, with their titles, a button that closes each and the buttons
// an app puts there itself. Windows draws the pictures (DwmRegisterThumbnail). The window exists only while it is open.
#pragma once

#include <windows.h>

#include <vector>

#include "front.h"
#include "options.h"
#include "windows_list.h"

namespace own::preview {

struct Shown {
    AppWindow window;
    std::vector<ThumbButton> buttons;
};

// `button`: the app's button on the screen. Opens, or changes to another app's windows.
void Open(const Options& options, HMONITOR monitor, Edge edge, RECT button, std::vector<Shown> windows);
// Closes it soon, unless the pointer goes onto it meanwhile.
void Leave();
void Close();
HWND Window();

}  // namespace own::preview
