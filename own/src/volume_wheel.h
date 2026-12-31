// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <algorithm>
#include <utility>

namespace own::system_signs {

// Never apply a stale wheel gesture to speakers that came in after it.
struct WheelSteps {
    static constexpr DWORD kExpiryMs = 350;
    int steps = 0;
    ULONGLONG time = 0;

    void Add(int delta, ULONGLONG now) {
        if (now - time > kExpiryMs) steps = 0;
        steps = std::clamp(steps + std::clamp(delta, -20, 20), -20, 20);
        time = now;
    }
    int Take(ULONGLONG now) {
        const auto count = std::exchange(steps, 0);
        return now - time <= kExpiryMs ? count : 0;
    }
};

}  // namespace own::system_signs
