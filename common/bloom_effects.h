// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

namespace bloom {

inline bool HighContrast() {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
           (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

// Called when choosing a material, not while animating it. The launcher may start
// after a companion, and the standalone host also works without the launcher.
inline bool SystemAllowsGlass() {
    if (HighContrast()) return false;
    if (GetSystemMetrics(SM_REMOTESESSION)) return false;
    SYSTEM_POWER_STATUS power{};
    if (GetSystemPowerStatus(&power) && power.SystemStatusFlag == 1) return false;
    DWORD enabled = 1, size = sizeof(enabled);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &enabled, &size) != ERROR_SUCCESS ||
           enabled != 0;
}

}  // namespace bloom
