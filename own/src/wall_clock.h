// SPDX-License-Identifier: GPL-3.0-only
// A single local time supplies the tray, its accessible name and the island, including at midnight.
#pragma once

#include <windows.h>

#include <cwchar>
#include <cwctype>
#include <string>

#include "options.h"

namespace own::wall_clock {

inline bool Needed(const Options& o) {
    return o.clock != Clock::kHidden || (o.island && o.islandClock);
}

inline bool Seconds() {
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                        L"ShowSecondsInSystemClock", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS &&
           value != 0;
}

inline bool Space(wchar_t ch) {
    return iswspace(ch) || ch == L'\u00A0' || ch == L'\u202F';
}

// Keep the region's padding, punctuation, quoted text and marker position. As in the Explorer
// clock, a region without a marker gets one before the hour when switching to twelve hours.
inline std::wstring Picture(std::wstring pattern, bool twelve, bool seconds) {
    std::wstring out;
    bool quoted = false, marker = false, second = false, skipSpace = false;
    size_t hourEnd = 0, minute = 0, minuteEnd = 0;
    for (wchar_t ch : pattern) {
        if (ch == L'\'') quoted = !quoted;
        if (!quoted) {
            if (ch == L't' && !twelve) {
                skipSpace = out.empty() || Space(out.back());
                continue;
            }
            if (skipSpace && Space(ch)) continue;
            marker |= ch == L't';
            second |= ch == L's';
            if (ch == L'H' || ch == L'h') {
                ch = twelve ? L'h' : L'H';
                hourEnd = out.size() + 1;
            }
            if (ch == L'm') {
                if (!minute) minute = out.size();
                minuteEnd = out.size() + 1;
            }
        }
        skipSpace = false;
        out += ch;
    }
    while (!out.empty() && Space(out.back())) out.pop_back();
    if (quoted || !hourEnd || minute < hourEnd || minuteEnd > out.size() || (!seconds && second))
        out = twelve ? (seconds ? L"tt h:mm:ss" : L"tt h:mm") : (seconds ? L"H:mm:ss" : L"H:mm");
    else {
        if (seconds && !second) {
            const auto separator = minute > hourEnd ? out.substr(hourEnd, minute - hourEnd) : L":";
            out.insert(minuteEnd, separator + L"ss");
        }
        if (twelve && !marker) out.insert(0, L"tt ");
    }
    return out;
}

inline std::wstring Region(PCWSTR locale, bool twelve, bool seconds) {
    wchar_t pattern[128]{};
    if (!GetLocaleInfoEx(locale, seconds ? LOCALE_STIMEFORMAT : LOCALE_SSHORTTIME, pattern, ARRAYSIZE(pattern)))
        pattern[0] = 0;
    return Picture(pattern, twelve, seconds);
}

inline std::wstring Time(PCWSTR locale, const SYSTEMTIME& now, const std::wstring& pattern, bool twelve, bool seconds) {
    wchar_t text[256]{};
    if (GetTimeFormatEx(locale, 0, &now, pattern.c_str(), text, ARRAYSIZE(text)) && text[0]) return text;
    const unsigned hour = twelve ? (now.wHour + 11) % 12 + 1 : now.wHour;
    std::swprintf(text, ARRAYSIZE(text), seconds ? L"%02u:%02u:%02u" : L"%02u:%02u", hour, unsigned(now.wMinute),
                  unsigned(now.wSecond));
    if (twelve) return std::wstring(text) + (now.wHour < 12 ? L" AM" : L" PM");
    return text;
}

inline std::wstring Date(PCWSTR locale, const SYSTEMTIME& now, DWORD flags) {
    wchar_t text[256]{};
    if (GetDateFormatEx(locale, flags, &now, nullptr, text, ARRAYSIZE(text), nullptr) && text[0]) return text;
    std::swprintf(text, ARRAYSIZE(text), L"%04u-%02u-%02u", unsigned(now.wYear), unsigned(now.wMonth),
                  unsigned(now.wDay));
    return text;
}

struct Samples {
    std::wstring morning, evening, date;
    bool seconds = false;
};

struct Reading {
    SYSTEMTIME at{};
    std::wstring pattern, time, day, date;
    Samples samples;

    void Read(const Options& o, SYSTEMTIME now, bool seconds, PCWSTR locale = LOCALE_NAME_USER_DEFAULT) {
        *this = {};
        if (!Needed(o)) return;
        at = now;
        pattern = Region(locale, o.clock12, seconds);
        const auto format = [&] { return Time(locale, now, pattern, o.clock12, seconds); };
        time = format();
        if (o.clock != Clock::kHidden) date = Date(locale, now, DATE_LONGDATE);
        if (o.clock == Clock::kTimeDate) day = Date(locale, now, DATE_SHORTDATE);

        // Reserve two-digit fields and both day periods even on a refresh in the middle of a second.
        samples.seconds = seconds;
        now.wHour = 10;
        now.wMinute = now.wSecond = 58;
        samples.morning = format();
        now.wHour = 22;
        samples.evening = format();
        if (!day.empty()) {
            now.wMonth = 12;
            now.wDay = 28;
            samples.date = Date(locale, now, DATE_SHORTDATE);
        }
    }

    bool Tick(const SYSTEMTIME& now, bool twelve, PCWSTR locale = LOCALE_NAME_USER_DEFAULT) {
        // The minute timer owns changes of date, format and layout. A queued second must not mix two dates.
        if (!samples.seconds || now.wMinute != at.wMinute || now.wHour != at.wHour || now.wDay != at.wDay ||
            now.wMonth != at.wMonth || now.wYear != at.wYear || now.wSecond == at.wSecond)
            return false;
        at = now;
        time = Time(locale, at, pattern, twelve, true);
        return true;
    }
};

inline UINT Delay(const SYSTEMTIME& now, bool second) {
    return (second ? 1 : 60 - now.wSecond) * 1000 - now.wMilliseconds + 20;
}

}  // namespace own::wall_clock
