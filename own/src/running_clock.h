// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace own::running {

inline constexpr int kIconCanvas = 256;

// Distance from (x, y) to the segment from the origin to (ex, ey).
inline float SegmentDistance(float x, float y, float ex, float ey) {
    float t = std::clamp((x * ex + y * ey) / (ex * ex + ey * ey), 0.f, 1.f);
    return std::hypot(x - ex * t, y - ey * t);
}

// The loose folder's icon, drawn as the folder icon sets are: a squircle tile with a
// diagonal gradient and one flat glyph, here a clock at three. The silver (`light`) or
// the graphite tile, as the sets come in both.
inline std::vector<uint32_t> ClockIcon(bool light) {
    constexpr float kCenter = kIconCanvas / 2.f;
    constexpr float kTile = 102, kTileCurve = 5.9f;  // the sets' tile: 204 of 256, n = 5.9
    constexpr float kRing = 48.5f, kStroke = 15, kHand = 14;
    constexpr float kLight[3][3] = {{0xF7, 0xF7, 0xF9}, {0xBA, 0xBA, 0xC0}, {0x1C, 0x1C, 0x1F}};
    constexpr float kDark[3][3] = {{0x5E, 0x5E, 0x64}, {0x3C, 0x3C, 0x42}, {0xFF, 0xFF, 0xFF}};
    const auto& [top, bottom, glyph] = light ? kLight : kDark;
    std::vector<uint32_t> canvas(kIconCanvas * kIconCanvas, 0);
    for (int y = 0; y < kIconCanvas; y++)
        for (int x = 0; x < kIconCanvas; x++) {
            float px = x + 0.5f - kCenter, py = y + 0.5f - kCenter;
            // A superellipse's own measure is close enough to its distance at the edge.
            float edge =
                std::pow(std::pow(std::fabs(px), kTileCurve) + std::pow(std::fabs(py), kTileCurve), 1 / kTileCurve) -
                kTile;
            float tile = std::clamp(0.5f - edge, 0.f, 1.f);
            if (tile <= 0) continue;
            float ring = std::fabs(std::hypot(px, py) - kRing) - kStroke / 2;
            float hands = std::min(SegmentDistance(px, py, 0, -27), SegmentDistance(px, py, 20, 0)) - kHand / 2;
            float mark = std::clamp(0.5f - std::min(ring, hands), 0.f, 1.f);
            float t = std::clamp((px + py + 2 * kTile) / (4 * kTile), 0.f, 1.f);
            auto channel = [&](int i) {
                float fill = top[i] + (bottom[i] - top[i]) * t;
                return uint32_t((fill + (glyph[i] - fill) * mark) * tile + 0.5f);
            };
            canvas[y * kIconCanvas + x] =
                uint32_t(tile * 255 + 0.5f) << 24 | channel(0) << 16 | channel(1) << 8 | channel(2);
        }
    return canvas;
}

}  // namespace own::running
