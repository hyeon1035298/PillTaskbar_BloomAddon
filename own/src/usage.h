// SPDX-License-Identifier: GPL-3.0-only
// The usage of the AI accounts, from the file Bloom writes. The rules (which limit counts, when a number is too old)
// are the add-on's.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace own::usage {

struct Meter {
    std::wstring title, letter;  // the letter stands for a missing mark
    std::wstring icon;           // the mark's file
    std::wstring figure;         // the number, "?" or a dash
    bool number = false, warn = false, danger = false, old = false;
    double share = 0;  // 0 to 1, of the level
};

// Nothing when there is no file or it is of another kind. `flip`: count the other way than Bloom does. `hidden`: the
// IDs of the accounts left out.
std::vector<Meter> Read(const std::wstring& file, bool flip, const std::vector<std::wstring>& hidden);

}  // namespace own::usage
