// SPDX-License-Identifier: GPL-3.0-only
// Takes a fixture usage export with the real monochrome provider SVGs, optionally a colour PNG or ICO.
// Run on the drill desktop. The reader must only fetch the named pictures, never ask the shell for pins.
#include "../src/island_body.h"
#include "../src/island_line.h"
#include "../src/load.h"
#include "../src/meter.h"
#include "../src/pill.h"
#include "../src/windows_bar.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <future>

HWND own::windows_bar::Main() {
    std::abort();
}
bool own::pins::ValidId(const std::wstring&) {
    std::abort();
}
bool own::pins::Program(const std::wstring&) {
    std::abort();
}
own::load::Figures own::load::Read() {
    std::abort();
}
void own::song_cell::DrawCover(Canvas&, const media::Song&, float, float, float, uint32_t, uint32_t) {
    std::abort();
}

namespace {

using namespace own;
using Pixels = std::vector<uint32_t>;

std::vector<App> ReadMarks(const std::vector<std::wstring>& files, int side) {
    auto reply = std::make_shared<std::promise<std::vector<App>>>();
    auto result = reply->get_future();
    fetch::Start(side, L"", files, [reply](std::vector<App> marks, fetch::Source source) {
        if (source != fetch::Source::kDetails) marks.clear();
        reply->set_value(std::move(marks));
    });
    return result.get();
}

bool Check(const usage::Meter& reading, const App& mark, UINT dpi, bool white, bool old) {
    Options options;
    options.dark = !white;
    options.islandWhite = white;
    options.islandClock = false;
    options.usageShape = bloom::UsageShape::kNumber;
    Shown shown;
    auto& m = shown.meters.emplace_back(reading);
    m.old = old;
    const auto look = LookOf(options);
    const auto tones = bloom::TonesFor(look, options.accent);
    const meter::View view{options, look, tones, dpi, false};
    auto bar = [&](const App* picture, bool brand) {
        options.usageBrand = brand;
        Canvas c(140, 60);
        c.Clear();
        meter::Draw(c, view, m, picture, {0, 0, meter::Length(view, m) * dpi / 96, float(c.Height())});
        return Pixels(c.Pixels(), c.Pixels() + c.Width() * c.Height());
    };
    auto island = [&](bool brand) {
        options.usageBrand = brand;
        std::unique_ptr<Canvas> c;
        std::vector<edit::Section> sections;
        DrawIsland(c, options, shown, Slot::kMiddle, Edge::kTop, 500, dpi, sections);
        if (!c || sections.size() != 1) return Pixels{};
        const int x = int(sections[0].from), y = (c->Height() - mark.size + 1) / 2;
        Pixels logo;
        for (int row = 0; row < mark.size; ++row) {
            const auto* start = c->Pixels() + (y + row) * c->Width() + x;
            logo.insert(logo.end(), start, start + mark.size);
        }
        return logo;
    };
    const Pixels pending = island(true);
    auto& picture = shown.marks[m.icon] = mark;
    const Pixels complete = island(true);
    const auto onPaper = [&](uint32_t p) { return p != IslandLine::Fill(options); };
    const auto visible = std::count_if(complete.begin(), complete.end(), onPaper);
    const bool grey = fetch::MarkOf(m.icon) == fetch::Mark::kSvg;
    const auto brand = bar(&mark, true);
    const bool barOk = brand != bar(nullptr, true) && (brand == bar(&mark, false)) == grey;
    const bool islandOk = visible && complete != pending && (complete == island(false)) == grey;
    std::fill(picture.pixels.begin(), picture.pixels.end(), 0);
    const bool fallback = std::any_of(pending.begin(), pending.end(), onPaper) && island(true) == pending;
    std::printf("dpi=%u white=%d old=%d visible=%td bar=%d island=%d fallback=%d\n", dpi, white, old, visible, barOk,
                islandOk, fallback);
    return barOk && islandOk && fallback;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc >= 5 && std::wstring_view(argv[1]) == L"--fetch")
        return own::fetch::Run(_wtoi(argv[2]), argv[3], {argv + 4, argv + argc});
    if (argc != 2) return 2;
    const auto meters = own::usage::Read(argv[1], false, {});
    std::vector<std::wstring> files;
    for (const auto& m : meters) {
        if (m.icon.empty() || !m.number || m.warn || m.danger) return 2;
        files.push_back(m.icon);
    }
    if (files.empty()) return 2;
    bool ok = true;
    for (const UINT dpi : {96u, 120u}) {
        const int side = MulDiv(14, dpi, 96);
        const auto marks = ReadMarks(files, side);
        if (marks.size() != files.size()) return 3;
        for (size_t i = 0; i < marks.size(); ++i) {
            if (marks[i].id != files[i] || marks[i].size != side) return 4;
            for (bool white : {false, true})
                for (bool old : {false, true}) ok &= Check(meters[i], marks[i], dpi, white, old);
        }
    }
    return ok ? 0 : 1;
}
