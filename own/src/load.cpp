// SPDX-License-Identifier: GPL-3.0-only
#include "load.h"

#include <cmath>
#include <cstdint>

#include "widget_source.h"

namespace own::load {

namespace {

uint64_t Count(const FILETIME& t) {
    return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime;
}

// Memory Clean publishes the two percentages and their common style in a single property.
Figures Widget() {
    const auto bits = bloom::widget_source::Memory();
    if (!bits) return {};
    return {int(bits & 255), int((bits >> 8) & 255), Style((bits >> 16) & 3), true};
}

}  // namespace

Figures Read() {
    constexpr ULONGLONG kSameMs = kFirstMs / 2;
    // Of a longer time nobody watched, the share of the processor says nothing about now.
    constexpr ULONGLONG kLongMs = 3 * kEveryMs;
    static Figures figures;
    static ULONGLONG read = 0;
    static uint64_t idleBefore = 0, allBefore = 0;

    const ULONGLONG now = GetTickCount64(), went = now - read;
    if (read && went < kSameMs) return figures;
    read = now;
    figures = Widget();
    if (figures.widget) {
        allBefore = 0;
        return figures;
    }
    MEMORYSTATUSEX memory{.dwLength = sizeof(memory)};
    if (GlobalMemoryStatusEx(&memory) && memory.ullTotalPhys && memory.ullAvailPhys <= memory.ullTotalPhys) {
        const uint64_t used = memory.ullTotalPhys - memory.ullAvailPhys;
        figures.memory = int(std::lround(100.0 * double(used) / double(memory.ullTotalPhys)));
    }
    FILETIME idleTime, kernelTime, userTime;
    if (!GetSystemTimes(&idleTime, &kernelTime, &userTime)) {
        allBefore = 0;
        return figures;
    }
    // The kernel's time includes idle time. Only two consecutive valid samples give a reading.
    const uint64_t idle = Count(idleTime), all = Count(kernelTime) + Count(userTime);
    if (allBefore && went < kLongMs && all > allBefore && idle >= idleBefore) {
        const uint64_t elapsed = all - allBefore, resting = idle - idleBefore;
        if (resting <= elapsed) figures.cpu = int(std::lround(100.0 * double(elapsed - resting) / double(elapsed)));
    }
    idleBefore = idle;
    allBefore = all;
    return figures;
}

}  // namespace own::load
