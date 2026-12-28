// SPDX-License-Identifier: GPL-3.0-only
// Draws an .svg file with Windows' own drawing (Direct2D, on the processor). Only the app reader's process uses it: the
// library stays in the memory of whoever loads it.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace own::svg {

// `size` pixels a side, premultiplied; empty when it cannot be drawn.
std::vector<uint32_t> Draw(const std::wstring& file, int size);

}  // namespace own::svg
