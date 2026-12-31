// SPDX-License-Identifier: GPL-3.0-only
// Where the ink of a small drawing begins and ends, to the eye as well as to a ruler: the points of a star and the
// slope of a 7 leave air inside their bounds, so what stands beside them looks farther off than it is.
#pragma once

#include <algorithm>

namespace own {

// One side of the ink, in pixels from the drawing's left or top.
struct InkEdge {
    float hard = 0;  // the outermost ink
    float seen = 0;  // where the eye takes the side to be
};

struct Ink {
    InkEdge left, top, right, bottom;
    bool Any() const { return right.hard > left.hard; }
    float SeenWide() const { return right.seen - left.seen; }
    float SeenMidX() const { return (left.seen + right.seen) / 2; }
    float SeenMidY() const { return (top.seen + bottom.seen) / 2; }
    float HardMidY() const { return (top.hard + bottom.hard) / 2; }
};

// The part of the air between a side's outermost ink and the ink of its lines, on average, that the eye gives to what
// is outside.
inline constexpr float kSeenAir = 0.2f;

// `cover(x, y)` is how much of a pixel is ink, 0 to 1.
template <class Cover>
Ink InkOf(int width, int height, Cover&& cover) {
    // `at(line, i)` is the pixel `i` deep in one of the lines that run inwards from a side.
    auto side = [](int lines, int depth, auto&& at) {
        constexpr float kFringe = 0.1f;  // a line with less than this at its darkest has no ink to be seen
        float hard = float(depth), air = 0, weight = 0;
        for (int line = 0; line < lines; line++) {
            float darkest = 0;
            for (int i = 0; i < depth; i++) darkest = std::max(darkest, float(at(line, i)));
            if (darkest < kFringe) continue;
            // A pixel that is partly ink counts as ink by that share.
            float begins = 0, so = 0;
            for (int i = 0; i < depth && so < darkest; i++) {
                so = std::max(so, float(at(line, i)));
                begins += 1 - so / darkest;
            }
            hard = std::min(hard, begins);
            air += begins * darkest;
            weight += darkest;
        }
        return weight > 0 ? InkEdge{hard, hard + kSeenAir * (air / weight - hard)} : InkEdge{hard, hard};
    };
    auto fromEnd = [](InkEdge e, int depth) { return InkEdge{float(depth) - e.hard, float(depth) - e.seen}; };
    Ink ink;
    ink.left = side(height, width, [&](int y, int i) { return cover(i, y); });
    if (ink.left.hard >= float(width)) return {};
    ink.right = fromEnd(side(height, width, [&](int y, int i) { return cover(width - 1 - i, y); }), width);
    ink.top = side(width, height, [&](int x, int i) { return cover(x, i); });
    ink.bottom = fromEnd(side(width, height, [&](int x, int i) { return cover(x, height - 1 - i); }), height);
    return ink;
}

}  // namespace own
