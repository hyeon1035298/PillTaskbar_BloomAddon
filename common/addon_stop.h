// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>
#include <atomic>

namespace bloom {

// A permanent hold is different from a worker finishing on its own
// reference: the runtime must not load another copy in this process.
inline constexpr DWORD kStopFailed = 1;
inline std::atomic<DWORD> stopFlags;

}  // namespace bloom
