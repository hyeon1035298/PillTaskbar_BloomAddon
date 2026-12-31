// SPDX-License-Identifier: GPL-3.0-only
// The song as it stands on the pill: its cover in a ring that says how far it is, and its title over its artist; the
// three keys stand in the words' place while the pointer or the keyboard is there. The measures are the add-on's.
#pragma once

#include "canvas.h"
#include "media.h"
#include "options.h"

namespace own::song_cell {

inline constexpr int kKeys = 3;
// From the left, as they stand.
inline constexpr media::Command kCommands[kKeys] = {media::Command::kPrevious, media::Command::kToggle,
                                                    media::Command::kNext};
bool Can(const media::Song& song, int key);

// In pixels, along the bar.
struct Cell {
    float high = 0, wide = 0;  // of its plate
    float dial = 0;            // the ring's outer width
    float words = 0;           // where they begin, 0: the cover stands alone
    float keys = 0, key = 0;   // where the first key begins, and how far one is from the next
    float large = 0, small = 0;
    float unit = 1;  // pixels in a DIP
};

// `alone`: at a side edge, or where there is no room for more.
Cell Measure(const media::Song& song, const Options& options, float unit, bool alone);

struct State {
    bool over = false;  // the pointer is on it
    bool keys = false;  // they stand in place of the words
    int overKey = -1;
};
// With the cell's plate at `x`, `y`.
void Draw(Canvas& c,
          float x,
          float y,
          const Cell& cell,
          const media::Song& song,
          const State& state,
          const bloom::Look& look,
          bloom::UsageShape gauge);

// How long until the ring has moved on by what can be seen; 0: it stands still.
UINT NextMs(const Cell& cell, const media::Song& song);

// The cover in a circle, half as strong while the song rests. Without one a note in `sign` on `seat`.
void DrawCover(Canvas& c, const media::Song& song, float x, float y, float side, uint32_t seat, uint32_t sign);

}  // namespace own::song_cell
