// SPDX-License-Identifier: GPL-3.0-only
// What a press on the pill starts in other programs: Windows' Start menu and panels, Bloom, an app.
#pragma once

#include <string>

namespace own::launcher {

// Windows' own address of its notification center.
inline constexpr wchar_t kNotifications[] = L"ms-actioncenter:";

void ShowStart();
void ShowBloom();
void Run(const std::wstring& app);       // its ID, or its program
void Open(const std::wstring& address);  // of a page or a panel of Windows

}  // namespace own::launcher
