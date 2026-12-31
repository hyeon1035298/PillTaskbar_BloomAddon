// SPDX-License-Identifier: GPL-3.0-only
#include "island_body.h"

#include <algorithm>
#include <cmath>
#include <string_view>

#include "island_line.h"
#include "island_motion.h"

namespace own {

namespace {

constexpr float kPadding = 0.4f;          // times the island's height
constexpr float kFlare = 8, kLeast = 64;  // DIPs

// The fillets from the edge into the body, in a square of 8, by the corner of it that is full.
constexpr float kSquare = 8;
constexpr std::string_view kBottomRight = "M0,8C4.42,8 8,4.42 8,0L8,8Z", kBottomLeft = "M8,8C3.58,8 0,4.42 0,0L0,8Z",
                           kTopRight = "M0,0C4.42,0 8,3.58 8,8L8,0Z", kTopLeft = "M8,0C3.58,0 0,3.58 0,8L0,0Z";
struct Fillets {
    std::string_view before, after;  // the body, along the edge
};
Fillets FilletsAt(Edge edge) {
    switch (edge) {
        case Edge::kTop:
            return {kTopRight, kTopLeft};
        case Edge::kLeft:
            return {kBottomLeft, kTopLeft};
        case Edge::kRight:
            return {kBottomRight, kTopRight};
        default:
            return {kBottomRight, kBottomLeft};
    }
}

// From `a` on along the edge and from `f` on away from it, on a paper `high` from the edge.
Box From(Edge edge, float high, float a, float f, float along, float away) {
    switch (edge) {
        case Edge::kTop:
            return {a, f, along, away};
        case Edge::kLeft:
            return {f, a, away, along};
        case Edge::kRight:
            return {high - f - away, a, away, along};
        default:
            return {a, high - f - away, along, away};
    }
}

}  // namespace

int DrawIsland(std::unique_ptr<Canvas>& paper,
               const Options& options,
               const Shown& shown,
               Slot slot,
               Edge edge,
               int most,
               UINT dpi,
               std::vector<edit::Section>& sections,
               std::unique_ptr<Canvas>* layer,
               const load::Figures* figures) {
    sections.clear();
    const bool side = edge == Edge::kLeft || edge == Edge::kRight;
    const auto scale = [&](float dips) { return std::round(dips * float(dpi) / 96); };
    const float high = scale(float(options.islandHeight)), padding = std::round(high * kPadding);
    // In a corner its end there is straight: the body goes on past the screen.
    const bool middle = slot == Slot::kMiddle;
    const float flare = std::min(scale(kFlare), std::floor(high / 2)), before = slot == Slot::kStart ? 0 : flare,
                after = slot == Slot::kEnd ? 0 : flare, room = float(middle ? most : most / 3) - before - after;
    const float set = slot == Slot::kMiddle ? scale(float(options.islandWidth)) : 0;
    const IslandLine line(options, shown, slot, side, high, (set > 0 ? std::min(set, room) : room) - 2 * padding, dpi,
                          figures);
    const float content = line.Length();
    if (content <= 0) {
        paper.reset();
        if (layer) layer->reset();
        return 0;
    }
    float body = set > 0 ? std::max(set, high) : std::max({content + 2 * padding, high, middle ? scale(kLeast) : 0});
    if (side) body = std::max(body, content + 2 * padding);  // an upright line has nothing that could give way
    body = std::min(std::ceil(body), room);
    const int along = int(before + body + after), away = int(high);
    const int width = side ? away : along, height = side ? along : away;
    if (!paper || paper->Width() != width || paper->Height() != height) paper = std::make_unique<Canvas>(width, height);
    Canvas& c = *paper;
    c.Clear();
    const uint32_t fill = IslandLine::Fill(options);
    // The round corners that are not to be seen lie past the edge.
    const float from = slot == Slot::kStart ? -high : before,
                to = slot == Slot::kEnd ? before + body + high : before + body;
    c.Fill(From(edge, high, from, -high, to - from, 2 * high), high / 2, bloom::Flat(fill));
    const Fillets fillets = FilletsAt(edge);
    if (before > 0) c.Path(fillets.before, kSquare, From(edge, high, 0, 0, flare, flare), fill);
    if (after > 0) c.Path(fillets.after, kSquare, From(edge, high, before + body, 0, flare, flare), fill);
    const float at = std::round(before + (body - content) / 2);
    if (layer) {
        if (!*layer || (*layer)->Width() != width || (*layer)->Height() != height)
            *layer = std::make_unique<Canvas>(width, height);
        (*layer)->Clear();
        line.Draw(**layer, at, sections);
        c.Paste(**layer, 0, 0);
    } else {
        line.Draw(c, at, sections);
    }
    GdiFlush();
    return along;
}

void DrawMorph(Canvas& frame,
               Edge edge,
               Box island,
               Box pill,
               float pillRadius,
               UINT dpi,
               uint32_t islandFill,
               uint32_t pillFill,
               float progress,
               const Canvas* content) {
    frame.Clear();
    const bool side = edge == Edge::kLeft || edge == Edge::kRight;
    const float high = side ? island.w : island.h;
    const float radius = high / 2;
    const float flare = std::min(std::round(kFlare * float(dpi) / 96), std::floor(radius));
    Box from = From(edge, high, flare, -radius, (side ? island.h : island.w) - 2 * flare, high + radius);
    from.x += island.x;
    from.y += island.y;
    const auto at = [progress](float a, float b) { return std::lerp(a, b, progress); };
    const Box body{at(from.x, pill.x), at(from.y, pill.y), at(from.w, pill.w), at(from.h, pill.h)};
    const float corner = at(radius, std::min({pillRadius, pill.w / 2, pill.h / 2}));
    const float size = flare * (1 - progress);
    // Keep the body opaque. The window cross-fades against the bar and its glass.
    const uint32_t fill = morph::Color(islandFill, pillFill, progress) | 0xff000000;
    frame.Fill(body, corner, bloom::Flat(fill));
    if (size > 0) {
        // The fillets pivot around the two points at which the body meets the edge.
        const Fillets fillets = FilletsAt(edge);
        const float span = side ? body.h : body.w;
        const float depth = side ? body.w : body.h;
        auto square = [&](float along) {
            Box b = From(edge, depth, along, radius * (1 - progress), size, size);
            b.x += body.x;
            b.y += body.y;
            return b;
        };
        frame.Path(fillets.before, kSquare, square(-size), fill);
        frame.Path(fillets.after, kSquare, square(span), fill);
    }
    if (content && morph::Content(progress) > 0)
        frame.Paste(*content, int(island.x), int(island.y), morph::Content(progress));
}

}  // namespace own
