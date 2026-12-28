// SPDX-License-Identifier: GPL-3.0-only
// The signs Windows 11 draws in its taskbar itself, so that they come as no tray icon: network, volume, battery and the
// keyboard's language. Each is read with documented calls when the pill is drawn; nothing asks for them in between.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "options.h"

namespace own::system_signs {

enum class Kind { kNetwork, kVolume, kBattery, kLanguage };

struct Sign {
    Kind kind;
    std::wstring glyph;  // of Segoe Fluent Icons or Segoe MDL2 Assets
    std::wstring text;   // the language, which has no glyph
    std::wstring name;
};

// Those the settings show. A PC without a battery has no sign of one.
std::vector<Sign> Read(const Options& options);
// The Settings page or panel of Windows a press opens.
const wchar_t* Opens(Kind kind);

}  // namespace own::system_signs
