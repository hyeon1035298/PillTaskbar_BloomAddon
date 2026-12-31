// SPDX-License-Identifier: GPL-3.0-only
// Whether a window that fills its monitor is an ordinary one, which the taskbar and the island stay over.
#pragma once

namespace own::window_fill {

inline constexpr unsigned long kSizingFrame = 0x00040000;  // WS_THICKFRAME, so the rule needs no Windows header

// `style` is the window's GWL_STYLE. Maximized, it is ordinary. Not maximized, it is ordinary while its sizing
// frame is on: an editor restoring a saved size of the whole screen, with Windows' title bar (Unity's main
// window) or with one it draws itself (a window Unity floats off the main one has no WS_CAPTION). A game, a film
// or a slideshow going fullscreen drops the frame.
constexpr bool Ordinary(bool zoomed, unsigned long style) {
    return zoomed || (style & kSizingFrame) != 0;
}

}  // namespace own::window_fill
