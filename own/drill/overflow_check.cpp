// SPDX-License-Identifier: GPL-3.0-only
// Compile with -std=c++23 -fsyntax-only. No Windows headers, window, or test process required.
#include "../src/overflow.h"

#include <array>

namespace {
using own::overflow::Pages;
using own::overflow::Space;
using own::overflow::Span;

constexpr bool MixedRow(int edge, int dpi) {
    auto px = [=](int dips) { return (dips * dpi + 48) / 96; };
    const auto space = Space(edge, px(2));
    if (space.room <= 0 || space.room + 2 * space.inset > edge) return false;

    // Start, pinned and running apps, eight meters, unequal widgets and ordinary icons, signs and clock.
    constexpr int apps = 63, meters = 8, icons = 51, signs = 4;
    constexpr int count = 1 + apps + meters + icons + signs + 1;
    std::array<Span, count> slots{};
    Pages pages;
    pages.Reset(count, space.room, px(34));
    int n = 0;
    auto add = [&](int width, int gap = 0) {
        slots[n] = pages.Add(n, px(width), px(gap));
        ++n;
    };
    add(47);
    for (int i = 0; i < apps; ++i) add(46);
    for (int i = 0; i < meters; ++i) add(58, i ? 14 : 100);
    for (int i = 0; i < icons; ++i) add(i == 0 ? 41 : i == 1 ? 34 : i == 2 ? 39 : 32, i ? 0 : 100);
    for (int i = 0; i < signs; ++i) add(32);
    add(88);
    if (n != count || !pages.Last()) return false;
    if (pages.TurnAt(-1) || pages.TurnAt(space.room)) return false;
    if (edge >= 3 && (pages.TurnAt(0) != -1 || pages.TurnAt(space.room - 1) != 1)) return false;
    n = 0;
    for (int page = 0; page <= pages.Last(); ++page) {
        if (pages.First(page) != n || pages.End(page) <= n) return false;
        int last = pages.Button();
        if (pages.VisibleIndex(page, n - 1) != -1 || pages.VisibleIndex(page, pages.End(page)) != -1) return false;
        if (pages.HasButtons() && (pages.Slot(page, 0) != -1 || pages.Slot(page, pages.End(page) - n + 1) != -1))
            return false;
        for (; n < pages.End(page); ++n) {
            const auto [at, length] = slots[n];
            if (pages.PageOf(n) != page || at < last || length < 1) return false;
            if (pages.VisibleIndex(page, n) != n - pages.First(page) + (pages.Button() ? 1 : 0)) return false;
            if (pages.Slot(page, pages.VisibleIndex(page, n)) != n) return false;
            last = at + length;
            if (last > space.room - pages.Button() || pages.TurnAt(at) || pages.TurnAt(last - 1)) return false;
        }
    }
    return n == count;
}

constexpr bool Boundaries() {
    Pages pages;
    pages.Reset(8, 217, 34);
    const auto a = pages.Add(0, 46, 11);
    const auto b = pages.Add(1, 41, 14);
    const auto c = pages.Add(2, 42, 6);  // exact fit, right up to the turn button
    if (a.at != 34 || b.at != 94 || c.at + c.length != 183 || pages.Last()) return false;
    const auto song = pages.Add(3, 149, 4);  // cover and three keys share one indivisible cell
    if (song.at != 34 || pages.End(0) != 3 || pages.PageOf(6) != 1) return false;
    const auto clock = pages.Add(7, 50, 4);
    if (clock.at != 34 || pages.First(2) != 7 || pages.End(2) != 8) return false;
    if (pages.TurnAt(33) != -1 || pages.TurnAt(34) || pages.TurnAt(182) || pages.TurnAt(183) != 1) return false;

    // Growing back to a natural fit bypasses Add, including when the last page held keyboard focus.
    pages.Reset(8, 500, 34);
    if (pages.Last() || pages.PageOf(7) || pages.VisibleIndex(0, 7) != 7 || pages.TurnAt(0)) return false;
    pages.Reset(1, 43, 34);
    const auto single = pages.Add(0, 256, 100);
    if (single.length != 43 || single.at != 0 || pages.Last()) return false;
    pages.Reset(0, 20, 34);
    return !pages.Last() && !pages.End(0) && pages.VisibleIndex(0, 0) == -1;
}

static_assert(Boundaries());
static_assert(MixedRow(1080, 120));
static_assert(MixedRow(768, 144));
static_assert(MixedRow(720, 192));
static_assert(MixedRow(320, 96));
static_assert(MixedRow(127, 288));
static_assert(MixedRow(19, 120));
static_assert(MixedRow(3, 192));
static_assert(MixedRow(1, 96));
}  // namespace
