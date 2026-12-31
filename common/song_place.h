// SPDX-License-Identifier: GPL-3.0-only
// Where a song is: a player tells its place only now and then, so between two tellings it is worked out from the time
// that went by. Plain values and maths, no windows.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>

namespace bloom {

struct SongPlace {
    double begin = 0;   // where the song begins on the player's own time, seconds
    double length = 0;  // 0: it does not say, or has no end
    double at = 0;      // from `begin`, when it was told
    int64_t told = 0;   // that moment, FILETIME (UTC)
    double rate = 1;
    bool playing = false;

    bool Known() const { return length > 0; }

    // Seconds from the song's beginning at `now` (FILETIME, UTC).
    double Now(int64_t now) const {
        double went = playing && told > 0 && now > told ? double(now - told) / 1e7 * rate : 0;
        double place = std::max(0.0, at + went);
        return Known() ? std::min(place, length) : place;
    }

    double Share(int64_t now) const { return Known() ? Now(now) / length : 0; }

    // Whether `other` says what this one says already: the same song's length, and a place it has come to by itself.
    bool Tells(const SongPlace& other, int64_t now) const {
        constexpr double kNear = 1;
        return playing == other.playing && rate == other.rate && std::abs(length - other.length) < kNear &&
               std::abs(Now(now) - other.Now(now)) < kNear;
    }
};

// How often a gauge of `steps` visible steps moves on: not so often that nothing would be seen of it, and at least
// every other second, for a song that is short or was moved.
inline int SongTickMs(double length, int steps) {
    constexpr double kLeast = 1000, kMost = 2000;
    return length > 0 && steps > 0 ? int(std::clamp(length / steps * 1000, kLeast, kMost)) : int(kMost);
}

// 0:07, 12:36, 1:02:36.
inline std::wstring ClockWords(int64_t seconds) {
    seconds = std::max<int64_t>(seconds, 0);
    wchar_t words[32];
    int hours = int(seconds / 3600), minutes = int(seconds / 60 % 60), rest = int(seconds % 60);
    if (hours)
        swprintf(words, 32, L"%d:%02d:%02d", hours, minutes, rest);
    else
        swprintf(words, 32, L"%d:%02d", minutes, rest);
    return words;
}

}  // namespace bloom
