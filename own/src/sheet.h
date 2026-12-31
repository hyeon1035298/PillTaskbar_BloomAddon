// SPDX-License-Identifier: GPL-3.0-only
// A top-level per-pixel window for content and input. Optional composition glass sits underneath it.
// The pill and guard publish the same premultiplied bitmap.
#pragma once

#include <windows.h>

#include <memory>

#include "bloom_look.h"
#include "glass.h"

namespace own {

// A window for the compositor alone. It takes no pointer and no keys. Null when Windows refuses it.
HWND MakeBackdrop();

class Sheet {
public:
    // `self` is given to `proc` as CreateWindowEx gives it.
    Sheet(const wchar_t* windowClass, WNDPROC proc, void* self, const bloom::Look& look, bool glass, int blur = 0);
    ~Sheet();
    Sheet(const Sheet&) = delete;

    HWND Window() const { return window_; }
    bool HasGlass() const { return glass_ != nullptr; }
    void SetGlass(const bloom::Look& look, bool glass, int blur);
    bool Ready() const { return ready_; }
    bool Contains(POINT at) const {
        return ready_ && at.x >= 0 && at.y >= 0 && at.x < frame_.right - frame_.left &&
               at.y < frame_.bottom - frame_.top;
    }
    // Only the intersection is a window. A slide across a shared edge never enters the next screen.
    bool Paint(HDC picture, const RECT& paper, const RECT& monitor, float radius, BYTE opacity = 255);
    void Seen(bool show, bool raise = true);
    POINT Source() const { return source_; }

private:
    void Follow();
    HWND window_ = nullptr, under_ = nullptr;
    RECT frame_{};
    POINT source_{};
    SIZE size_{};
    float radius_ = 0;
    BYTE opacity_ = 255;
    bool ready_ = false;
    bloom::Frost frost_{};
    float haze_ = 0;
    int blur_ = 0;
    std::unique_ptr<Glass> glass_;
};

}  // namespace own
