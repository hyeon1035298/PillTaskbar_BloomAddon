// SPDX-License-Identifier: GPL-3.0-only
// Compile with -std=c++23 -fsyntax-only. No Windows headers, window, or test process required.
#include "../src/window_fill.h"

namespace {
using own::window_fill::kSizingFrame;
using own::window_fill::Ordinary;

// GWL_STYLE bits, and the styles of windows that filled a monitor without being maximized.
constexpr unsigned long kPopup = 0x80000000, kVisible = 0x10000000, kClipSiblings = 0x04000000;
constexpr unsigned long kClipChildren = 0x02000000, kMaximize = 0x01000000, kCaption = 0x00C00000;
constexpr unsigned long kGame = kPopup | kVisible | kClipSiblings;            // borderless, 0x94000000
constexpr unsigned long kOverlay = kVisible | kClipSiblings | kClipChildren;  // a capture overlay, 0x16000000
constexpr unsigned long kEditorFloat = kGame | kClipChildren | kSizingFrame;  // its own title bar, 0x96040000
constexpr unsigned long kEditorMain = kOverlay | kCaption | kSizingFrame;     // Windows' title bar

static_assert(kGame == 0x94000000 && kOverlay == 0x16000000 && kEditorFloat == 0x96040000);
static_assert(!Ordinary(false, kGame));
static_assert(!Ordinary(false, kOverlay));
static_assert(!Ordinary(false, kOverlay | kCaption));  // a title bar without a sizing frame
static_assert(Ordinary(false, kEditorFloat));
static_assert(Ordinary(false, kEditorMain));
static_assert(Ordinary(true, kGame | kMaximize));
}  // namespace
