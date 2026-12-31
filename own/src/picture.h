// SPDX-License-Identifier: GPL-3.0-only
// A pill's drawing in memory that its guard sees too: the pill draws straight into it, and the guard keeps a window
// with it ready, so that the pill is there to be seen when its process no longer is.
#pragma once

#include <windows.h>

#include <memory>
#include <string>

#include "canvas.h"
#include "bloom_look.h"

namespace own {

struct PictureHead {
    RECT place;  // on the screen
    int width, height;
    float radius;
    struct Material {
        bloom::Frost frost;
        float haze;
        int blur;
        bool glass;
        bool operator==(const Material&) const = default;
    } material;
    int shown;     // whether the pill can be seen now
    LONG drawing;  // odd until the next complete frame is published
};

class Picture {
public:
    // Makes one for this process, number `number` of its pills; `turn` tells it from the one before of another size.
    static std::unique_ptr<Picture> Make(int number, int turn, int width, int height);
    // Another process' one; null when it is gone.
    static std::unique_ptr<Picture> Open(DWORD process, int number, int turn);
    ~Picture();
    Picture(const Picture&) = delete;

    PictureHead& Head() const { return *head_; }
    Canvas& Paper() const { return *canvas_; }

private:
    Picture() = default;
    HANDLE section_ = nullptr;
    PictureHead* head_ = nullptr;
    std::unique_ptr<Canvas> canvas_;
};

}  // namespace own
