// SPDX-License-Identifier: GPL-3.0-only
// What is seen of a pill that hides: a small island in the middle of its edge with the time and the usage. A press on
// it, or the pointer over it, brings the pill out. The measures are the add-on's.
#pragma once

#include <windows.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "canvas.h"
#include "options.h"

namespace own {

struct Shown;

class Island {
public:
    // At the top or the bottom edge. `pill` hears of the pointer by kMsgIsland.
    Island(HWND pill, Edge edge, const Options& options);
    ~Island();
    Island(const Island&) = delete;

    // `monitor`: in pixels. Nothing to show: no island.
    void Draw(const Shown& shown, const RECT& monitor, UINT dpi);
    void Seen(bool seen);

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l);
    void Paint();
    BYTE Opacity() const;

    HWND window_, pill_;
    Edge edge_;
    Options options_;
    std::unique_ptr<Canvas> canvas_;
    POINT at_{};
    bool seen_ = false, over_ = false;
};

}  // namespace own
