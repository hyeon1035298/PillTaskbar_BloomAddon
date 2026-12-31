// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <cmath>
#include <utility>

#include "fetch.h"

namespace own {

// A cached mark can come from another monitor. Keep the physical size of the slot on this one. Never filter a
// native-size image; for the transition interpolate the premultiplied channels together.
inline App FitPicture(const App& mark, int side) {
    if (side < 1 || side > 1024 || mark.size < 1 || mark.pixels.size() != size_t(mark.size) * mark.size) return {};
    App fit{.size = side, .pixels = std::vector<uint32_t>(size_t(side) * side)};
    auto source = [&](int at) {
        return std::clamp((float(at) + 0.5f) * mark.size / side - 0.5f, 0.0f, float(mark.size - 1));
    };
    for (int y = 0; y < side; ++y) {
        const float sy = source(y);
        const int top = int(sy), bottom = std::min(top + 1, mark.size - 1);
        for (int x = 0; x < side; ++x) {
            const float sx = source(x);
            const int left = int(sx), right = std::min(left + 1, mark.size - 1);
            for (int shift = 0; shift < 32; shift += 8) {
                auto sample = [&](int row) {
                    const auto* p = mark.pixels.data() + size_t(row) * mark.size;
                    return std::lerp(float(p[left] >> shift & 255), float(p[right] >> shift & 255), sx - left);
                };
                const float channel = std::lerp(sample(top), sample(bottom), sy - top);
                fit.pixels[size_t(y) * side + x] |= uint32_t(channel + 0.5f) << shift;
            }
        }
    }
    return fit;
}

inline void SizePicture(App& picture, int side) {
    if (!picture.size || picture.size == side) return;
    auto sized = FitPicture(picture, side);
    picture.size = sized.size;
    picture.pixels = std::move(sized.pixels);
}

}  // namespace own
