// SPDX-License-Identifier: GPL-3.0-only
// How an add-on moves: the lengths and springs Bloom has for its own windows, and whether anything may move at all.
// Plain values and maths, no windows and no drawing; what moves XAML with them is in bloom_xaml.h.
//
//   bloom::SetAnimation(prefs.animation);  // when Bloom's settings were read (bloom_settings.h)
//   if (bloom::Moves()) ...                // before anything slides, grows or turns
//   if (bloom::Fades()) ...                // before anything fades
//
// A value that changed is true at once; only its picture comes after. What a key does never moves, nor what the pointer
// holds. Nothing passes its place.
#pragma once

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string_view>

namespace bloom {

// Bloom's setting for its own animations: as Windows has it, always, only fades, or none.
enum class Animation { kSystem, kOn, kReduced, kOff };

template <class Char>
constexpr Animation AnimationNamed(std::basic_string_view<Char> key) {
    auto is = [&](std::string_view name) {
        if (key.size() != name.size()) return false;
        for (size_t i = 0; i < name.size(); i++)
            if (key[i] != Char(name[i])) return false;
        return true;
    };
    return is("on")        ? Animation::kOn
           : is("reduced") ? Animation::kReduced
           : is("off")     ? Animation::kOff
                           : Animation::kSystem;
}

namespace motion {

// Milliseconds: a window comes, something leaves, a tone or a small part goes back, a window fades away.
inline constexpr int kEnterMs = 220, kExitMs = 150, kQuickMs = 160, kCoverMs = 80;

// DIPs: how far a window comes from, and the change of a length under which it is there at once.
inline constexpr double kStep = 8, kLeast = 2;

// Milliseconds of a control under the pointer: a plate gives and comes back; the plane of the chosen one of several
// travels, and the edge that goes ahead is there sooner; a switch's knob travels, gets longer, and changes its colours.
inline constexpr int kPressMs = 120, kGlideMs = 220, kLeadMs = 160, kTravelMs = 260, kStretchMs = 160, kFillMs = 200;

// What a plate that is held down is scaled to, and how many DIPs longer a held knob is.
inline constexpr double kPressScale = 0.97, kStretch = 5;

// Critically damped springs, by how hard they pull: to a place or a length, for a knob or a chosen cell, after the
// wheel.
inline constexpr double kPlace = 22, kQuick = 32, kWheel = 28;

// A spring counts as at rest when it has pulled this often, `pull` times seconds.
inline constexpr double kRest = 9.9;

// What is left of the way after `pulled`, for a spring that starts from rest: 1 at 0, and nothing at kRest.
inline double Left(double pulled) {
    return pulled >= kRest ? 0 : (1 + pulled) * std::exp(-pulled);
}

// A way from 0 to 1 by its two inner points, as CSS's cubic-bezier has them: x is the time, y how far it has come.
struct Curve {
    float x1, y1, x2, y2;
};

// Plates and planes, a switch's knob, and colours.
inline constexpr Curve kEase{0.25f, 0.9f, 0.3f, 1}, kKnob{0.22f, 1, 0.36f, 1}, kFill{0.25f, 0.1f, 0.25f, 1};

// How far it has come after `part` of its time.
inline double Eased(const Curve& curve, double part) {
    if (!(part > 0)) return 0;
    if (part >= 1) return 1;
    auto at = [](double t, double a, double b) { return 3 * t * (1 - t) * ((1 - t) * a + t * b) + t * t * t; };
    double low = 0, high = 1;
    for (int i = 0; i < 18; i++) {
        double middle = (low + high) / 2;
        (at(middle, curve.x1, curve.x2) < part ? low : high) = middle;
    }
    return at((low + high) / 2, curve.y1, curve.y2);
}

// Where a plane or a knob lies along the line it moves on, in DIPs.
struct Extent {
    double left = 0, width = 0;
    bool operator==(const Extent&) const = default;
};

// `ms` after a chosen one's plane left `from` for `to`: each edge goes by itself, the one ahead in kLeadMs.
inline Extent Slid(const Extent& from, const Extent& to, double ms) {
    const double trail = Eased(kEase, ms / kGlideMs), lead = Eased(kEase, ms / kLeadMs);
    const bool right = to.left >= from.left;
    const double was = from.left + from.width, is = to.left + to.width;
    const double left = from.left + (to.left - from.left) * (right ? trail : lead);
    return {left, std::max(0.0, was + (is - was) * (right ? lead : trail) - left)};
}

// The same for a switch's knob, whose length is there before its place.
inline Extent Turned(const Extent& from, const Extent& to, double ms) {
    return {from.left + (to.left - from.left) * Eased(kKnob, ms / kTravelMs),
            from.width + (to.width - from.width) * Eased(kKnob, ms / kStretchMs)};
}

inline std::atomic<Animation> g_animation{Animation::kSystem};

inline bool Allowed(bool fade) {
    SYSTEM_POWER_STATUS power{};
    if (GetSystemPowerStatus(&power) && power.SystemStatusFlag == 1) return false;  // Windows is saving energy
    switch (g_animation.load(std::memory_order_relaxed)) {
        case Animation::kOn:
            return true;
        case Animation::kReduced:
            return fade;
        case Animation::kOff:
            return false;
        default:
            break;
    }
    BOOL shown = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &shown, 0);
    return shown != FALSE;
}

}  // namespace motion

// Any thread. An add-on that never sets it follows Windows' own setting.
inline void SetAnimation(Animation animation) {
    motion::g_animation = animation;
}

// Whether things may slide, grow and turn now, and whether they may fade.
inline bool Moves() {
    return motion::Allowed(false);
}
inline bool Fades() {
    return motion::Allowed(true);
}

}  // namespace bloom
