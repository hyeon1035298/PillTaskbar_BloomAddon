// SPDX-License-Identifier: GPL-3.0-only
//
// Draws the usage meters of the own taskbar (own/src/meter.cpp) into memory, without a window, and measures where their
// ink stands. tools/check-meters.sh builds it.
//   meter-check.exe <folder>              the checks; the marks it makes are written there
//   meter-check.exe <folder> <svg>...     the same with these marks, and pictures of all shapes as .bmp files

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "meter.h"
#include "svg.h"

using namespace own;
using bloom::UsageShape;

namespace {

int g_failed = 0;

struct Worst {
    const char* what;
    float limit;
    float most = 0;
    std::string where;
    void Saw(float value, const std::string& at) {
        if (std::abs(value) > most) most = std::abs(value), where = at;
    }
    void Say() const {
        const bool good = most <= limit + 0.02f;
        g_failed += !good;
        printf("%-4s %-62s %.2f px, at most %.2f  %s\n", good ? "ok" : "FAIL", what, most, limit, where.c_str());
    }
};

void Is(const char* what, bool good) {
    g_failed += !good;
    printf("%-4s %s\n", good ? "ok" : "FAIL", what);
}

void WriteText(const std::wstring& path, const std::string& text) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD done;
    if (file == INVALID_HANDLE_VALUE) return;
    WriteFile(file, text.data(), DWORD(text.size()), &done, nullptr);
    CloseHandle(file);
}

