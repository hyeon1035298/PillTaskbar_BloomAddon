// SPDX-License-Identifier: GPL-3.0-only
// A line of words placed by its ink: the box a font gives a line has more air over the digits than under them, so words
// in the middle of that box stand a little low beside a picture.
#pragma once

#include <string_view>

#include "canvas.h"

namespace own {

// From `x` on, with the middle of its digits at `middle`. What `wide` has no room for ends in an ellipsis.
void Words(Canvas& c,
           std::wstring_view text,
           float x,
           float wide,
           float middle,
           float size,
           int weight,
           uint32_t colour,
           const wchar_t* face = nullptr);

}  // namespace own
