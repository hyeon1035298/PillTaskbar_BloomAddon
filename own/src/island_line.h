// SPDX-License-Identifier: GPL-3.0-only
// What stands on one island, one thing after another along its edge: the clock, the song, the usage, the memory and the
// processor. At a side edge they stand upright, each under the one before.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "canvas.h"
#include "edit_layout.h"
#include "load.h"
#include "options.h"

namespace own {

struct Shown;

class IslandLine {
public:
    // For an island `high` pixels from its edge, with `room` pixels along it: a song's title that is too long for that
    // gives way. `options` and `shown` have to stay for as long as this does.
    IslandLine(const Options& options,
               const Shown& shown,
               Slot slot,
               bool side,
               float high,
               float room,
               UINT dpi,
               const load::Figures* snapshot = nullptr);
    IslandLine(const IslandLine&) = delete;

    float Length() const;
    void Draw(Canvas& c, float at, std::vector<edit::Section>& sections) const;

    static uint32_t Fill(const Options& options);
    // Whether the settings put anything on the island at `slot`, and whether the memory or the processor is on any.
    static bool Has(const Options& options, Slot slot);
    static bool HasLoad(const Options& options);

private:
    struct Piece {
        const wchar_t* id;
        float before, length;
        std::function<void(Canvas&, float at)> draw;
    };
    struct Outline;

    static const Outline& Memory();
    static const Outline& Processor();
    void AddClock();
    void AddSong();
    void AddUsage();
    void AddLoad(const wchar_t* id, const Outline& outline, int percent);
    void Add(const wchar_t* id, float length, std::function<void(Canvas&, float)> draw, float lead = 0);
    void DrawLoad(Canvas& c, const Outline& outline, int percent, float x, float y, float one) const;
    void Upright(Canvas& c, const std::wstring& text, float middle, float size, uint32_t colour) const;
    float Scale(float dips) const;

    const Options& options_;
    const Shown& shown_;
    const bloom::Look& look_;
    const wchar_t* face_;  // null keeps each item's own font and metrics
    bool side_, corner_;
    float high_, unit_;  // pixels, and those in a DIP
    float size_;         // of the text along the top or the bottom, and of a side's clock
    float gap_;
    uint32_t ink_;
    load::Style loadStyle_ = load::Style::kFill;
    std::vector<Piece> pieces_;
    static constexpr size_t kNoSong = size_t(-1);
    size_t song_ = kNoSong;  // the piece whose title may give way
    float cover_ = 0;        // what is left of it then
};

}  // namespace own
