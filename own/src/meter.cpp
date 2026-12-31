// SPDX-License-Identifier: GPL-3.0-only
#include "meter.h"

#include "picture_size.h"

#include <algorithm>
#include <cmath>

namespace own::meter {

namespace {

using bloom::UsageShape;

// DIPs
constexpr float kFigure = 12.5f, kFigureAlone = 14, kLetter = 13, kRulerUpright = 30, kLine = 40, kMeterGap = 4,
                kLineGap = 7, kRulerHigh = 8, kRulerLow = 5, kLineHigh = 2, kCapsule = 28, kCapsulePad = 9, kStroke = 2,
                kPlateWidth = 40, kPlateHeight = 44, kLeastFigure = 9;
// DIPs between ink and ink: from the mark to what is beside it, from the mark to the number under it, and from either
// to the level under them. The thin line begins a little farther from its mark than a number does.
constexpr float kSeenBeside = 6, kSeenLine = 7.5f, kSeenUnder = 5, kSeenLevel = 4;
constexpr int kFigureWeight = 600;
constexpr float kTag = 12;
constexpr int kTagWeight = 400;

float Scaled(const View& v, float dips) {
    return dips * float(v.dpi) / 96;
}

// GDI's plain smoothing thins the stems of these small figures to one pixel. ClearType keeps their weight and their
// spacing; its three channels are taken together (Figure), so that no colour is left at the edges.
HFONT MakeFont(float size) {
    return CreateFontW(-int(std::lround(size)), 0, 0, 0, kFigureWeight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_NATURAL_QUALITY, DEFAULT_PITCH, FigureFace());
}

// It on a canvas, for as long as this lives.
class FigureFont {
public:
    FigureFont(HDC dc, float size) : dc_(dc), font_(MakeFont(size)), before_(SelectObject(dc, font_)) {}
    ~FigureFont() {
        SelectObject(dc_, before_);
        DeleteObject(font_);
    }
    FigureFont(const FigureFont&) = delete;
    FigureFont& operator=(const FigureFont&) = delete;

private:
    HDC dc_;
    HFONT font_;
    HGDIOBJ before_;
};

float FigureSize(const View& v) {
    return Scaled(v, v.options.usageShape == UsageShape::kNumber ? kFigureAlone : kFigure);
}

float TagWidth(const View& v, const usage::Meter& m) {
    if (v.upright || m.tag.empty()) return 0;
    const float size = Scaled(v, kTag);
    return std::min(std::round(size * kTagMaxEm), TextWidth(m.tag, size, kTagWeight));
}

float PlateWidth(const View& v, float wide) {
    const float inset = std::max(0.0f, (wide - Scaled(v, kPlateWidth)) / 2);
    return wide - 2 * std::round(inset);
}

// A single shade of grey on transparent paper follows the theme, even with brand colours on. A two-tone badge
// (e.g. a black letter on a white disc) must retain both colours. Pixels are premultiplied.
bool OneGrey(const App& mark) {
    int low = 255, high = 0;
    for (const uint32_t p : mark.pixels) {
        const int alpha = int(p >> 24);
        if (alpha < 32) continue;
        const int r = int(p >> 16 & 255) * 255 / alpha, g = int(p >> 8 & 255) * 255 / alpha,
                  b = int(p & 255) * 255 / alpha;
        const int most = std::max({r, g, b}), least = std::min({r, g, b});
        if (most - least > 24) return false;
        low = std::min(low, least);
        high = std::max(high, most);
        if (high - low > 48) return false;
    }
    return true;
}

// The nearest whole pixel; of two as near the lower number, so what lies halfway goes up or to the left.
int Nearest(float at) {
    constexpr float kHalf = 0.5f - 1.0f / 1024;  // 0.5 but for what the sums before it have lost
    return int(std::floor(at + kHalf));
}

struct Pair {
    int first, second;
};

// Two things that belong together on whole pixels. Rounded each for itself they may go apart by a pixel; of the pixels
// next to both this takes those with the least of it. `apart` weighs a wrong distance between them, `off` both being
// off to one side.
Pair Snap(float first, float second, float apart, float off) {
    Pair best{};
    float least = INFINITY;
    for (int b = int(std::floor(second)); b <= int(std::ceil(second)); b++)
        for (int a = int(std::ceil(first)); a >= int(std::floor(first)); a--) {
            const float ea = float(a) - first, eb = float(b) - second;
            const float cost = apart * (ea - eb) * (ea - eb) + off * (ea + eb) * (ea + eb);
            if (cost < least - 1e-3f) least = cost, best = {a, b};
        }
    return best;
}

// What is see-through already, as the track is, gets fainter by as much as the rest.
uint32_t Dimmed(uint32_t colour, bool old) {
    return old ? bloom::Faded(colour, kOldShown * (colour >> 24) / 255.) : colour;
}

}  // namespace

std::wstring Shown(const usage::Meter& m) {
    return m.number && !m.figure.ends_with(L'%') ? m.figure + L'%' : m.figure;
}

float FigureWidth(std::wstring_view text, float size) {
    Canvas paper(1, 1);
    const FigureFont font(paper.Dc(), size);
    SIZE s{};
    GetTextExtentPoint32W(paper.Dc(), text.data(), int(text.size()), &s);
    return float(s.cx);
}

// As Letters. `stretch` under 1 condenses at the font rasterizer.
Lettering Figure(std::wstring_view text, float size, float stretch) {
    const int pad = int(std::ceil(size / 4));
    Canvas paper(int(std::ceil(size * float(text.size()))) + 2 * pad, int(std::ceil(size * 1.5f)));
    paper.Clear();
    bool fitted = false;
    {
        const FigureFont font(paper.Dc(), size);
        SetTextColor(paper.Dc(), RGB(255, 255, 255));
        SetBkMode(paper.Dc(), TRANSPARENT);
        const XFORM fit{stretch, 0, 0, 1, float(pad), 0};
        fitted = stretch < 1 && SetGraphicsMode(paper.Dc(), GM_ADVANCED) && SetWorldTransform(paper.Dc(), &fit);
        TextOutW(paper.Dc(), fitted ? 0 : pad, 0, text.data(), int(text.size()));
        GdiFlush();
    }
    Lettering word{paper.Width(), paper.Height()};
    word.cover.resize(size_t(word.width) * word.height);
    for (size_t i = 0; i < word.cover.size(); i++) {
        const uint32_t p = paper.Pixels()[i];
        // A condensed stem can be narrower than a pixel. Give the centre sample more weight to keep its foot visible.
        const uint32_t centre = p >> 8 & 255, sum = (p & 255) + centre + (p >> 16 & 255);
        word.cover[i] = uint8_t(fitted ? (sum + centre + 2) / 4 : sum / 3);
    }
    word.ink = InkOf(word.width, word.height,
                     [&](int x, int y) { return float(word.cover[size_t(y) * word.width + x]) / 255; });
    return word;
}

float Length(const View& v, const usage::Meter& m) {
    if (v.upright) {
        if (v.options.usageShape == UsageShape::kEdge) return kPlateHeight;
        return v.options.usageShape == UsageShape::kNumber ? 34 : 40;
    }
    const float tag = TagWidth(v, m);
    const float mark = float(MarkDips(v.options.usageShape)) + (tag > 0 ? kMeterGap + tag * 96 / float(v.dpi) : 0);
    // The line is as long for every account, so its meter is as wide with any number.
    if (v.options.usageShape == UsageShape::kLine) return mark + kLineGap + kLine;
    const float words = mark + kMeterGap + FigureWidth(Shown(m), FigureSize(v)) * 96 / float(v.dpi);
    switch (v.options.usageShape) {
        case UsageShape::kNumber:
            return words;
        case UsageShape::kEdge:
            return words + 2 * kCapsulePad;
        default:
            // Reserve the same footprint for every account, including a three-digit limit.
            return std::max(mark + kMeterGap + kLine, words);
    }
}

Lettering FigureOf(const View& v, const usage::Meter& m, const Box& box) {
    const std::wstring shown = Shown(m);
    float size = FigureSize(v), stretch = 1;
    if (v.upright) {
        const bool edge = v.options.usageShape == UsageShape::kEdge;
        const float wide = std::round(box.Right()) - std::round(box.x);
        const float room = (edge ? PlateWidth(v, wide) : wide) - 2 * Scaled(v, edge ? kStroke + 1 : 1);
        // Fit 100% once for all values, so neither a warning nor a third digit changes the type size.
        const float normal = FigureWidth(L"100%", size);
        if (normal > room) {
            size = std::max(Scaled(v, kLeastFigure), std::floor(size * room / normal));
            // At the minimum em, condense only runs that still need it. Shorter values keep their counters open.
            const float measured = FigureWidth(shown, size);
            if (measured > room) stretch = std::max(room / measured, 0.1f);
        }
    }
    Lettering word = Figure(shown, size, stretch);
    if (!m.number && v.options.usageShape == UsageShape::kLine) {
        // A dash stands where it does among digits, over a line at the height of the other accounts' lines.
        const Ink digit = Figure(L"0", size).ink;
        word.ink.top = digit.top;
        word.ink.bottom = digit.bottom;
    }
    return word;
}

Place PlaceOf(const View& v, const Box& box, int side, const Ink& mark, const Ink& figure) {
    auto scale = [&](float dips) { return Scaled(v, dips); };
    const UsageShape shape = v.options.usageShape;
    const bool lined = shape == UsageShape::kRuler || shape == UsageShape::kLine;
    const bool line = shape == UsageShape::kLine;
    // The thin line lies under the number alone, the mark beside both. The ruler runs under mark and number, but on a
    // thin taskbar there is no room for that.
    const bool beside = !v.upright && (line || (lined && box.h < scale(24)));
    const float left = std::round(box.x), wide = std::round(box.Right()) - left, cx = left + wide / 2;
    const float digits = figure.bottom.hard - figure.top.hard, half = float(side) / 2;
    const float row = beside ? digits : std::max(float(side), digits);
    const float space = v.upright ? box.h - float(side) - scale(kSeenUnder) - digits : box.h - row - scale(2);
    // A line this thin would be blurred by a part of a pixel.
    const float barHigh = line    ? std::round(scale(kLineHigh))
                          : lined ? std::min(scale(kRulerHigh), std::max(scale(kStroke), space - scale(1)))
                                  : 0;
    const float gap = lined ? std::clamp(space - barHigh, scale(1), scale(kSeenLevel)) : 0;
    const float under = gap + barHigh;
    // A mark that fills its square to the edges leaves less room beside it.
    auto between = [&](float inks) {
        const float fringe =
            std::max(mark.left.seen - mark.left.hard, beside ? 0.0f : figure.right.hard - figure.right.seen);
        return std::min(scale(line ? kSeenLine : kSeenBeside), wide - inks - 2 * fringe);
    };
    float cy = box.y + box.h / 2;
    Place p{};

    if (v.upright) {
        if (shape == UsageShape::kEdge) {
            const float w = PlateWidth(v, wide), h = std::round(box.h);
            p.level = {cx - w / 2, float(Nearest(cy - h / 2)), w, h};
            cy = p.level.y + h / 2;
        }
        // The outer box may be asymmetric within the source file. Centre the actual mark and the complete run.
        const float top = cy - (float(side) + scale(kSeenUnder) + digits + under) / 2;
        p.markX = Nearest(cx - mark.SeenMidX());
        p.markY = Nearest(top + half - mark.SeenMidY());
        p.figureX = Nearest((cx + float(p.markX) + mark.SeenMidX()) / 2 - figure.SeenMidX());
        const float figureTop = top + float(side) + scale(kSeenUnder);
        p.figureY = Nearest(figureTop + digits / 2 - figure.HardMidY());
        if (lined) {
            const float barWide = std::min(scale(line ? kLine : kRulerUpright), wide - 2 * scale(1));
            // On an odd-width bar, break the half-pixel tie to the same side as the mark and digits.
            const float x = cx - barWide / 2;
            p.level = {line ? float(Nearest(x)) : std::round(x), float(Nearest(figureTop + digits + gap)), barWide,
                       barHigh};
        }
        return p;
    }
    if (beside) {
        const float barWide = scale(kLine), all = mark.SeenWide() + between(mark.SeenWide() + barWide) + barWide;
        const float from = cx - all / 2, top = cy - (digits + under) / 2;
        const Pair x = Snap(from - mark.left.seen, from + all - barWide, 1, 2);
        p.markX = x.first;
        p.markY = Nearest(cy - mark.SeenMidY());
        p.level = {float(x.second), float(Nearest(top + digits + gap)), barWide, barHigh};
        p.figureX = Nearest(p.level.x + barWide / 2 - figure.SeenMidX());
        p.figureY = Nearest(top + digits / 2 - figure.HardMidY());
        return p;
    }

    if (shape == UsageShape::kEdge) {
        const float high = std::round(std::min(scale(kCapsule), box.h));
        p.level = {left, float(Nearest(cy - high / 2)), wide, high};
        cy = p.level.y + high / 2;
    } else if (lined) {
        cy -= under / 2;
        p.level = {left, float(Nearest(cy + row / 2 + gap)), wide, barHigh};
    }
    const float inks = mark.SeenWide() + figure.SeenWide(), all = inks + between(inks), from = cx - all / 2;
    const Pair x = Snap(from - mark.left.seen, from + all - figure.right.seen, 1, 2);
    // The antialiasing of a curved digit can move the ink centre a fraction across
    // a rounding tie. Snap the occupied pixel rows first, then optically align the
    // individual logo against the actual ink. The text does not bob as it changes.
    const float rowMiddle = (std::round(figure.top.hard) + std::round(figure.bottom.hard)) * 0.5f;
    const Pair y = Snap(cy - half, cy - rowMiddle, 5, 1);
    p.markX = x.first;
    p.figureX = x.second;
    p.markY = Nearest(float(y.second) + figure.HardMidY() - mark.SeenMidY());
    p.figureY = y.second;
    return p;
}

Ink MarkInk(const App* mark) {
    if (!mark || mark->size <= 0 || mark->pixels.size() != size_t(mark->size) * mark->size) return {};
    const int side = mark->size;
    return InkOf(side, side, [&](int x, int y) { return float(mark->pixels[size_t(y) * side + x] >> 24) / 255; });
}

void DrawMark(Canvas& c, const App& mark, int x, int y, bool brand, bool old, uint32_t text, uint32_t ink) {
    if (brand && !OneGrey(mark))
        c.Picture(mark.pixels, mark.size, x, y, old ? kOldShown : 1);
    else
        c.Shade(mark.pixels, mark.size, x, y, brand ? Dimmed(text, old) : ink);
}

void Draw(Canvas& c, const View& v, const usage::Meter& m, const App* mark, const Box& box) {
    const bloom::Look& look = v.look;
    const UsageShape shape = v.options.usageShape;
    const bloom::Hue& hue = m.danger ? look.danger : look.warn;
    const bool alert = m.danger || m.warn;
    const uint32_t ink = Dimmed(!m.number ? look.quiet : alert ? bloom::Readable(hue.word, look) : look.text, m.old);
    const uint32_t track = Dimmed(look.track, m.old);
    const uint32_t level =
        Dimmed(alert ? bloom::Readable(hue.mark, look, {}, bloom::kMarkContrast) : v.tones.accent, m.old);

    const Lettering figure = FigureOf(v, m, box);
    Lettering letter;
    const int side = int(std::lround(Scaled(v, float(MarkDips(shape)))));
    App fitted;
    if (mark && mark->size != side) {
        fitted = FitPicture(*mark, side);
        mark = &fitted;
    }
    Ink markInk = MarkInk(mark);
    if (!markInk.Any()) {
        mark = nullptr;
        letter = Figure(m.letter, Scaled(v, kLetter));
        markInk = letter.ink;
    }
    // A tag belongs to the mark. The number and its rail keep their usual size and alignment.
    const float tag = TagWidth(v, m), gap = Scaled(v, kMeterGap);
    Ink labelled = markInk;
    if (tag > 0) labelled.right.seen += gap + tag;
    const Place p = PlaceOf(v, box, side, labelled, figure.ink);

    const float share = m.number ? std::clamp(float(m.share), 0.0f, 1.0f) : 0;
    if (shape == UsageShape::kEdge) {
        const float radius = v.upright ? Scaled(v, bloom::Corner(look, kCapsule)) : p.level.h / 2;
        const float width = Scaled(v, kStroke);
        c.RingShare(p.level, radius, width, track, level, share);
    }
    if (!mark)
        c.Shade(letter, p.markX, p.markY, ink);
    else
        DrawMark(c, *mark, p.markX, p.markY, v.options.usageBrand, m.old, look.text, ink);
    if (tag > 0) {
        const float x = std::round(p.markX + markInk.right.seen + gap), size = Scaled(v, kTag);
        const float y = std::round(p.markY + markInk.SeenMidY() - size);
        c.Text(m.tag, {x, y, tag, size * 2}, size, kTagWeight, Dimmed(look.text, m.old));
    }
    c.Shade(figure, p.figureX, p.figureY, ink);

    const Box& bar = p.level;
    if (shape == UsageShape::kLine) {
        if (share < 1) c.Fill(bar, bar.h / 2, bloom::Flat(track));
        if (share > 0) {
            const float fill = bar.w * share;
            c.Fill({bar.x, bar.y, fill, bar.h}, std::min(bar.h, fill) / 2, bloom::Flat(level));
        }
    }
    if (shape != UsageShape::kRuler) return;
    const float stroke = std::round(Scaled(v, kStroke));
    const double width = double(bar.w * 96 / float(v.dpi));
    // Keep a shorter stroke between quarter marks where the nine strokes and eight gaps fit.
    const int last = std::max(width >= 26 ? 8 : 4, bloom::RulerStrokes(width) - 1), quarter = last / 4;
    const int reached = bloom::LitStrokes(share, last);
    for (int i = 0; i <= last; i++) {
        const float high = i % quarter ? bar.h * kRulerLow / kRulerHigh : bar.h,
                    x = std::round(bar.x + (bar.w - stroke) * float(i) / float(last));
        const bool lit = i <= reached;
        c.Fill({x, bar.y + (bar.h - high) / 2, stroke, high}, stroke / 2, bloom::Flat(lit ? level : track));
    }
}

}  // namespace own::meter
