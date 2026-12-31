// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "isolation.h"

namespace drill {
inline bool shift = false;
inline SHORT Key(int key) {
    return key == VK_SHIFT && shift ? -1 : 0;
}
}  // namespace drill

#define GetKeyState drill::Key
