// SPDX-License-Identifier: GPL-3.0-only
// The live pictures of an app's windows over its button, with their titles, a button that closes each and the buttons
// an app puts there itself. Windows draws the pictures (DwmRegisterThumbnail). The window exists only while it is open
// and for the moment it takes to fade. One that fades takes no input and is not open any more.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "front.h"
#include "options.h"
#include "windows_list.h"

namespace own {

struct Button;

namespace preview {

struct Shown {
    AppWindow window;
    std::vector<ThumbButton> buttons;
    Thumbnail thumbnail;
};

// `button`: the app's button on the screen. Opens, or changes to another app's windows. The same button's come back
// from wherever their fading had got to.
void Open(const Options& options,
          HMONITOR monitor,
          Edge edge,
          RECT button,
          std::vector<Shown> windows,
          const std::wstring& group = {});
// Follows changes to the windows already being previewed. Never opens a preview or extends its lifetime.
void Refresh(HMONITOR monitor, const std::vector<Button>& buttons);
void Restyle(HMONITOR monitor, const Options& options, const bloom::Look& look);
// Closes it soon, unless the pointer goes onto it meanwhile.
void Leave();
void Close();
// Without a fade: they are gone when this returns. For a pill that ends, a full-screen window and a changed monitor.
// Null: on every monitor.
void Dismiss(HMONITOR monitor = nullptr);
HWND Window();
// Null unless they are open on this monitor.
HWND Window(HMONITOR monitor);
// Whether the next app's are to come at once: some are open on this monitor, or fade there since the pointer left them.
bool Warm(HMONITOR monitor);

}  // namespace preview
}  // namespace own
