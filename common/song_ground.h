// SPDX-License-Identifier: GPL-3.0-only
// What the windows of the song and of a call lie on: the cover's colours, so blurred that only they are left, under a
// dark glass as thick as the words over it need; and for a call a dusk of Discord's blue. Each is a picture so small
// that stretching it to the window costs nothing. Plain pixels and maths, as Bloom's own mini player has it.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "bloom_look.h"

namespace bloom::ground {

// The cover is blurred in a picture of kSide by kSide; the window shows its middle, kSeen by kSeen. Pixels are
// 0xAARRGGBB, from the top left on.
inline constexpr int kSide = 64, kSeen = 44;
using Pixels = std::vector<uint32_t>;

namespace impl {

inline constexpr uint32_t kGlass = 0xFF11121A;
inline constexpr uint32_t kBare = 0xFF4A4C54;  // the quiet colour where there is no cover
// As light as the ground may be: the quieter words on a plane over it then still read at 4.5 to 1.
inline constexpr double kLightest = 0.058;

struct Rgb {
    double r = 0, g = 0, b = 0;
};

inline Rgb Of(uint32_t c) {
    return {double(c >> 16 & 0xFF), double(c >> 8 & 0xFF), double(c & 0xFF)};
}
inline uint32_t To(Rgb c) {
    auto byte = [](double v) { return uint32_t(std::lround(std::clamp(v, 0.0, 255.0))); };
    return 0xFF000000 | byte(c.r) << 16 | byte(c.g) << 8 | byte(c.b);
}
inline Rgb Mixed(Rgb a, Rgb b, double share) {
    auto of = [&](double x, double y) { return x + (y - x) * share; };
    return {of(a.r, b.r), of(a.g, b.g), of(a.b, b.b)};
}

// The cover's own colours, more colourful than they are; where it is seen through, the quiet one is.
inline Rgb Vivid(uint32_t pixel) {
    constexpr double kColour = 1.7;
    Rgb c = Mixed(Of(kBare), Of(pixel), (pixel >> 24) / 255.0);
    double gray = 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
    auto more = [&](double v) { return std::clamp(gray + (v - gray) * kColour, 0.0, 255.0); };
    return {more(c.r), more(c.g), more(c.b)};
}

// One pass of a Gaussian blur along the rows, turned on its side: two passes blur it both ways and turn it back. What
// would lie past an edge counts for nothing.
inline std::vector<Rgb> Blurred(const std::vector<Rgb>& in) {
    constexpr double kBlur = 0.085 * kSide;
    constexpr int kReach = int(kBlur * 3);
    static const auto weights = [] {
        std::array<double, kReach + 1> w{};
        for (int i = 0; i <= kReach; i++) w[i] = std::exp(-i * i / (2 * kBlur * kBlur));
        return w;
    }();
    std::vector<Rgb> out(in.size());
    for (int y = 0; y < kSide; y++) {
        for (int x = 0; x < kSide; x++) {
            Rgb sum;
            double all = 0;
            for (int at = std::max(0, x - kReach); at <= std::min(kSide - 1, x + kReach); at++) {
                const Rgb& c = in[y * kSide + at];
                double w = weights[std::abs(at - x)];
                sum.r += c.r * w, sum.g += c.g * w, sum.b += c.b * w, all += w;
            }
            out[x * kSide + y] = {sum.r / all, sum.g / all, sum.b / all};
        }
    }
    return out;
}

// `c`, under as much more of the glass as makes it no lighter than words can be read on.
inline uint32_t Held(Rgb c) {
    if (Luminance(To(c)) <= kLightest) return To(c);
    double least = 0, most = 1;
    for (int i = 0; i < 8; i++) {
        double middle = (least + most) / 2;
        (Luminance(To(Mixed(c, Of(kGlass), middle))) <= kLightest ? most : least) = middle;
    }
    return To(Mixed(c, Of(kGlass), most));
}

}  // namespace impl

// Under a song. `cover`: it as kSide by kSide pixels, or none.
inline Pixels Song(const Pixels& cover) {
    using namespace impl;
    constexpr double kGlassTop = 0.50, kGlassFoot = 0.66;  // how much of the glass lies over the top and the foot
    constexpr int kEdge = (kSide - kSeen) / 2;
    std::vector<Rgb> colours(kSide * kSide, Vivid(kBare));
    if (cover.size() == colours.size()) {
        std::ranges::transform(cover, colours.begin(), Vivid);
        colours = Blurred(Blurred(colours));
    }
    Pixels seen(kSeen * kSeen);
    for (int y = 0; y < kSeen; y++) {
        double glass = kGlassTop + (kGlassFoot - kGlassTop) * y / (kSeen - 1);
        for (int x = 0; x < kSeen; x++)
            seen[y * kSeen + x] = Held(Mixed(colours[(y + kEdge) * kSide + x + kEdge], Of(kGlass), glass));
    }
    return seen;
}

// Under a call: a light in the top right and one in the bottom left corner, over a dark blue.
inline Pixels Call() {
    using namespace impl;
    constexpr uint32_t kBlue = 0xFF20233C, kHigh = 0xFF373E80, kLow = 0xFF272C58;
    constexpr double kEnds = 0.72;  // of the way to a light's rim
    auto lit = [](Rgb under, uint32_t light, double dx, double dy) {
        double away = std::hypot(dx, dy) / kEnds;
        return Mixed(Of(light), under, std::min(away, 1.0));
    };
    Pixels seen(kSeen * kSeen);
    for (int y = 0; y < kSeen; y++) {
        for (int x = 0; x < kSeen; x++) {
            double across = double(x) / (kSeen - 1), down = double(y) / (kSeen - 1);
            Rgb c = lit(Of(kBlue), kLow, across / 1.2, (1 - down) / 0.9);
            seen[y * kSeen + x] = Held(lit(c, kHigh, (across - 0.82) / 1.2, down / 0.8));
        }
    }
    return seen;
}

}  // namespace bloom::ground
