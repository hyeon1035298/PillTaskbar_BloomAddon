// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace own::widget_pixels {

// The same tray image is displayed on every monitor. Keep the 18 DIP body centred;
// the optional level fits beneath it rather than moving the body up.
inline constexpr int kSide = 50, kBody = 36;

inline int Top(int height) {
    return std::min((kSide - std::min(kBody, height)) / 2, kSide - height);
}

// RenderTargetBitmap returns premultiplied BGRA. CreateIconIndirect takes straight channels:
// DrawIconEx applies the alpha when drawing into a transparent bitmap.
inline uint32_t Straight(uint32_t pixel) {
    const uint32_t alpha = pixel >> 24;
    if (!alpha) return 0;
    if (alpha == 255) return pixel;
    uint32_t out = alpha << 24;
    for (int shift = 0; shift < 24; shift += 8) {
        const uint32_t value = pixel >> shift & 255;
        out |= std::min(255u, (value * 255 + alpha / 2) / alpha) << shift;
    }
    return out;
}

// DrawIconEx's shrink drops whole rows. Average *all* covered samples in premultiplied
// space, including fractional pixels on each boundary. Coordinates are in 1/side units.
inline std::vector<uint32_t> Reduce(const uint32_t* pixels, int side) {
    if (!pixels || side < 1 || side > kSide) return {};
    if (side == kSide) return {pixels, pixels + kSide * kSide};
    constexpr unsigned area = kSide * kSide;
    std::vector<uint32_t> result(side * side);
    for (int y = 0; y < side; ++y) {
        const int top = y * kSide, bottom = top + kSide;
        for (int x = 0; x < side; ++x) {
            const int left = x * kSide, right = left + kSide;
            unsigned sum[4]{};
            for (int row = top / side; row * side < bottom; ++row) {
                const int height = std::min(bottom, (row + 1) * side) - std::max(top, row * side);
                for (int col = left / side; col * side < right; ++col) {
                    const int width = std::min(right, (col + 1) * side) - std::max(left, col * side);
                    const uint32_t p = pixels[row * kSide + col];
                    for (int c = 0; c < 4; ++c) sum[c] += (p >> (c * 8) & 255) * width * height;
                }
            }
            for (int c = 0; c < 4; ++c) result[y * side + x] |= ((sum[c] + area / 2) / area) << (c * 8);
        }
    }
    return result;
}
}  // namespace own::widget_pixels
