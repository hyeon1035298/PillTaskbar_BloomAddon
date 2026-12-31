// SPDX-License-Identifier: GPL-3.0-only
#include "song_cell.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "words.h"

namespace own::song_cell {

namespace {

// DIPs
constexpr float kMargin = 2, kRoom = 4;  // over and under the pill, and in it over and under the plate
constexpr float kMostHigh = 40, kLeastHigh = 24, kGap = 9, kEnd = 10, kBetween = 2;
constexpr float kLarge = 13, kSmall = 11.5f;
// Parts of the plate's height
constexpr float kDial = 34.0f / 40, kCover = 25.0f / 40, kKey = 32.0f / 40, kLine = 0.06f, kMostLarge = 0.35f,
                kMostSmall = 0.31f;
constexpr float kSign = 0.44f, kNote = 0.48f;  // of a key, of the cover
constexpr int kTitleWeight = 600, kArtistWeight = 400;
constexpr float kResting = 0.5f, kCannot = 0.45f;

// The strokes of the ring where Bloom's gauges are rulers, in DIPs of a ring as wide as kRulerDial.
constexpr int kStrokes = 24;
constexpr float kRulerDial = 34, kStrokeHigh = 2.6f, kStrokeThick = 1.5f, kStrokeEdge = 0.4f;

constexpr const wchar_t *kPrevious = L"\uE892", *kPlay = L"\uE768", *kPause = L"\uE769", *kNext = L"\uE893",
                        *kMusic = L"\uE8D6";

uint32_t Premultiplied(uint32_t colour, float cover) {
    const float a = float(colour >> 24) * std::clamp(cover, 0.0f, 1.0f);
    uint32_t out = uint32_t(a + 0.5f) << 24;
    for (int s = 0; s < 24; s += 8) out |= uint32_t(float(colour >> s & 0xFF) * a / 255 + 0.5f) << s;
    return out;
}

void DrawStrokes(Canvas& c, float x, float y, float wide, float share, uint32_t lit, uint32_t rest) {
    const int side = int(std::ceil(wide));
    const float unit = wide / kRulerDial, half = wide / 2;
    const float outer = half - kStrokeEdge * unit, middle = outer - kStrokeHigh * unit / 2;
    const float turn = 2 * std::numbers::pi_v<float> / kStrokes;
    const int last = bloom::LitStrokes(share, kStrokes);
    std::vector<uint32_t> pixels(size_t(side) * side);
    for (int row = 0; row < side; row++)
        for (int col = 0; col < side; col++) {
            const float dx = float(col) + 0.5f - half, dy = float(row) + 0.5f - half;
            const int stroke = (int(std::lround(std::atan2(dx, -dy) / turn)) + kStrokes) % kStrokes;
            const float angle = float(stroke) * turn, along = dx * std::sin(angle) - dy * std::cos(angle),
                        across = dx * std::cos(angle) + dy * std::sin(angle);
            // From a line with round ends.
            const float straight = (kStrokeHigh - kStrokeThick) * unit / 2;
            const float past = std::max(std::abs(along - middle) - straight, 0.0f);
            const float out = std::hypot(across, past) - kStrokeThick * unit / 2;
            if (out < 0.5f) pixels[size_t(row) * side + col] = Premultiplied(stroke <= last ? lit : rest, 0.5f - out);
        }
    c.Picture(pixels, side, int(std::lround(x)), int(std::lround(y)));
}

float Steps(const Cell& cell) {
    return cell.dial * std::numbers::pi_v<float>;  // a pixel of the ring's way is the least that can be seen
}

}  // namespace

bool Can(const media::Song& song, int key) {
    return key == 0 ? song.canPrevious : key == 1 ? song.canToggle : song.canNext;
}

Cell Measure(const media::Song& song, const Options& options, float unit, bool alone) {
    Cell cell;
    const float high = std::round(std::clamp(float(options.height) - 2 * kMargin - 2 * kRoom, kLeastHigh, kMostHigh));
    cell.unit = unit;
    cell.high = std::round(high * unit);
    cell.dial = std::round(cell.high * kDial);
    // One parity with the plate, so that both have one middle.
    if ((int(cell.high) - int(cell.dial)) % 2) cell.dial -= 1;
    cell.wide = cell.high;
    if (alone) return cell;
    const float before = (cell.high - cell.dial) / 2, end = std::round(kEnd * unit);
    cell.large = std::min(kLarge, high * kMostLarge) * unit;
    cell.small = std::min(kSmall, high * kMostSmall) * unit;
    cell.key = std::round(cell.high * kKey) + std::round(kBetween * unit);
    const float words = std::min(
        std::max(TextWidth(song.title, cell.large, kTitleWeight), TextWidth(song.artist, cell.small, kArtistWeight)),
        std::round(float(options.mediaWidth) * unit));
    // The last key ends where the plate's end is round, the words a little before.
    const float keys = kKeys * cell.key;
    cell.words = before + cell.dial + std::round(kGap * unit);
    cell.wide = cell.words + std::max(words + end, keys + before);
    cell.keys = cell.wide - before - keys;
    return cell;
}

UINT NextMs(const Cell& cell, const media::Song& song) {
    constexpr double kLeast = 1000;
    if (!song.there || !song.playing || !song.place.Known() || cell.dial <= 0) return 0;
    const double rate = std::max(song.place.rate, 0.01);
    return UINT(std::clamp(song.place.length * 1000 / rate / double(Steps(cell)), kLeast, double(USER_TIMER_MAXIMUM)));
}

void DrawCover(Canvas& c, const media::Song& song, float x, float y, float side, uint32_t seat, uint32_t sign) {
    const int n = int(std::lround(side)), left = int(std::lround(x)), top = int(std::lround(y));
    if (n <= 0) return;
    const Box box{float(left), float(top), float(n), float(n)};
    c.Fill(box, float(n) / 2, bloom::Flat(seat));
    if (!song.cover) {
        c.Glyph(kMusic, box, std::round(float(n) * kNote), sign);
        return;
    }
    // The mean of what each pixel covers, cut round.
    const std::vector<uint32_t>& from = song.cover->pixels;
    std::vector<uint32_t> pixels(size_t(n) * n);
    for (int row = 0; row < n; row++)
        for (int col = 0; col < n; col++) {
            const float out = std::hypot(float(col) + 0.5f - float(n) / 2, float(row) + 0.5f - float(n) / 2);
            const float cover = std::clamp(float(n) / 2 - out + 0.5f, 0.0f, 1.0f);
            if (cover <= 0) continue;
            const int x0 = col * media::kCoverSide / n, y0 = row * media::kCoverSide / n;
            const int x1 = std::max((col + 1) * media::kCoverSide / n, x0 + 1),
                      y1 = std::max((row + 1) * media::kCoverSide / n, y0 + 1);
            uint32_t sum[4]{};
            for (int v = y0; v < y1; v++)
                for (int u = x0; u < x1; u++)
                    for (int i = 0; i < 4; i++) sum[i] += from[size_t(v) * media::kCoverSide + u] >> (8 * i) & 0xFF;
            const float count = float((x1 - x0) * (y1 - y0));
            uint32_t mean = 0;
            for (int i = 0; i < 4; i++) mean |= uint32_t(float(sum[i]) / count * cover + 0.5f) << (8 * i);
            pixels[size_t(row) * n + col] = mean;
        }
    c.Picture(pixels, n, left, top, song.playing ? 1 : kResting);
}

void Draw(Canvas& c,
          float x,
          float y,
          const Cell& cell,
          const media::Song& song,
          const State& state,
          const bloom::Look& look,
          bloom::UsageShape gauge) {
    x = std::round(x);
    y = std::round(y);
    const float middle = y + cell.high / 2;
    if (state.over)
        c.Fill({x, y, cell.wide, cell.high}, bloom::Corner(look, cell.high / cell.unit) * cell.unit,
               bloom::Flat(look.plane1));

    const float before = (cell.high - cell.dial) / 2;
    const Box ring{x + before, y + before, cell.dial, cell.dial};
    const float share = float(song.place.Share(media::Now()));
    if (gauge == bloom::UsageShape::kRuler) {
        DrawStrokes(c, ring.x, ring.y, ring.w, share, look.text, look.track);
    } else {
        const float line = std::max(cell.high * kLine, 1.0f);
        c.RingShare(ring, ring.w / 2, line, look.track, look.text, share);
    }
    float cover = std::round(cell.high * kCover);
    if ((int(cell.high) - int(cover)) % 2) cover -= 1;
    DrawCover(c, song, x + (cell.high - cover) / 2, y + (cell.high - cover) / 2, cover, look.plane2, look.dim);
    if (cell.words <= 0) return;

    if (state.keys) {
        const wchar_t* signs[kKeys] = {kPrevious, song.playing ? kPause : kPlay, kNext};
        const float side = std::round(cell.high * kKey);
        for (int i = 0; i < kKeys; i++) {
            const Box key{x + cell.keys + float(i) * cell.key + std::floor((cell.key - side) / 2),
                          std::round(middle - side / 2), side, side};
            const bool can = Can(song, i);
            if (can && i == state.overKey)
                c.Fill(key, bloom::Corner(look, side / cell.unit) * cell.unit, bloom::Flat(look.plane2));
            c.Glyph(signs[i], key, std::round(side * kSign), can ? look.text : bloom::Faded(look.text, kCannot));
        }
        return;
    }
    const float wide = cell.wide - cell.words - std::round(kEnd * cell.unit);
    const auto line = [&](const std::wstring& text, float at, float size, int weight, uint32_t ink) {
        Words(c, text, x + cell.words, std::min(TextWidth(text, size, weight), wide), at, size, weight, ink);
    };
    if (song.artist.empty() || song.title.empty()) {
        line(song.title.empty() ? song.artist : song.title, middle, cell.large, kTitleWeight, look.text);
        return;
    }
    const float high = std::round(cell.large * 1.3f), low = std::round(cell.small * 1.25f),
                top = middle - (high + low) / 2;
    line(song.title, top + high / 2, cell.large, kTitleWeight, look.text);
    line(song.artist, top + high + low / 2, cell.small, kArtistWeight, look.dim);
}

}  // namespace own::song_cell
