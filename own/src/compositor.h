// SPDX-License-Identifier: GPL-3.0-only
// Windows' own compositor, for windows that it draws alone. No graphics device is made here.
#pragma once

#include <windows.h>

#include <unknwn.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.h>

namespace own {

namespace wuc = winrt::Windows::UI::Composition;

// The one of the thread with the bar's windows. These throw winrt::hresult_error where Windows cannot do it.
wuc::Compositor& TheCompositor();
wuc::Desktop::DesktopWindowTarget TargetOf(HWND window);

// Whether the compositor may show what lies behind that window. Windows 11 is the first that can.
bool AllowBackdrop(HWND window);

}  // namespace own
