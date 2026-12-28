// SPDX-License-Identifier: GPL-3.0-only
// What the pill is drawn on: a bitmap that the processor fills. A pill is some 600 x 56 pixels and is drawn only when
// something on it changed, so a graphics device, whose driver alone takes tens of megabytes in a process, would cost
// more than it saves.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "bloom_look.h"

namespace own {

struct Box {
    float x, y, w, h;
    float Right() const { return x + w; }
    float Bottom() const { return y + h; }
};

class Canvas {
public:
    // In memory of its own, or in `section` from `offset` on.
    Canvas(int width, int height, HANDLE section = nullptr, DWORD offset = 0);
    ~Canvas();
    Canvas(const Canvas&) = delete;

    void Clear();
    void Fill(Box box, float radius, bloom::Fill fill);
    void Ring(Box box, float radius, float width, uint32_t colour);
    // Of the ring round a box with round ends, the first `share` of its way clockwise from the middle of the top.
    void RingShare(Box box, float width, uint32_t colour, float share);
    // `pixels` are premultiplied, `size` a side.
    void Picture(const std::vector<uint32_t>& pixels, int size, int x, int y, float opacity = 1);
    void Shade(const std::vector<uint32_t>& pixels,
               int size,
               int x,
               int y,
               uint32_t colour);  // its shape in one colour
    void Icon(HICON icon, int size, int x, int y);
    // An SVG path of M, C, L and Z with absolute points, `side` units a side, drawn into a square.
    void Path(std::string_view path, float side, Box square, uint32_t colour);
    void Text(std::wstring_view text, Box box, float size, int weight, uint32_t colour);

    // A sign of Windows' icon font, in the middle of `box`.
    void Glyph(std::wstring_view glyph, Box box, float size, uint32_t colour);

    void Save(const std::wstring& file) const;  // as a .bmp with alpha

    int Width() const { return width_; }
    int Height() const { return height_; }
    HDC Dc() const { return dc_; }
    const uint32_t* Pixels() const { return pixels_; }

private:
    void Write(std::wstring_view text, Box box, HFONT font, uint32_t colour);  // deletes the font
    void Blend(int x, int y, uint32_t straight, float cover);
    int width_, height_;
    HDC dc_;
    HBITMAP bitmap_;
    HGDIOBJ before_;
    uint32_t* pixels_;
};

float TextWidth(std::wstring_view text, float size, int weight);

}  // namespace own
