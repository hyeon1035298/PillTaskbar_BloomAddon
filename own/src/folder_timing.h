// SPDX-License-Identifier: GPL-3.0-only
// Where a folder's opening time goes, for the bar's log. The page takes the stamps and publishes them as numbers on
// its own strip, so nothing waits for an answer and a program that knows none of these properties ignores them.
#pragma once

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace own::folder_timing {

// The performance counter is one clock for the whole system, so the bar can compare its own reading with the page's.
inline LONGLONG Now() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

inline double Ms(LONGLONG from, LONGLONG to) {
    static const LONGLONG second = [] {
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        return frequency.QuadPart;
    }();
    return double(to - from) * 1000 / double(second);
}

enum Value {
    // Stamps, in the order they are taken.
    kReceived,  // the request was read
    kTried,     // the first attempt to show, once XAML had laid the button out
    kMembers,   // the folder's windows are known
    kModel,     // its names, pictures and running marks are read
    kShown,     // the flyout was asked to show
    kOpened,    // the flyout said it opened
    kStamps,
    // Counts.
    kItems = kStamps,
    kWindows,  // windows looked at to find the folder's own
    kTries,
    kAhead,     // items that were read before the press
    kAheadCpu,  // processor time of all that reading, in ms
    kMissed,    // the checks that failed on the way, as Miss flags
    kValues
};

enum Miss : unsigned { kLayout = 1, kBar = 2, kView = 4 };

struct Timing {
    std::array<LONGLONG, kValues> values{};

    void Stamp(Value which) { values[which] = Now(); }
    void Missed(Miss check) { values[kMissed] |= check; }

    void Publish(HWND strip) const {
        for (int i = 0; i < kValues; ++i) SetPropW(strip, Name(i).c_str(), HANDLE(values[i]));
    }
    static Timing Read(HWND strip) {
        Timing timing;
        for (int i = 0; i < kValues; ++i) timing.values[i] = LONGLONG(GetPropW(strip, Name(i).c_str()));
        return timing;
    }

    // `pressed` and `sent` are the bar's: the release was handled, the request was on its way.
    std::wstring Text(LONGLONG pressed, LONGLONG sent) const {
        if (!pressed || !sent || !values[kReceived]) return {};
        std::wstring text;
        auto part = [&, before = pressed](PCWSTR name, LONGLONG stamp) mutable {
            if (!stamp) return;
            wchar_t number[64];
            swprintf(number, std::size(number), L" %ls=%.1f", name, Ms(before, stamp));
            text += number;
            before = stamp;
        };
        part(L"lookup", sent);
        constexpr PCWSTR kPhases[] = {L"wake", L"layout", L"members", L"model", L"show", L"opened"};
        for (int i = 0; i < kStamps; ++i) part(kPhases[i], values[i]);
        for (const auto& [name, count] : {std::pair{L" items=", kItems},
                                          {L" ahead=", kAhead},
                                          {L" aheadcpu=", kAheadCpu},
                                          {L" windows=", kWindows},
                                          {L" tries=", kTries}})
            text += name + std::to_wstring(values[count]);
        text += L" missed=";
        if (!values[kMissed]) text += L"none";
        for (const auto& [name, check] : {std::pair{L"layout,", kLayout}, {L"bar,", kBar}, {L"view,", kView}})
            if (values[kMissed] & check) text += name;
        if (text.ends_with(L',')) text.pop_back();
        return text;
    }

private:
    static std::wstring Name(int value) { return L"PillTaskbar.Own.FolderTiming." + std::to_wstring(value); }
};

// Tells one folder's lines from another's. Its ID can hold a path, so only this much of a hash reaches the log.
inline uint16_t Tag(std::wstring_view id) {
    uint64_t hash = 14695981039346656037ull;  // FNV-1a
    for (wchar_t c : id) hash = (hash ^ c) * 1099511628211ull;
    return uint16_t(hash ^ (hash >> 16) ^ (hash >> 32) ^ (hash >> 48));
}

}  // namespace own::folder_timing
