// SPDX-License-Identifier: GPL-3.0-only
// The usage of the AI accounts, from the file Bloom writes. The rules (which limit counts, when a number is too old)
// are the add-on's.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace own::usage {

struct Meter {
    std::wstring title, letter;  // the letter stands for a missing mark
    std::wstring icon;           // the mark's file
    std::wstring figure;         // the number, "?" or a dash
    bool number = false, warn = false, danger = false, old = false;
    double share = 0;  // 0 to 1, of the level
    std::wstring id, tag, tip, accessible;
};

// A right-click counts the other way on every display, until Bloom changes its own choice.
struct Direction {
    bool flip = false;
    std::optional<bool> lastLeft;
};

std::vector<Meter> Read(const std::wstring& file, Direction& direction, const std::vector<std::wstring>& hidden);

inline std::vector<Meter> Read(const std::wstring& file, bool flip, const std::vector<std::wstring>& hidden) {
    Direction direction{flip};
    return Read(file, direction, hidden);
}

}  // namespace own::usage
