// SPDX-License-Identifier: GPL-3.0-only
#include "words.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <tuple>

namespace own {

namespace {

constexpr float kLine = 1.6f;  // of a box that has room for every script, times the size
constexpr float kBeside = 2;   // pixels: a measured width ends at the last letter's edge

float LineHigh(float size) {
    return std::ceil(size * kLine);
}

// From the top of such a box to the middle of a digit's ink. Kept: it is asked for with every word.
float InkMiddle(float size, int weight, const wchar_t* face) {
    static std::map<std::tuple<long, int, std::wstring>, float> known;
    const float high = LineHigh(size);
    const auto [at, isNew] = known.try_emplace({std::lround(size), weight, face ? face : L""}, high / 2);
    if (!isNew) return at->second;
    const int side = int(high);
    Canvas c(side, side);
    c.Clear();
    c.Text(L"0", {0, 0, high, high}, size, weight, 0xFFFFFFFF, face);
    float first = -1, last = -1, darkest = 0;
    auto ink = [&](int y) {
        uint32_t most = 0;
        for (int x = 0; x < c.Width(); x++) most = std::max(most, c.Pixels()[size_t(y) * c.Width() + x] >> 24);
        return float(most) / 255;
    };
    for (int y = 0; y < c.Height(); y++) darkest = std::max(darkest, ink(y));
    if (darkest <= 0) return at->second;
    // A row that is partly ink counts as ink by that share.
    for (int y = 0; y < c.Height(); y++)
        if (const float share = ink(y) / darkest; share > 0) {
            if (first < 0) first = float(y) + 1 - share;
            last = float(y) + share;
        }
    return at->second = (first + last) / 2;
}

// As much of the text as there is room for, with an ellipsis: a font's box puts words in its middle, so what is cut
// has to be as wide as it says for it to begin where the line above it does.
std::wstring Cut(std::wstring_view text, float wide, float size, int weight, const wchar_t* face) {
    const auto upTo = [&](size_t count) {
        while (count && (IS_HIGH_SURROGATE(text[count - 1]) || text[count - 1] == L' ')) count--;
        return std::wstring(text.substr(0, count)) + L'\u2026';
    };
    size_t fits = 0, most = text.size();
    while (fits < most)
        if (const size_t middle = (fits + most + 1) / 2; TextWidth(upTo(middle), size, weight, face) <= wide)
            fits = middle;
        else
            most = middle - 1;
    return upTo(fits);
}

}  // namespace

void Words(Canvas& c,
           std::wstring_view text,
           float x,
           float wide,
           float middle,
           float size,
           int weight,
           uint32_t colour,
           const wchar_t* face) {
    std::wstring cut;
    if (TextWidth(text, size, weight, face) > wide) {
        text = cut = Cut(text, wide, size, weight, face);
        wide = std::min(TextWidth(text, size, weight, face), wide);
    }
    const float top = std::max(0.0f, std::round(middle - InkMiddle(size, weight, face)));
    c.Text(text, {std::round(x) - kBeside, top, std::ceil(wide) + 2 * kBeside, LineHigh(size)}, size, weight, colour,
           face);
}

}  // namespace own
