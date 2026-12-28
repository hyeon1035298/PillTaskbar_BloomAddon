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

// DIPs: how far a window comes from, how much smaller all round a plate is while it is pressed, and the change of a
// length under which it is there at once.
inline constexpr double kStep = 8, kGive = 1, kLeast = 2;

// Critically damped springs, by how hard they pull: to a place or a length, for a knob or a chosen cell, after the
// wheel.
inline constexpr double kPlace = 22, kQuick = 32, kWheel = 28;

// A spring counts as at rest when it has pulled this often, `pull` times seconds.
inline constexpr double kRest = 9.9;

// What is left of the way after `pulled`, for a spring that starts from rest: 1 at 0, and nothing at kRest.
inline double Left(double pulled) {
    return pulled >= kRest ? 0 : (1 + pulled) * std::exp(-pulled);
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
