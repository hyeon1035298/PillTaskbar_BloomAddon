// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <memory>
#include <string>

#include "edge.h"
#include "sheet.h"

namespace own {

class Pill;
struct Options;

// The bar and the icon grid each have one hover target. A live preview consumes the same dwell as a tip.
class Tooltip {
public:
    static constexpr UINT_PTR kTimer = 0x544950;
    static constexpr WPARAM kButtons = MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2;
    void Watch(HWND window);
    bool Hover(WPARAM keys);
    void Wait(HWND window, UINT ms);
    bool Due();
    void Restyle(const Options& options, const bloom::Look& look);
    void Show(const Pill& pill, RECT surface, RECT cell, const std::wstring& text);
    void Show(HMONITOR monitor,
              UINT dpi,
              Edge edge,
              const Options& options,
              const bloom::Look& look,
              RECT surface,
              RECT cell,
              const std::wstring& text);
    void Hide();
    bool Visible() const { return sheet_ != nullptr; }

private:
    HWND tracking_ = nullptr, timer_ = nullptr;
    ULONGLONG due_ = 0;
    std::unique_ptr<Sheet> sheet_;
    std::wstring text_;
};

}  // namespace own
