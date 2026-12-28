// SPDX-License-Identifier: GPL-3.0-only
// The pages over the pill: a folder's apps, an app's menu and the details of the usage. They are the add-on's own XAML
// pages in a program of their own (own/pages/main.cpp), which lives from the press until the page closes: XAML would
// stay in the memory of whoever shows it.
#pragma once

#include <windows.h>

#include <string>

#include "options.h"

namespace own::pages {

enum class Page { kFolder, kFolderMenu, kApp, kUsage };

// `button` is what was pressed, on the screen; `what` the folder, or the app's ID, and `name` how it is called. A press
// on what the open page is about closes that page and opens none.
void Open(const Options& options,
          Page page,
          Edge edge,
          RECT button,
          const std::wstring& what,
          const std::wstring& name);
// A button of the mouse goes down on the pill, before an open page closes for it.
void Pressed();

}  // namespace own::pages
