// SPDX-License-Identifier: GPL-3.0-only
//
// Draws the shadows of common/dew_shade.h into memory, without a window. tools/check-shade.sh
// builds it with an earlier dew_shade.h beside the one here, as BEFORE_SHADE.
//   shade-check.exe              an add-on that gives no form of its own must get, to the pixel
//                                and at the same place, the shadows the earlier helper drew
//   shade-check.exe <folder>     also writes the shadows of Bloom's two themes, as each style
//                                casts them in the dark and the light theme, as .bmp files

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#undef GetCurrentTime
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.h>

namespace {

// What a DewShade handed to its window last: the bitmap, its size and its place.
struct Handed {
    std::vector<uint32_t> pixels;
    SIZE size;
    POINT at;
};
Handed g_handed;

BOOL TakeBitmap(HWND, HDC, POINT* at, SIZE* size, HDC dc, POINT*, COLORREF, BLENDFUNCTION*, DWORD) {
    DIBSECTION dib{};
    GdiFlush();
    GetObjectW(GetCurrentObject(dc, OBJ_BITMAP), sizeof(dib), &dib);
    auto* bits = static_cast<const uint32_t*>(dib.dsBm.bmBits);
    g_handed = {{bits, bits + size_t(size->cx) * size->cy}, *size, *at};
    return TRUE;
}

// One monitor, the same on every PC.
BOOL OneMonitor(HMONITOR, MONITORINFO* info) {
    info->rcMonitor = info->rcWork = {0, 0, 3840, 2160};
    return TRUE;
}

}  // namespace

// Both helpers as they are, except that the window calls of DewShade::Draw end up here.
#define Wh_Log(...) ((void)0)
#define UpdateLayeredWindow TakeBitmap
#define SetWindowPos(...) ((void)0)
#undef GetMonitorInfoW
#define GetMonitorInfoW(monitor, info) OneMonitor(monitor, info)
#define private public
#define bloom bloom_before
#include BEFORE_SHADE
#undef bloom
#include "dew_shade.h"
#undef private
#undef UpdateLayeredWindow
#undef SetWindowPos

namespace {

template <class Shade>
Handed Drawn(const RECT& window, double scale, uint32_t wide, uint32_t foot) {
    Shade shade;
    shade.scale = scale;
    shade.ink = {wide, foot};
    shade.alpha = 255;
    shade.Draw(window);
    return std::move(g_handed);
}

// Today's colours of the add-ons (dark, light), sizes about theirs, and places on the monitor
// with room all round and with none at a side.
int Compare() {
    constexpr uint32_t kInks[][2] = {{0x80060414, 0x4D060414}, {0x3828183C, 0x1F28183C}, {0xFF000000, 0xFF000000}};
    constexpr SIZE kSizes[] = {{348, 277}, {120, 40}};
    int cases = 0, failed = 0;
    size_t pixels = 0;
    for (auto [wide, foot] : kInks) {
        for (SIZE size : kSizes) {
            for (double scale : {1.0, 1.25, 1.5, 2.0}) {
                LONG w = std::lround(size.cx * scale), h = std::lround(size.cy * scale);
                for (POINT at : {POINT{800, 500}, POINT{0, 0}, POINT{3840 - w, 2160 - h - 5}}) {
                    RECT window{at.x, at.y, at.x + w, at.y + h};
                    auto before = Drawn<bloom_before::DewShade>(window, scale, wide, foot);
                    auto after = Drawn<bloom::DewShade>(window, scale, wide, foot);
                    size_t other = 0;
                    bool same = before.size.cx == after.size.cx && before.size.cy == after.size.cy &&
                                before.at.x == after.at.x && before.at.y == after.at.y;
                    if (same)
                        for (size_t i = 0; i < before.pixels.size(); i++) other += before.pixels[i] != after.pixels[i];
                    cases++;
                    pixels += before.pixels.size();
                    if (same && !other) continue;
                    failed++;
                    printf("FAIL %ldx%ld at scale %.2f, colour %08X: %s, %zu pixels differ\n", size.cx, size.cy, scale,
                           wide, same ? "same place" : "another place or size", other);
                }
            }
        }
    }
    printf("%d of %d drawings are the same to the pixel (%zu pixels)\n", cases - failed, cases, pixels);
    return failed;
}

void WriteBmp(const std::string& path, const std::vector<uint32_t>& pixels, LONG w, LONG h) {
    BITMAPINFOHEADER info{sizeof(info), w, -h, 1, 32, BI_RGB};
    BITMAPFILEHEADER file{};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = DWORD(file.bfOffBits + pixels.size() * 4);
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) {
        printf("cannot write %s\n", path.c_str());
        return;
    }
    fwrite(&file, sizeof(file), 1, f);
    fwrite(&info, sizeof(info), 1, f);
    fwrite(pixels.data(), 4, pixels.size(), f);
    fclose(f);
}

// A style's shadows over a plain ground at 2x, with the window left out: the ground shows there.
void Picture(const std::string& path,
             SIZE size,
             const bloom::DewForm& form,
             const bloom::DewShadows& ink,
             BYTE ground) {
    constexpr double kScale = 2;
    LONG w = std::lround(size.cx * kScale), h = std::lround(size.cy * kScale);
    RECT room = bloom::ShadeRoom(form, ink, kScale);
    LONG across = w + room.left + room.right, down = h + room.top + room.bottom;
    std::vector<uint32_t> pixels(size_t(across) * down);
    bloom::DrawShade(pixels.data(), w, h, room, kScale, form, ink);
    for (uint32_t& p : pixels) {
        uint32_t out = 0xFF000000, clear = 255 - (p >> 24);
        for (int shift : {0, 8, 16}) out |= std::min(255u, (p >> shift & 0xFF) + (ground * clear + 127) / 255) << shift;
        p = out;
    }
    WriteBmp(path, pixels, across, down);
}

void Pictures(const std::string& folder) {
    struct Style {
        const char* name;
        SIZE size;
        bloom::DewForm form;
        bloom::DewShadows dark, light;
    };
    const Style styles[] = {
        {"today", {348, 277}, {}, {0x80060414, 0x4D060414}, {0x3828183C, 0x1F28183C}},
        {"default", {296, 410}, {22, {34, 62}, {6, 14}}, {0x7503040C, 0x3D03040C}, {0x332A2F52, 0x1A2A2F52}},
        {"glass", {296, 410}, {28, {34, 62}, {6, 14}}, {0x7503040C, 0x3D03040C}, {0x332A2F52, 0x1A2A2F52}},
    };
    for (auto& s : styles) {
        Picture(folder + "/shade-" + s.name + "-dark.bmp", s.size, s.form, s.dark, 0xC8);
        Picture(folder + "/shade-" + s.name + "-light.bmp", s.size, s.form, s.light, 0xF4);
    }
}

}  // namespace

int main(int argc, char** argv) {
    int failed = Compare();
    if (argc > 1) Pictures(argv[1]);
    return failed ? 1 : 0;
}
