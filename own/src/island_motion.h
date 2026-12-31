// SPDX-License-Identifier: GPL-3.0-only
// The island and the stationary bar share one progress, including after a reversal.
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace own::morph {

constexpr int kLength = 280, kHoverIn = 300, kHoverOut = 220;
constexpr float kContentOut = 0.30f, kShapeFade = 0.50f;

inline double Now() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

// Composition takes time on the x axis, not as the Bezier parameter. Both curves are monotone in x.
inline double Ease(double time, bool hover = false) {
    if (time <= 0 || time >= 1) return std::clamp(time, 0., 1.);
    auto cubic = [](double t, double a, double b) {
        const double u = 1 - t;
        return t * (3 * u * (u * a + t * b) + t * t);
    };
    double lo = 0, hi = 1;
    for (int i = 0; i != 26; ++i) {
        const double t = (lo + hi) / 2;
        if (cubic(t, hover ? 0.37 : 0.1, hover ? 0.63 : 0.2) < time)
            lo = t;
        else
            hi = t;
    }
    return cubic((lo + hi) / 2, hover ? 0.0 : 0.9, 1.0);
}

inline float Bar(float p) {
    return std::clamp((p - kShapeFade) / (1 - kShapeFade), 0.f, 1.f);
}
inline float Content(float p) {
    return std::clamp(1 - p / kContentOut, 0.f, 1.f);
}
inline float Solid(int transparency, int hoverTransparency, float hover) {
    return (1 - transparency / 100.f) * (1 - hoverTransparency / 100.f * hover);
}
inline unsigned char Alpha(float opacity) {
    return static_cast<unsigned char>(std::lround(255 * std::clamp(opacity, 0.f, 1.f)));
}

// ColorLerpRGB interpolates the straight channels, including alpha, before the layer's opacity.
inline uint32_t Color(uint32_t from, uint32_t to, float p) {
    uint32_t value = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const float a = float((from >> shift) & 255u), b = float((to >> shift) & 255u);
        value |= uint32_t(std::lround(std::lerp(a, b, p))) << shift;
    }
    return value;
}

}  // namespace own::morph
