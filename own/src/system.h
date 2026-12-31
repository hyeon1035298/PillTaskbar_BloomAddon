// SPDX-License-Identifier: GPL-3.0-only
// The signs Windows 11 draws in its taskbar itself, so that they come as no tray icon: the microphone and the location
// while in use, input modes, system features, network, volume, battery and the bell. A thread of
// its own reads them and sleeps until Windows says that one of them changed, so nothing is asked for in between and a
// slow service never holds up the pill.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "options.h"

namespace own::system_signs {

// In the order they stand in. The bell has its place after the clock.
enum class Kind {
    kMicrophone,
    kLocation,
    kStudio,
    kRecall,
    kCopilot,
    kMode,
    kLanguage,
    kNetwork,
    kVolume,
    kBattery,
    kBell
};

struct Sign {
    Kind kind;
    std::wstring glyph;  // of Segoe Fluent Icons or Segoe MDL2 Assets
    std::wstring text;   // a language or IME letter rendered in the text font
    std::wstring name;   // for a screen reader, in Bloom's language
    bool operator==(const Sign&) const = default;
};

// A notification only. Take moves the newest signs to the UI on its own thread.
inline constexpr UINT kMsgSigns = WM_APP + 22;
// False without news. `firstMs`: how long to wait for the initial reading.
bool Take(std::vector<Sign>& signs, DWORD firstMs = 0);

// Those the settings show, and no thread without any. While the battery is shown, `host` also gets WM_POWERBROADCAST
// with PBT_POWERSETTINGCHANGE for its level and the charger: a Look at the battery is the answer to that.
void Configure(HWND host, const Options& options, std::vector<Sign>& signs);
void Stop(bool wait = true);
// Reads one again, or all of them, for what Windows only tells windows.
void Look(Kind kind);
void Look();
// HSHELL_LANGUAGE calls Look(kLanguage); an activation alone need not read the same input buttons again.
void Activated();
void StepVolume(int steps);

// The three Windows has as one button. A press on it is for Bloom's system panel first (status_cell.h).
constexpr bool Quick(Kind kind) {
    return kind == Kind::kNetwork || kind == Kind::kVolume || kind == Kind::kBattery;
}
// The panel or the page of Windows a press opens, and the page of Settings a right click does.
const wchar_t* Opens(Kind kind);
const wchar_t* Settings(Kind kind);

}  // namespace own::system_signs
