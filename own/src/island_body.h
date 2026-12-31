// SPDX-License-Identifier: GPL-3.0-only
// The picture of one island: a body that hangs from the edge, round where it leaves it, with its line in the middle.
#pragma once

#include <windows.h>

#include <memory>

#include "canvas.h"
#include "edit_layout.h"
#include "load.h"
#include "options.h"

namespace own {

struct Shown;

// Draws on `paper`, which it makes anew for another size, and gives the picture's length along an edge of `most`
// pixels. With nothing to show there is no paper and no length.
int DrawIsland(std::unique_ptr<Canvas>& paper,
               const Options& options,
               const Shown& shown,
               Slot slot,
               Edge edge,
               int most,
               UINT dpi,
               std::vector<edit::Section>& sections,
               std::unique_ptr<Canvas>* content = nullptr,
               const load::Figures* figures = nullptr);

// Draw in screen coordinates relative to the animation surface. Only the body changes
// shape: the island's letters, icons and gauges keep their original size and position.
void DrawMorph(Canvas& frame,
               Edge edge,
               Box island,
               Box pill,
               float pillRadius,
               UINT dpi,
               uint32_t islandFill,
               uint32_t pillFill,
               float progress,
               const Canvas* content);

}  // namespace own
