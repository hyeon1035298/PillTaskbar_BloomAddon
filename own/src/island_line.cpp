// SPDX-License-Identifier: GPL-3.0-only
#include "island_line.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "meter.h"
#include "pill.h"
#include "song_cell.h"
#include "words.h"

namespace own {

namespace {

constexpr uint32_t kBlack = 0xFF000000, kWhite = 0xFFFFFFFF, kInk = 0xFF11181C;
constexpr float kSeat = 0.25f, kSign = 0.72f;

// Along the top or the bottom. Parts of the island's height, then DIPs.
constexpr float kText = 0.43f, kCover = 0.7f, kLoad = 0.6f;
constexpr float kGap = 10, kUsageLead = 8, kMeterGap = 4, kCoverGap = 6;
constexpr int kTextWeight = 400;
constexpr int kMeterWeight = 600;

// A missing family must keep the normal faces, not GDI's arbitrary substitute.
const wchar_t* InstalledFace(const std::wstring& name) {
    if (name.empty() || name.size() >= LF_FACESIZE || name.front() == L'@' || !_wcsicmp(name.c_str(), TextFace()))
        return nullptr;
    LOGFONTW font{};
    font.lfCharSet = DEFAULT_CHARSET;
    std::copy(name.begin(), name.end(), font.lfFaceName);
    bool found = false;
    HDC dc = CreateCompatibleDC(nullptr);
    if (dc) {
        const auto match = [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM result) {
            *reinterpret_cast<bool*>(result) = true;
            return 0;
        };
        EnumFontFamiliesExW(dc, &font, match, LPARAM(&found), 0);
        DeleteDC(dc);
    }
    return found ? name.c_str() : nullptr;
}

// At a side, the same.
constexpr float kSideCover = 24.0f / 35, kSideNumber = 12.0f / 35, kClockLine = 17.0f / 15, kNumberLine = 14.0f / 12;
constexpr float kSideGap = 9, kLogoGap = 2, kSideInset = 2, kSideLetter = 0.85f;

// The memory add-on's icons in their box: a module on six feet with a notch between them, and a processor with pins on
// all four sides.
constexpr float kLoadWide = 25, kLoadHigh = 18, kLoadLine = 1.3f, kPin = 1.7f;
constexpr float kFigure = 10, kLongFigure = 7.8f;
constexpr double kLoadFill = 0.28;
constexpr int kFigureWeight = 700, kWarn = 80, kDanger = 90;

}  // namespace

// ---- the memory and the processor

struct IslandLine::Outline {
    Box body;
    float radius;
    std::vector<Box> pins;
};

const IslandLine::Outline& IslandLine::Memory() {
    static const Outline outline = [] {
        Outline o{{1.15f, 0.95f, kLoadWide - 2.3f, 13.3f}, 3.6f, {}};
        const float top = o.body.Bottom() - kLoadLine / 2;
        for (float x : {-7.0f, -4.4f, -1.8f, 1.8f, 4.4f, 7.0f})
            o.pins.push_back({kLoadWide / 2 + x - kPin / 2, top, kPin, 2.9f + kLoadLine / 2});
        return o;
    }();
    return outline;
}

// As tall as the module, so that the numbers of the two stand at one height.
const IslandLine::Outline& IslandLine::Processor() {
    static const Outline outline = [] {
        const Outline& memory = Memory();
        constexpr float kReach = 1.8f;  // of the pins at its sides
        const Box& m = memory.body;
        Outline o{{m.x + kReach, m.y, m.w - 2 * kReach, m.h}, 3.2f, {}};
        const float cx = o.body.x + o.body.w / 2, cy = o.body.y + o.body.h / 2;
        for (float y : {-2.8f, 2.8f}) {
            o.pins.push_back({o.body.x - kReach, cy + y - kPin / 2, kReach + kLoadLine / 2, kPin});
            o.pins.push_back({o.body.Right() - kLoadLine / 2, cy + y - kPin / 2, kReach + kLoadLine / 2, kPin});
        }
        for (float x : {-5.4f, 0.0f, 5.4f})
            o.pins.push_back({cx + x - kPin / 2, memory.pins[0].y, kPin, memory.pins[0].h});
        return o;
    }();
    return outline;
}

// `percent` -1: not known yet. `one`: pixels in a unit of the outline's box.
void IslandLine::DrawLoad(Canvas& c, const Outline& o, int percent, float x, float y, float one) const {
    x = std::round(x);
    y = std::round(y);
    const bloom::BarInk inks = bloom::BarInkOf(look_);
    const uint32_t ink = percent >= kDanger ? inks.danger : percent >= kWarn ? inks.warn : ink_;
    const auto placed = [&](const Box& b) { return Box{x + b.x * one, y + b.y * one, b.w * one, b.h * one}; };
    const Box body = placed(o.body);
    const bool solid = loadStyle_ == load::Style::kSolid;
    if (solid) {
        c.Fill(body, o.radius * one, bloom::Flat(ink));
    } else if (loadStyle_ == load::Style::kFill && percent > 0) {
        // Filled as far as the percent go: the whole shape on paper of its own, cut off there.
        const int side = int(std::ceil(kLoadWide * one)) + 1;
        const int until = int(std::lround(body.x - x + body.w * float(percent) / 100));
        Canvas whole(side, side);
        whole.Clear();
        whole.Fill({body.x - x, body.y - y, body.w, body.h}, o.radius * one, bloom::Flat(bloom::Faded(ink, kLoadFill)));
        std::vector<uint32_t> pixels(whole.Pixels(), whole.Pixels() + size_t(side) * side);
        for (int row = 0; row < side; row++)
            for (int col = until; col < side; col++) pixels[size_t(row) * side + col] = 0;
        c.Picture(pixels, side, int(x), int(y));
    }
    for (const Box& pin : o.pins) c.Fill(placed(pin), 0, bloom::Flat(ink));
    c.Ring(body, o.radius * one, kLoadLine * one, ink);
    if (percent < 0) return;
    const std::wstring number = std::to_wstring(percent);
    const float size = (percent >= 100 ? kLongFigure : kFigure) * one;
    const float room = body.w - kLoadLine * 2 * one;
    const float wide = TextWidth(number, size, kFigureWeight, face_);
    const auto word = Letters(number, size, kFigureWeight, face_, wide > room ? room / wide : 1);
    c.Shade(word, int(std::lround(body.x + body.w / 2 - word.ink.SeenMidX())),
            int(std::lround(body.y + body.h / 2 - word.ink.HardMidY())), solid ? bloom::OnAccent(look_, ink) : ink);
}

void IslandLine::AddLoad(const wchar_t* id, const Outline& outline, int percent) {
    float one = std::round(high_ * kLoad) / kLoadHigh;
    if (side_) one = std::min(one, (high_ - 2 * Scale(kSideInset)) / kLoadWide);
    // A corner rounds the whole row up once, not each module separately.
    const float wide = corner_ ? kLoadWide * one : std::round(kLoadWide * one), tall = std::round(kLoadHigh * one);
    Add(id, side_ ? tall : wide, [=, this, &outline](Canvas& c, float at) {
        DrawLoad(c, outline, percent, side_ ? (high_ - wide) / 2 : at, side_ ? at : (high_ - tall) / 2, one);
    });
}

// ---- the rest

void IslandLine::AddClock() {
    if (!side_) {
        const float wide = clock_face::Width(shown_.clock, shown_.clockRoom, size_, face_);
        Add(L"clock", wide, [this](Canvas& c, float x) {
            const float space = pieces_.front().length, width = TextWidth(shown_.clock, size_, kTextWeight, face_);
            if (width <= space) return Words(c, shown_.clock, x, space, high_ / 2, size_, kTextWeight, ink_, face_);
            // A fixed-width island or a proportional custom face must not lose the final digits.
            const auto ink = Letters(shown_.clock, size_, kTextWeight, face_, space / width);
            c.Shade(ink, int(std::lround(x + space / 2 - ink.ink.SeenMidX())),
                    int(std::lround(high_ / 2 - ink.ink.HardMidY())), ink_);
        });
        return;
    }
    const auto lines = clock_face::Lines(shown_.clock);
    const float pitch = std::round(size_ * kClockLine);
    const auto rows = std::max({lines.size(), clock_face::Lines(shown_.clockRoom.morning).size(),
                                clock_face::Lines(shown_.clockRoom.evening).size()});
    Add(L"clock", pitch * float(rows), [=, this](Canvas& c, float y) {
        y += pitch * float(rows - lines.size()) / 2;
        const bool dimSeconds = shown_.clockRoom.seconds && lines.size() == 3 &&
                                std::ranges::all_of(lines.back(), [](wchar_t ch) { return iswdigit(ch) != 0; });
        for (size_t i = 0; i < lines.size(); ++i) {
            const auto colour = dimSeconds && i == 2 ? bloom::Faded(ink_, kSign) : ink_;
            Upright(c, lines[i], y + pitch / 2, size_, colour);
            y += pitch;
        }
    });
}

void IslandLine::AddSong() {
    const media::Song& song = shown_.song;
    if (!song.there) return;
    const float cover = std::round(high_ * (side_ ? kSideCover : kCover)), across = (high_ - cover) / 2;
    const uint32_t seat = bloom::Faded(ink_, kSeat), sign = bloom::Faded(ink_, kSign);
    if (side_) {
        Add(L"media", cover,
            [=, &song](Canvas& c, float y) { song_cell::DrawCover(c, song, across, y, cover, seat, sign); });
        return;
    }
    const std::wstring& title = song.title.empty() ? song.artist : song.title;
    const float before = cover + Scale(kCoverGap),
                wide = std::min(TextWidth(title, size_, kTextWeight, face_), Scale(float(options_.mediaWidth)));
    song_ = pieces_.size();
    cover_ = cover;
    Add(L"media", wide > 0 ? before + wide : cover, [=, this, &song, &title](Canvas& c, float x) {
        song_cell::DrawCover(c, song, x, across, cover, seat, sign);
        if (const float left = pieces_[song_].length - before; left > 0)
            Words(c, title, x + before, left, high_ / 2, size_, kTextWeight, ink_, face_);
    });
}

void IslandLine::AddUsage() {
    float lead = Scale(kUsageLead);
    const auto width = [this](const std::wstring& text, float size) {
        return face_ ? TextWidth(text, size, kMeterWeight, face_) : meter::FigureWidth(text, size);
    };
    // Placed by its ink, as on the bar: in the middle of its room and of the island.
    const auto figure = [this](Canvas& c, const std::wstring& text, float x, float wide, float middle, float size,
                               uint32_t colour) {
        const Lettering word = face_ ? Letters(text, size, kMeterWeight, face_) : meter::Figure(text, size);
        c.Shade(word, int(std::lround(x + wide / 2 - word.ink.SeenMidX())),
                int(std::lround(middle - word.ink.HardMidY())), colour);
    };
    for (const usage::Meter& m : shown_.meters) {
        const auto found = shown_.marks.find(m.icon);
        const App* mark =
            found != shown_.marks.end() && meter::MarkInk(&found->second).Any() ? &found->second : nullptr;
        const uint32_t level = m.number && (m.danger || m.warn)
                                   ? bloom::Readable((m.danger ? look_.danger : look_.warn).word, look_)
                                   : ink_;
        const uint32_t colour = m.old ? bloom::Faded(level, meter::kOldShown) : level;
        const float logo = mark                            ? float(mark->size)
                           : !side_ && m.letter.size() > 1 ? width(m.letter, size_)
                                                           : std::round(size_);
        const auto sign = [=, this, &m](Canvas& c, float x, float y) {
            const int left = int(std::lround(x)), top = int(std::lround(y));
            if (!mark)
                figure(c, m.letter, x, logo, y + logo / 2, side_ ? logo * kSideLetter : size_, colour);
            else
                meter::DrawMark(c, *mark, left, top, options_.usageBrand, m.old, ink_, colour);
        };
        if (side_) {
            float size = std::round(high_ * kSideNumber);
            const float pitch = std::round(size * kNumberLine), under = logo + Scale(kLogoGap),
                        most = high_ - 2 * Scale(kSideInset);
            if (const float wide = width(m.figure, size); wide > most) size *= most / wide;
            Add(L"usage", under + pitch, [=, this, &m](Canvas& c, float y) {
                sign(c, (high_ - logo) / 2, y);
                figure(c, m.figure, 0, high_, y + under + pitch / 2, size, colour);
            });
            continue;
        }
        const std::wstring number = meter::Shown(m);
        const float gap = Scale(kMeterGap), wide = width(number, size_);
        const float tag =
            m.tag.empty() ? 0
                          : std::min(std::round(size_ * meter::kTagMaxEm), TextWidth(m.tag, size_, kTextWeight, face_));
        const float before = logo + gap + (tag > 0 ? tag + gap : 0);
        Add(
            L"usage", before + wide,
            [=, this, &m](Canvas& c, float x) {
                sign(c, x, (high_ - logo) / 2);
                if (tag > 0)
                    Words(c, m.tag, x + logo + gap, tag, high_ / 2, size_, kTextWeight,
                          m.old ? bloom::Faded(ink_, meter::kOldShown) : ink_, face_);
                figure(c, number, x + before, wide, high_ / 2, size_, colour);
            },
            std::exchange(lead, 0.0f));
    }
}

// ---- the line

IslandLine::IslandLine(const Options& options,
                       const Shown& shown,
                       Slot slot,
                       bool side,
                       float high,
                       float room,
                       UINT dpi,
                       const load::Figures* snapshot)
    : options_(options),
      shown_(shown),
      look_(bloom::LookFor(options.style, !options.islandWhite)),
      face_(InstalledFace(options.islandFont)),
      side_(side),
      corner_(slot != Slot::kMiddle),
      high_(high),
      unit_(float(dpi) / 96),
      size_(high * kText * float(options.islandText) / 100),
      gap_(Scale(side ? kSideGap : kGap)),
      ink_(options.islandWhite ? kInk : kWhite) {
    const Options& o = options;
    const bool clock = o.islandClock && o.islandClockAt == slot && !shown.clock.empty();
    if (clock) AddClock();
    if (o.media && o.islandMedia && o.islandMediaAt == slot) AddSong();
    if (o.islandUsage && o.islandUsageAt == slot) AddUsage();
    const bool memory = o.islandMemory && o.islandMemoryAt == slot, cpu = o.islandCpu && o.islandCpuAt == slot;
    if (memory || cpu) {
        const load::Figures figures = snapshot ? *snapshot : load::Read();
        loadStyle_ = figures.style;
        if (memory) AddLoad(L"memory", Memory(), figures.memory);
        if (cpu) AddLoad(L"cpu", Processor(), figures.cpu);
    }
    const float over = Length() - room;
    if (over <= 0 || side) return;
    if (song_ != kNoSong) {
        // A title with room for less than a letter goes.
        float& length = pieces_[song_].length;
        length = length - cover_ - Scale(kCoverGap) - over >= size_ ? length - over : cover_;
    }
    if (clock && Length() > room) {
        float& length = pieces_.front().length;
        length = std::max(1.f, length - (Length() - room));
    }
}

float IslandLine::Scale(float dips) const {
    return std::round(dips * unit_);
}

void IslandLine::Add(const wchar_t* id, float length, std::function<void(Canvas&, float)> draw, float lead) {
    pieces_.push_back({id, pieces_.empty() ? 0 : gap_ + lead, length, std::move(draw)});
}

// In the middle between the island's two long sides, smaller where it would not fit.
void IslandLine::Upright(Canvas& c, const std::wstring& text, float middle, float size, uint32_t colour) const {
    const float most = high_ - 2 * Scale(kSideInset);
    float wide = TextWidth(text, size, kTextWeight, face_);
    if (wide > most) {
        size *= most / wide;
        wide = std::min(TextWidth(text, size, kTextWeight, face_), most);
    }
    Words(c, text, (high_ - wide) / 2, wide, middle, size, kTextWeight, colour, face_);
}

float IslandLine::Length() const {
    float all = 0;
    for (const Piece& p : pieces_) all += p.before + p.length;
    return all;
}

void IslandLine::Draw(Canvas& c, float at, std::vector<edit::Section>& sections) const {
    for (const Piece& p : pieces_) {
        sections.push_back({p.id, at + p.before, at + p.before + p.length});
        p.draw(c, at + p.before);
        at += p.before + p.length;
    }
}

uint32_t IslandLine::Fill(const Options& options) {
    return options.islandWhite ? kWhite : kBlack;
}

bool IslandLine::Has(const Options& o, Slot slot) {
    return (o.islandClock && o.islandClockAt == slot) || (o.media && o.islandMedia && o.islandMediaAt == slot) ||
           (o.islandUsage && o.islandUsageAt == slot) || (o.islandMemory && o.islandMemoryAt == slot) ||
           (o.islandCpu && o.islandCpuAt == slot);
}

bool IslandLine::HasLoad(const Options& o) {
    return o.islandMemory || o.islandCpu;
}

}  // namespace own
