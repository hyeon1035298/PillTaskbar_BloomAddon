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
#include "ink.h"

namespace own {

// The same family for measuring and drawing, with a Windows fallback.
const wchar_t* TextFace(bool semibold = false);

struct Box {
    float x, y, w, h;
    float Right() const { return x + w; }
    float Bottom() const { return y + h; }
};

// A word drawn and not yet placed.
struct Lettering {
    int width = 0, height = 0;
    std::vector<uint8_t> cover;  // how much of each pixel is ink
    Ink ink;
};

class Canvas {
public:
    // In memory of its own, or in `section` from `offset` on.
    Canvas(int width, int height, HANDLE section = nullptr, DWORD offset = 0);
    ~Canvas();
    Canvas(const Canvas&) = delete;

    void Clear();
    void Fill(Box box, float radius, bloom::Fill fill);
    // The back of a stack shows through at the trailing edge, inside the same bounds.
    void AppPlate(Box box, float radius, float line, const bloom::Surface& surface, float stack, bool upright);
    void Ring(Box box, float radius, float width, uint32_t colour);
    void Rim(Box box, float radius, float width, const bloom::Look& look);
    // Of the ring round a box with round ends, the first `share` of its way clockwise from the middle of the top.
    void RingShare(Box box, float radius, float width, uint32_t track, uint32_t colour, float share);
    // `pixels` are premultiplied, `size` a side.
    void Picture(const std::vector<uint32_t>& pixels, int size, int x, int y, float opacity = 1);
    void Paste(const Canvas& source, int x, int y, float opacity = 1);
    void Shade(const std::vector<uint32_t>& pixels,
               int size,
               int x,
               int y,
               uint32_t colour);  // its shape in one colour
    void Shade(const Lettering& word, int x, int y, uint32_t colour);
    void Icon(HICON icon, int size, int x, int y);
    // An SVG path of M, C, L and Z with absolute points, `side` units a side, drawn into a square.
    void Path(std::string_view path, float side, Box square, uint32_t colour);
    void Text(std::wstring_view text, Box box, float size, int weight, uint32_t colour, const wchar_t* face = nullptr);

    // A sign of Windows' icon font, in the middle of `box`.
    void Glyph(std::wstring_view glyph, Box box, float size, uint32_t colour);

    void Save(const std::wstring& file) const;  // as a .bmp with alpha

    int Width() const { return width_; }
    int Height() const { return height_; }
    HDC Dc() const { return dc_; }
    const uint32_t* Pixels() const { return pixels_; }

private:
    void Paste(const uint32_t* pixels, int width, int height, int x, int y, float opacity);
    void Write(std::wstring_view text, Box box, HFONT font, uint32_t colour);  // deletes the font
    void Blend(int x, int y, uint32_t straight, float cover);
    int width_, height_;
    HDC dc_;
    HBITMAP bitmap_;
    HGDIOBJ before_;
    uint32_t* pixels_;
};

float TextWidth(std::wstring_view text, float size, int weight, const wchar_t* face = nullptr);
// For what has to be placed by its ink. With no face specified, use the font of Canvas::Text.
Lettering Letters(std::wstring_view text, float size, int weight, const wchar_t* face = nullptr, float stretch = 1);

}  // namespace own