// Shapes that sit in their files as real logos do: with room on every side, right to the edge, off the middle, open to
// one side, pointed.
std::vector<std::wstring> OwnMarks(const std::wstring& folder) {
    const std::pair<const wchar_t*, const char*> marks[] = {
        {L"/mark-star.svg", R"(<path fill="#4C7DF0" d="M12 1Q13 11 23 12Q13 13 12 23Q11 13 1 12Q11 11 12 1z"/>)"},
        {L"/mark-ring.svg", R"(<circle cx="12" cy="12" r="9" fill="none" stroke="#888" stroke-width="3"/>)"},
        {L"/mark-off.svg", R"(<path fill="#888" d="M2 3h13v13h-13z"/>)"},
        {L"/mark-open.svg", R"(<path fill="#888" d="M4 4h16v4h-12v8h12v4h-16z"/>)"},
        {L"/mark-tile.svg", R"(<path fill="#888" d="M0 0h24v24h-24z"/>)"},
        {L"/mark-black.svg", R"(<path d="M4 4h16v16h-16z"/>)"},
        {L"/mark-peak.svg", R"(<path fill="#888" d="M12 4L22 20L2 20z"/>)"}};
    std::vector<std::wstring> files;
    for (const auto& [name, shape] : marks) {
        files.push_back(folder + name);
        WriteText(files.back(),
                  std::string(R"(<svg viewBox="0 0 24 24" xmlns="http://www.w3.org/2000/svg">)") + shape + "</svg>");
    }
    return files;
}

Ink InkOf(const App& mark) {
    return own::InkOf(mark.size, mark.size,
                      [&](int x, int y) { return float(mark.pixels[size_t(y) * mark.size + x] >> 24) / 255; });
}

App MarkOf(const std::wstring& file, int size) {
    App mark{.id = file, .pixels = svg::Draw(file, size)};
    mark.size = mark.pixels.empty() ? 0 : size;
    return mark;
}

int MarkSide(UsageShape shape, UINT dpi) {
    return int(std::lround(float(meter::MarkDips(shape)) * float(dpi) / 96));
}

std::string Named(const wchar_t* figure) {
    return figure[0] == L'\u2013' ? "dash" : std::string(figure, figure + wcslen(figure));
}

usage::Meter MeterOf(const wchar_t* figure) {
    usage::Meter m{.letter = L"G", .figure = figure};
    m.number = figure[0] >= L'0' && figure[0] <= L'9';
    const int shown = m.number ? _wtoi(figure) : 0;
    m.share = shown / 100.0;
    m.danger = shown >= 90;
    m.warn = shown >= 80 && !m.danger;
    return m;
}

constexpr UINT kDpis[] = {96, 120, 144, 168, 192, 216, 240};
constexpr UsageShape kShapes[] = {UsageShape::kNumber, UsageShape::kEdge, UsageShape::kLine, UsageShape::kRuler};
constexpr const char* kShapeNames[] = {"ruler", "line", "number", "edge"};
constexpr float kLeast = 20, kPillHigh = 52;  // 24 and 56 minus the two outer margins

void Check(const std::vector<std::wstring>& files) {
    Worst middle{"a mark's ink off the middle of its drawing, in 100ths of it", 1.0f};
    Worst rows{"a number's middle off its mark's, side by side", 0.5f};
    Worst pads{"the room left of the mark against that right of the number", 1.0f};
    Worst column{"a number's middle off the bar's, on a side bar", 0.75f};
    Worst across{"a mark's middle off the bar's, on a side bar", 0.5f};
    Worst room{"ink outside the meter's own room, in DIPs", 1.0f};
    Worst edge{"ink past the inside of a side plate's straight sides", 0};
    Worst besideBar{"a number off the centre of the bar under it", 0.5f};
    Worst besideMark{"a mark's middle off the meter's, beside its line", 0.5f};
    Worst thin{"the thin line off two DIPs on whole pixels", 0};
    Worst level{"the thin line at another height with another value", 0};
    Worst whole{"a level that starts between two pixels", 0};
    Worst same{"numbers of the same bar on different lines", 0};
    Worst fringe{"fractional coverage difference on the last digit row", 0.1f};
    size_t count = 0;
    std::vector<std::wstring> figures{L"?", L"\u2013"};
    for (int n = 0; n <= 100; ++n) figures.push_back(std::to_wstring(n));
    for (const UINT dpi : kDpis) {
        const float scale = float(dpi) / 96;
        std::vector<Ink> usual, large;  // the marks of the thin line are larger
        for (const std::wstring& file : files) {
            const App mark = MarkOf(file, MarkSide(UsageShape::kNumber, dpi)),
                      wide = MarkOf(file, MarkSide(UsageShape::kLine, dpi));
            if (!mark.size || !wide.size) {
                Is("a mark can be drawn", false);
                continue;
            }
            usual.push_back(InkOf(mark));
            large.push_back(InkOf(wide));
            const std::string at = std::to_string(usual.size()) + ". mark, " + std::to_string(dpi) + " dpi";
            // Drawn large: a mark of a few pixels has edges too blurred to measure so finely.
            constexpr int kLarge = 200;
            const Ink drawn = InkOf(MarkOf(file, kLarge));
            middle.Saw((drawn.SeenMidX() - kLarge / 2) * 100 / kLarge, at);
            middle.Saw((drawn.SeenMidY() - kLarge / 2) * 100 / kLarge, at);
        }
        const Ink letter = meter::Figure(L"G", scale * 13).ink;
        usual.push_back(letter);
        large.push_back(letter);
        for (const float high : {kLeast, 28.0f, 40.0f, kPillHigh})
            for (const bool upright : {false, true})
                for (const bloom::Style style : {bloom::Style::kDefault, bloom::Style::kGlass})
                    for (const UsageShape shape : kShapes) {
                        Options options;
                        options.style = style;
                        options.usageShape = shape;
                        const bloom::Look look = LookOf(options);
                        const bloom::Tones tones = bloom::TonesFor(look, options.accent);
                        const meter::View view{options, look, tones, dpi, upright};
                        const bool lined = shape == UsageShape::kLine || shape == UsageShape::kRuler,
                                   thinLine = shape == UsageShape::kLine,
                                   beside = !upright && (thinLine || (lined && high < 24));
                        const std::vector<Ink>& marks = thinLine ? large : usual;
                        const int side = MarkSide(shape, dpi);
                        float line = -1, lastRow = -1, lineTop = -1;
                        for (const auto& figure : figures) {
                            const usage::Meter m = MeterOf(figure.c_str());
                            const float length = meter::Length(view, m) * scale, start = 100.3f * scale;
                            const Box box =
                                upright ? Box{0, start, high * scale, length} : Box{start, 0, length, high * scale};
                            const Ink digits = meter::FigureOf(view, m, box).ink;
                            for (const Ink& mark : marks) {
                                ++count;
                                const meter::Place p = meter::PlaceOf(view, box, side, mark, digits);
                                char text[96];
                                snprintf(text, sizeof(text), "%s%s%s \"%s\" %u dpi, %.0f DIP, mark %d",
                                         kShapeNames[int(shape)], style == bloom::Style::kGlass ? " dew" : "",
                                         upright ? " upright" : "", Named(figure.c_str()).c_str(), dpi, high,
                                         int(&mark - marks.data()) + 1);
                                const float markLeft = float(p.markX) + mark.left.seen,
                                            markMid = float(p.markY) + mark.SeenMidY(),
                                            figureMid = float(p.figureY) + digits.HardMidY();
                                if (upright) {
                                    column.Saw(float(p.figureX) + digits.SeenMidX() - box.w / 2, text);
                                    across.Saw(float(p.markX) + mark.SeenMidX() - box.w / 2, text);
                                    if (shape == UsageShape::kEdge) {
                                        const float l =
                                            std::min(p.figureX + digits.left.hard, p.markX + mark.left.hard);
                                        const float r =
                                            std::max(p.figureX + digits.right.hard, p.markX + mark.right.hard);
                                        edge.Saw(
                                            std::max({0.f, p.level.x + 2 * scale - l, r + 2 * scale - p.level.Right()}),
                                            text);
                                    }
                                } else {
                                    if (beside) {
                                        besideBar.Saw(p.figureX + digits.SeenMidX() - p.level.x - p.level.w / 2, text);
                                        besideMark.Saw(markMid - box.h / 2, text);
                                    } else
                                        rows.Saw(figureMid - markMid, text);
                                    const float right = beside ? p.level.Right() : float(p.figureX) + digits.right.seen;
                                    // Against the line, the strokes or the capsule, where one is as wide as the meter.
                                    const bool wide = p.level.w > 0 && !beside;
                                    const float from = wide ? p.level.x : std::round(box.x),
                                                to = wide ? p.level.Right() : std::round(box.Right());
                                    pads.Saw((markLeft - from) - (to - right), text);
                                }
                                const float low = p.level.Bottom();
                                const float top = std::min(p.markY + mark.top.hard, p.figureY + digits.top.hard),
                                            bottom = std::max(
                                                {p.markY + mark.bottom.hard, p.figureY + digits.bottom.hard, low});
                                room.Saw(std::max(box.y - top, 0.0f) / scale, text);
                                room.Saw(std::max(bottom - box.Bottom(), 0.0f) / scale, text);
                                const float left = std::min(p.markX + mark.left.hard, p.figureX + digits.left.hard),
                                            right = std::max(p.markX + mark.right.hard, p.figureX + digits.right.hard);
                                room.Saw(std::max(box.x - left, 0.0f) / scale, text);
                                room.Saw(std::max(right - box.Right(), 0.0f) / scale, text);
                                whole.Saw(p.level.x - std::round(p.level.x), text);
                                whole.Saw(p.level.y - std::round(p.level.y), text);
                                if (thinLine) {
                                    thin.Saw(p.level.h - std::round(2 * scale), text);
                                    if (lineTop < 0) lineTop = p.level.y;
                                    level.Saw(p.level.y - lineTop, text);
                                }
                                if (!m.number) continue;
                                // TextOut starts at the same origin for a given size. The bottom pixel of a
                                // curved digit can have slightly less coverage without its baseline moving.
                                if (line < 0) line = float(p.figureY), lastRow = digits.bottom.hard;
                                same.Saw(float(p.figureY) - line, text);
                                fringe.Saw(digits.bottom.hard - lastRow, text);
                            }
                        }
                    }
    }
    printf("%zu placements\n", count);
    for (const Worst* w : {&middle, &rows, &pads, &column, &across, &room, &edge, &besideBar, &besideMark, &thin,
                           &level, &whole, &same, &fringe})
        w->Say();
}

// The letters that are placed by their ink are those Canvas::Text draws, pixel by pixel.
void CheckLetters() {
    bool good = true, unit = true;
    for (const UINT dpi : kDpis) {
        const float size = 14 * float(dpi) / 96;
        const Lettering word = Letters(L"85%", size, 600);
        const float wide = TextWidth(L"85%", size, 600);
        Canvas a(300, 100), b(300, 100);
        a.Clear();
        b.Clear();
        a.Text(L"85%", {20, 0, wide + 20, 100}, size, 600, 0xFFFFFFFF);
        b.Shade(word, 20, 20, 0xFFFFFFFF);
        auto ink = [](const Canvas& c) {
            return own::InkOf(c.Width(), c.Height(),
                              [&](int x, int y) { return float(c.Pixels()[size_t(y) * c.Width() + x] >> 24) / 255; });
        };
        const Ink at = ink(a), to = ink(b);
        const int dx = int(std::lround(to.left.hard - at.left.hard)), dy = int(std::lround(to.top.hard - at.top.hard));
        for (int y = 0; y < 60; y++)
            for (int x = 0; x < 200; x++) {
                if (x - dx < 0 || y - dy < 0 || x - dx >= 300 || y - dy >= 100) continue;
                good &= a.Pixels()[size_t(y - dy) * 300 + x - dx] == b.Pixels()[size_t(y) * 300 + x];
            }
        for (UsageShape shape : kShapes) {
            Options options;
            options.usageShape = shape;
            const auto look = LookOf(options);
            const auto tones = bloom::TonesFor(look, options.accent);
            const meter::View view{options, look, tones, dpi, false};
            for (const auto* value : {L"0", L"9", L"53", L"100", L"53%", L"?", L"\u2013"}) {
                const auto m = MeterOf(value);
                const float em = (shape == UsageShape::kNumber ? 14 : 12.5f) * float(dpi) / 96;
                const auto shown = m.number && !m.figure.ends_with(L'%') ? m.figure + L'%' : m.figure;
                const auto reference = meter::Figure(shown, em);
                const Box box{0, 0, meter::Length(view, m) * dpi / 96, kPillHigh * dpi / 96};
                const auto actual = meter::FigureOf(view, m, box);
                unit &= actual.cover == reference.cover && actual.ink.Any();
                Canvas drawn(300, 150);
                drawn.Clear();
                meter::Draw(drawn, view, m, nullptr, box);
                const int side = MarkSide(shape, dpi);
                const auto mark = meter::Figure(m.letter, 13.f * dpi / 96);
                const auto p = meter::PlaceOf(view, box, side, mark.ink, actual.ink);
                for (int y = 0; y < reference.height; ++y)
                    for (int x = 0; x < reference.width; ++x) {
                        if (reference.cover[size_t(y) * reference.width + x] < 128) continue;
                        const int px = p.figureX + x, py = p.figureY + y;
                        unit &= px >= 0 && px < drawn.Width() && py >= 0 && py < drawn.Height() &&
                                (drawn.Pixels()[size_t(py) * drawn.Width() + px] >> 24) > 0;
                    }
            }
        }
    }
    Is("the default letter rasterizer still matches Canvas::Text", good);
    Is("one percent sign on numbers only, including the pixels drawn for the unit", unit);
}

// Nothing used and a number that is not known light nothing of the level, a whole one lights all of it.
void CheckLevels() {
    bool none = true, all = true, part = true, order = true;
    double worst = 0;
    for (const UINT dpi : kDpis)
        for (const bool upright : {false, true})
            for (const float high : {kLeast, kPillHigh})
                for (const bloom::Style style : {bloom::Style::kDefault, bloom::Style::kGlass})
                    for (const UsageShape shape : {UsageShape::kEdge, UsageShape::kLine, UsageShape::kRuler}) {
                        Options options;
                        options.usageShape = shape;
                        options.style = style;
                        bloom::Look look = LookOf(options);
                        bloom::Tones tones = bloom::TonesFor(look, options.accent);
                        // Colours to tell the parts by.
                        look.track = 0xFF0000FF;
                        tones.accent = 0xFFFF0000;
                        look.text = look.quiet = look.danger.word = 0;
                        const meter::View view{options, look, tones, dpi, upright};
                        const float scale = float(dpi) / 96;
                        Canvas c(int(100 * scale), int(70 * scale));
                        auto ratio = [&](const wchar_t* figure) {
                            usage::Meter m = MeterOf(figure);
                            m.letter.clear();
                            m.danger = m.warn = false;
                            const float length = meter::Length(view, m) * scale;
                            const Box box =
                                upright ? Box{0, 10, high * scale, length} : Box{10, 0, length, high * scale};
                            c.Clear();
                            meter::Draw(c, view, m, nullptr, box);
                            unsigned lit = 0, track = 0;
                            for (int i = 0; i < c.Width() * c.Height(); i++) {
                                const uint32_t p = c.Pixels()[i];
                                lit += p >> 16 & 255;
                                track += p & 255;
                            }
                            return lit + track ? double(lit) / (lit + track) : -1.0;
                        };
                        none &= ratio(L"0") == 0 && ratio(L"\u2013") == 0 && ratio(L"?") == 0;
                        all &= ratio(L"100") == 1 && ratio(L"105") == 1;
                        double prev = 0;
                        for (int i : {1, 5, 25, 50, 53, 75, 95, 99}) {
                            const double seen = ratio(std::to_wstring(i).c_str());
                            part &= seen > 0 && seen < 1;
                            order &= seen >= prev;
                            prev = seen;
                            if (shape == UsageShape::kEdge) worst = std::max(worst, std::abs(seen - i * .01));
                        }
                    }
    Is("nothing used lights nothing of the level", none);
    Is("all used lights all of it", all);
    Is("both track and progress visible for partial values on both axes", part);
    Is("the painted share does not run backwards", order);
    printf("largest edge coverage error %.2f percentage points\n", 100 * worst);
    Is("edge coverage within three percentage points", worst < .03);
}

// A value that is no longer fresh is fainter in all its parts, the empty part of its level too.
void CheckOld() {
    bool good = true;
    for (const bool dark : {false, true})
        for (const auto style : {bloom::Style::kDefault, bloom::Style::kGlass})
            for (const UsageShape shape : kShapes)
                for (const auto* value : {L"0", L"53", L"95", L"?", L"\u2013"}) {
                    Options options;
                    options.dark = dark;
                    options.style = style;
                    options.usageShape = shape;
                    const auto look = LookOf(options);
                    const auto tones = bloom::TonesFor(look, options.accent);
                    const meter::View view{options, look, tones, 96, false};
                    auto m = MeterOf(value);
                    Canvas fresh(120, 60), faint(120, 60);
                    fresh.Clear();
                    faint.Clear();
                    const Box box{10, 0, meter::Length(view, m), kPillHigh};
                    meter::Draw(fresh, view, m, nullptr, box);
                    m.old = true;
                    meter::Draw(faint, view, m, nullptr, box);
                    for (int i = 0; i < 120 * 60; i++) {
                        const uint32_t was = fresh.Pixels()[i] >> 24, is = faint.Pixels()[i] >> 24;
                        good &= is <= was && (was < 16 || is < was);
                    }
                }
    Is("an old value is fainter in every part", good);
}

void CheckMarks() {
    bool grey = true, colour = true, fallback = true;
    for (const bool dark : {false, true})
        for (const auto style : {bloom::Style::kDefault, bloom::Style::kGlass})
            for (const UINT dpi : kDpis) {
                Options options;
                options.dark = dark;
                options.style = style;
                options.usageShape = UsageShape::kNumber;
                const auto look = LookOf(options);
                const auto tones = bloom::TonesFor(look, options.accent);
                const meter::View view{options, look, tones, dpi, false};
                const auto m = MeterOf(L"53");
                const int side = MarkSide(options.usageShape, dpi);
                const Box box{10, 0, meter::Length(view, m) * dpi / 96, kPillHigh * dpi / 96};
                Canvas c(200, 140);
                auto draw = [&](const App* mark, bool brand) {
                    c.Clear();
                    options.usageBrand = brand;
                    meter::Draw(c, view, m, mark, box);
                    return std::vector<uint32_t>(c.Pixels(), c.Pixels() + c.Width() * c.Height());
                };
                App mark{.size = side, .pixels = std::vector<uint32_t>(size_t(side) * side)};
                const auto missing = draw(nullptr, true);
                fallback &= draw(&mark, true) == missing;
                for (const auto solid : {0xff000000u, 0xffffffffu, 0xff888888u}) {
                    std::fill(mark.pixels.begin(), mark.pixels.end(), solid);
                    const auto picture = draw(&mark, true);
                    grey &= picture != missing && picture == draw(&mark, false);
                    grey &= std::count(picture.begin(), picture.end(), look.text) >= side * side;
                }
                std::fill_n(mark.pixels.begin(), side, 0xff000000u);
                colour &= draw(&mark, true) != draw(&mark, false);
                std::fill(mark.pixels.begin(), mark.pixels.end(), 0xff4c7df0u);
                const auto picture = draw(&mark, true);
                colour &= std::count(picture.begin(), picture.end(), 0xff4c7df0u) == side * side;
                mark.size = 14;
                mark.pixels.resize(14 * 14, 0xff4c7df0u);
                colour &= draw(&mark, true) == picture;
            }
    Is("single-grey brand marks use theme ink on dark and light", grey);
    Is("coloured and two-tone brands survive, including across monitor scales", colour);
    Is("a transparent image falls back to the same letter as a missing one", fallback);
}

// Each picture has the figures from left to right (or down) and the marks in turn; the last meter has the letter.
void Pictures(const std::wstring& folder, const std::vector<std::wstring>& files) {
    constexpr const wchar_t* kShown[] = {L"0", L"9", L"10", L"53", L"85", L"95", L"100", L"\u2013", L"53"};
    for (const UINT dpi : {96u, 120u, 144u, 192u})
        for (const bool dark : {true, false})
            for (const float high : {kPillHigh, kLeast})
                for (const bool upright : {false, true})
                    for (const bloom::Style style : {bloom::Style::kDefault, bloom::Style::kGlass})
                        for (const bool brand : {true, false})
                            for (const UsageShape shape : kShapes) {
                                Options options;
                                options.accent = *bloom::ResolveAccent(L"sky", L"");
                                options.dark = dark;
                                options.style = style;
                                options.usageShape = shape;
                                options.usageBrand = brand;
                                const bloom::Look look = LookOf(options);
                                const bloom::Tones tones = bloom::TonesFor(look, options.accent);
                                const meter::View view{options, look, tones, dpi, upright};
                                const float scale = float(dpi) / 96;
                                std::vector<Box> boxes;
                                float at = 11 * scale;
                                for (const wchar_t* figure : kShown) {
                                    const float length = meter::Length(view, MeterOf(figure)) * scale;
                                    boxes.push_back(upright ? Box{0, at, high * scale, length}
                                                            : Box{at, 0, length, high * scale});
                                    at += length + meter::Apart(shape) * scale;
                                }
                                const int along = int(at), thick = int(high * scale);
                                Canvas c(upright ? thick : along, upright ? along : thick);
                                c.Clear();
                                c.Fill({0, 0, float(c.Width()), float(c.Height())}, 0, look.solid);
                                for (size_t i = 0; i < boxes.size(); i++) {
                                    const App mark = MarkOf(files[i % files.size()], MarkSide(shape, dpi));
                                    meter::Draw(c, view, MeterOf(kShown[i]), i + 1 == boxes.size() ? nullptr : &mark,
                                                boxes[i]);
                                }
                                GdiFlush();
                                wchar_t name[96];
                                swprintf_s(name, L"/%hs-%u%ls%ls%ls%ls%ls.bmp", kShapeNames[int(shape)], dpi,
                                           upright ? L"-upright" : L"", style == bloom::Style::kGlass ? L"-dew" : L"",
                                           brand ? L"" : L"-mono", dark ? L"" : L"-light",
                                           high == kLeast ? L"-small" : L"");
                                c.Save(folder + name);
                            }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return printf("usage: meter-check <folder> [<svg>...]\n"), 2;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
    const std::vector<std::wstring> own = OwnMarks(argv[1]), given(argv + 2, argv + argc);
    std::vector<std::wstring> all = own;
    all.insert(all.end(), given.begin(), given.end());
    Check(all);
    CheckLetters();
    CheckLevels();
    CheckOld();
    CheckMarks();
    if (!given.empty()) Pictures(argv[1], given);
    printf("%d failed\n", g_failed);
    return g_failed;
}
