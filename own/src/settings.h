// SPDX-License-Identifier: GPL-3.0-only
// Reads the add-on's own settings, so that this taskbar is set up on the same page of Bloom: values.json and prefs.json
// in the add-on's data folder and Bloom's settings.json (docs/addon-protocol.md). Nothing is written. A key that is not
// there has the default of the add-on's settings block.
#pragma once

#include <windows.h>

#include "options.h"

namespace own::settings {

// The folders the add-on and Bloom use in Bloom's local folder; empty: the installed one's.
void Locate(Options& options, std::wstring bloomLocal);
// Fills in what the files in Options::data say.
void Read(Options& options);
// The edge set for one monitor, else Options::edge.
Edge EdgeOn(const Options& options, HMONITOR monitor);

}  // namespace own::settings
