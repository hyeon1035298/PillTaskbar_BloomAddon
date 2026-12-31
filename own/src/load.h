// SPDX-License-Identifier: GPL-3.0-only
// The memory widget's readings, or local readings while it is absent.
#pragma once

#include <windows.h>

namespace own::load {

inline constexpr UINT kEveryMs = 5000;
inline constexpr UINT kFirstMs = 1000;  // until a first figure of the processor is there

enum class Style { kLine, kFill, kSolid };

struct Figures {
    int memory = -1, cpu = -1;  // percent; -1 while no reading is available
    Style style = Style::kFill;
    bool widget = false;
    bool operator==(const Figures&) const = default;
};

// For one thread. Those who ask at about the same time get the same figures.
Figures Read();

}  // namespace own::load
