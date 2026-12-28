// SPDX-License-Identifier: GPL-3.0-only
// The window a pill is seen on: the glass, and on it a layered child with what is read, which has an alpha of its own.
// The pill draws on one, and its guard holds another one ready with the same picture.
#pragma once

#include <windows.h>

#include <memory>

#include "bloom_look.h"
#include "glass.h"

namespace own {

class Sheet {
public:
    // `self` is given to `proc` as CreateWindowEx gives it.
    Sheet(const wchar_t* windowClass, WNDPROC proc, void* self, const bloom::Look& look, bool glass);
    ~Sheet();
    Sheet(const Sheet&) = delete;

    HWND Window() const { return window_; }
    bool HasGlass() const { return glass_ != nullptr; }
    void Shape(int width, int height, float radius);
    void Paint(HDC picture, int width, int height);

private:
    HWND window_, face_;
    std::unique_ptr<Glass> glass_;
};

}  // namespace own
