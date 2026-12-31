// SPDX-License-Identifier: GPL-3.0-only
// One account's usage on the pill: its mark, its number and its level. Everything is placed by the ink that is seen,
// not by the boxes of the font and of the mark's file, and stands on whole pixels.
#pragma once

#include <windows.h>

#include "bloom_look.h"
#include "canvas.h"
#include "fetch.h"
#include "ink.h"
#include "options.h"
#include "usage.h"

namespace own::meter {

inline constexpr float kOldShown = 0.45f;  // of a reading that is too old
inline constexpr float kTagMaxEm = 4.5f;

inline const wchar_t* FigureFace() {
    return TextFace(true);
}

// DIPs: the square the mark of a shape is drawn in, for who fetches its picture, and the room between two meters. The
// thin line has the mark on its own beside the number, so it is larger there and stands farther from the next one.
inline constexpr int MarkDips(bloom::UsageShape shape) {
    return shape == bloom::UsageShape::kLine ? 16 : 14;
}
inline constexpr float Apart(bloom::UsageShape shape) {
    return shape == bloom::UsageShape::kLine ? 16 : 14;
}

struct View {
    const Options& options;
    const bloom::Look& look;
    const bloom::Tones& tones;
    UINT dpi;
    bool upright;  // on a bar at the side of the screen
};

// Where the parts go, in the pixels of the canvas. The mark's and the figure's are the corners of their drawings.
struct Place {
    int markX, markY, figureX, figureY;
    // The ruler, line or edge capsule. The line's height spans whole pixels, but even a subpixel share is painted.
    Box level;
};

// What stands for a reading: a number has its unit, which the data file leaves out.
std::wstring Shown(const usage::Meter& meter);

// A figure's room along its line, and the figure in it. `size` in pixels; `stretch` under 1 condenses.
float FigureWidth(std::wstring_view text, float size);
Lettering Figure(std::wstring_view text, float size, float stretch = 1);

// Along the bar in DIPs, including the unit drawn beside a number.
float Length(const View& view, const usage::Meter& meter);

// The complete run as drawn, fitted for the widest value on the same bar.
Lettering FigureOf(const View& view, const usage::Meter& meter, const Box& box);

// `box` is the meter's room on the pill, `side` the mark's drawing, `mark` and `figure` the ink in the drawings.
Place PlaceOf(const View& view, const Box& box, int side, const Ink& mark, const Ink& figure);

// An empty or transparent picture leaves the account's letter in its place on either surface.
Ink MarkInk(const App* mark);
// Brand greys use the surface's normal text colour. In mono mode use the reading's ink, including warnings and age.
void DrawMark(Canvas& c, const App& mark, int x, int y, bool brand, bool old, uint32_t text, uint32_t ink);

// `mark` is null where there is none; the account's letter then stands for it.
void Draw(Canvas& c, const View& view, const usage::Meter& meter, const App* mark, const Box& box);

}  // namespace own::meter
