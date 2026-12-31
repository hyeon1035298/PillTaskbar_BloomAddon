// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string_view>

namespace own {

enum class Edge { kBottom, kTop, kLeft, kRight };

constexpr Edge EdgeNamed(std::wstring_view name) {
    return name == L"top"     ? Edge::kTop
           : name == L"left"  ? Edge::kLeft
           : name == L"right" ? Edge::kRight
                              : Edge::kBottom;
}

}  // namespace own
