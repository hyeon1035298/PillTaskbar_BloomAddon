// SPDX-License-Identifier: GPL-3.0-only
#include "canvas.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace own {

namespace {

// Windows 11 has the first one, Windows 10 the second, with the same signs in the same places.
constexpr const wchar_t* kGlyphFonts[] = {L"Segoe Fluent Icons", L"Segoe MDL2 Assets"};

// How far a point lies outside a box with round corners; negative inside.
float Outside(float px, float py, const Box& b, float r) {
    const float hx = b.w / 2, hy = b.h / 2;
    const float qx = std::abs(px - b.x - hx) - hx + r, qy = std::abs(py - b.y - hy) - hy + r;
    const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

HFONT Font(float size, int weight, const wchar_t* name = nullptr) {
    if (!name) name = TextFace(weight == 600);
    return CreateFontW(-int(std::lround(size)), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, name);
}

const wchar_t* GlyphFont() {
    static const wchar_t* name = [] {
        HDC dc = CreateCompatibleDC(nullptr);
        HFONT font = Font(16, 400, kGlyphFonts[0]);
        HGDIOBJ before = SelectObject(dc, font);
        wchar_t got[LF_FACESIZE] = L"";
        GetTextFaceW(dc, ARRAYSIZE(got), got);
        SelectObject(dc, before);
        DeleteObject(font);
        DeleteDC(dc);
        return kGlyphFonts[wcscmp(got, kGlyphFonts[0]) ? 1 : 0];
    }();
    return name;
}

}  // namespace

const wchar_t* TextFace(bool semibold) {
    return semibold ? L"Segoe UI Semibold" : L"Segoe UI";
}

Canvas::Canvas(int width, int height, HANDLE section, DWORD offset)
    : width_(std::max(width, 1)), height_(std::max(height, 1)) {
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER), width_, -height_, 1, 32, BI_RGB}};
    dc_ = CreateCompatibleDC(nullptr);
    bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels_), section, offset);
    before_ = SelectObject(dc_, bitmap_);
}

Canvas::~Canvas() {
    SelectObject(dc_, before_);
    DeleteObject(bitmap_);
    DeleteDC(dc_);
}

void Canvas::Clear() {
    GdiFlush();
    std::fill_n(pixels_, size_t(width_) * height_, 0u);
}

void Canvas::Blend(int x, int y, uint32_t straight, float cover) {
    if (x < 0 || y < 0 || x >= width_ || y >= height_ || cover <= 0) return;
    const uint32_t a = uint32_t(float(straight >> 24) * std::min(cover, 1.0f) + 0.5f);
    uint32_t& at = pixels_[size_t(y) * width_ + x];
    uint32_t out = 0;
    for (int s = 0; s < 32; s += 8) {
        const uint32_t top = s == 24 ? 255 : straight >> s & 0xFF;
        out |= std::min((top * a + (at >> s & 0xFF) * (255 - a) + 127) / 255, 255u) << s;
    }
    at = out;
}

void Canvas::Fill(Box box, float radius, bloom::Fill fill) {
    radius = std::min({radius, box.w / 2, box.h / 2});
    for (int y = int(box.y); y < std::ceil(box.Bottom()); y++) {
        const uint32_t colour =
            fill.top == fill.bottom ? fill.top : bloom::At(fill, std::clamp((y + 0.5 - box.y) / box.h, 0.0, 1.0));
        for (int x = int(box.x); x < std::ceil(box.Right()); x++)
            Blend(x, y, colour, 0.5f - Outside(x + 0.5f, y + 0.5f, box, radius));
    }
}

void Canvas::AppPlate(Box box, float radius, float line, const bloom::Surface& surface, float stack, bool upright) {
    if (!surface.Lined() && !stack) return Fill(box, radius, surface.fill);
    Box front = box;
    (upright ? front.h : front.w) -= stack;
    Box back = front;
    (upright ? back.y : back.x) += stack;
    radius = std::min({radius, front.w / 2, front.h / 2});
    const bool lined = surface.Lined();
    const auto stops = lined ? bloom::RimStops(surface.rim, front.h, radius) : std::vector<bloom::Rim>{};
    for (int y = int(box.y); y < std::ceil(box.Bottom()); ++y) {
        const float t = std::clamp((y + 0.5f - box.y) / box.h, 0.f, 1.f);
        const uint32_t fill = bloom::At(surface.fill, t);
        uint32_t rim = 0;
        if (lined) {
            const int i = t <= stops[1].at ? 1 : t <= stops[2].at ? 2 : 3;
            const auto &a = stops[i - 1], &b = stops[i];
            rim = bloom::At({a.colour, b.colour}, (t - a.at) / (b.at - a.at));
        }
        for (int x = int(box.x); x < std::ceil(box.Right()); ++x) {
            float d = Outside(x + 0.5f, y + 0.5f, front, radius);
            // Leave a hairline between the two plates. Never composite both translucent fills under the icon.
            if (stack && d > 0) d = std::min(d, std::max(line - d, Outside(x + 0.5f, y + 0.5f, back, radius)));
            Blend(x, y, fill, 0.5f - d);
            if (lined) Blend(x, y, rim, std::min(0.5f - d, d + line + 0.5f));
        }
    }
}

void Canvas::Ring(Box box, float radius, float width, uint32_t colour) {
    radius = std::min({radius, box.w / 2, box.h / 2});
    for (int y = int(box.y); y < std::ceil(box.Bottom()); y++)
        for (int x = int(box.x); x < std::ceil(box.Right()); x++) {
            const float d = Outside(x + 0.5f, y + 0.5f, box, radius);
            Blend(x, y, colour, std::min(0.5f - d, d + width + 0.5f));
        }
}

void Canvas::Rim(Box box, float radius, float width, const bloom::Look& look) {
    // Light falls across the short axis, not down the full length of an upright bar.
    if (box.w <= 0 || box.h <= 0) return;
    const bool upright = box.h > box.w;
    const float length = upright ? box.w : box.h;
    radius = std::min(radius, length / 2);
    const auto stops = bloom::RimStops(look, length, radius);
    for (int i = 0; i < std::ceil(length); ++i) {
        const float t = std::clamp((i + 0.5f) / length, 0.f, 1.f);
        size_t end = t <= stops[1].at ? 1 : t <= stops[2].at ? 2 : 3;
        const auto& a = stops[end - 1];
        const auto& b = stops[end];
        const uint32_t colour = bloom::At({a.colour, b.colour}, (t - a.at) / (b.at - a.at));
        const int along = int(std::ceil(upright ? box.h : box.w));
        for (int j = 0; j < along; ++j) {
            int x = int(box.x) + (upright ? i : j), y = int(box.y) + (upright ? j : i);
            const float d = Outside(x + 0.5f, y + 0.5f, box, radius);
            Blend(x, y, colour, std::min(0.5f - d, d + width + 0.5f));
        }
    }
}

void Canvas::RingShare(Box box, float radius, float width, uint32_t track, uint32_t colour, float share) {
    if (share <= 0) return Ring(box, radius, width, track);
    if (share >= 1) return Ring(box, radius, width, colour);
    constexpr float kPi = 3.14159265f;
    const float r = std::min({radius, box.w / 2, box.h / 2});
    const float cx = box.x + box.w / 2, cy = box.y + box.h / 2;
    // Distance along the stroke's centre line, including the straight sides of an upright plate.
    const float across = box.w / 2 - r, down = box.h / 2 - r, bend = std::max(0.0f, r - width / 2);
    const float quarter = across + down + kPi * bend / 2;
    for (int y = int(box.y); y < std::ceil(box.Bottom()); y++)
        for (int x = int(box.x); x < std::ceil(box.Right()); x++) {
            const float px = x + 0.5f - cx, py = y + 0.5f - cy, d = Outside(x + 0.5f, y + 0.5f, box, r);
            const float cover = std::min(0.5f - d, d + width + 0.5f);
            if (cover <= 0) continue;
            const float ax = std::abs(px), ay = std::abs(py);
            float way;
            if (ax <= across)
                way = ax;
            else if (ay <= down)
                way = quarter - ay;
            else
                way = across + bend * std::atan2(ax - across, ay - down);
            if (py > 0) way = 2 * quarter - way;
            if (px < 0) way = 4 * quarter - way;
            // Cover the contour once. Overpainting the track twice would darken the lit part's antialiased edge.
            const float lit = 4 * quarter * share - way + 0.5f;
            Blend(x, y, lit >= 1 ? colour : lit <= 0 ? track : bloom::Mix(colour, track, lit), cover);
        }
}

void Canvas::Shade(const std::vector<uint32_t>& pixels, int size, int x, int y, uint32_t colour) {
    for (int row = 0; row < size; row++)
        for (int col = 0; col < size; col++)
            Blend(x + col, y + row, colour, float(pixels[size_t(row) * size + col] >> 24) / 255);
}

void Canvas::Shade(const Lettering& word, int x, int y, uint32_t colour) {
    GdiFlush();
    for (int row = 0; row < word.height; row++)
        for (int col = 0; col < word.width; col++)
            if (const uint8_t p = word.cover[size_t(row) * word.width + col])
                Blend(x + col, y + row, colour, float(p) / 255);
}

void Canvas::Picture(const std::vector<uint32_t>& pixels, int size, int x, int y, float opacity) {
    Paste(pixels.data(), size, size, x, y, opacity);
}

void Canvas::Paste(const Canvas& source, int x, int y, float opacity) {
    Paste(source.Pixels(), source.Width(), source.Height(), x, y, opacity);
}

void Canvas::Paste(const uint32_t* pixels, int width, int height, int x, int y, float opacity) {
    GdiFlush();
    for (int row = 0; row < height; row++)
        for (int col = 0; col < width; col++) {
            const int px = x + col, py = y + row;
            if (px < 0 || py < 0 || px >= width_ || py >= height_) continue;
            uint32_t top = pixels[size_t(row) * width + col];
            if (opacity < 1) {
                uint32_t faint = 0;
                for (int s = 0; s < 32; s += 8) faint |= uint32_t(float(top >> s & 0xFF) * opacity + 0.5f) << s;
                top = faint;
            }
            const uint32_t rest = 255 - (top >> 24);
            uint32_t& at = pixels_[size_t(py) * width_ + px];
            uint32_t out = 0;
            for (int s = 0; s < 32; s += 8)
                out |= std::min((top >> s & 0xFF) + ((at >> s & 0xFF) * rest + 127) / 255, 255u) << s;
            at = out;
        }
}

void Canvas::Icon(HICON icon, int size, int x, int y) {
    // Drawn apart first: an icon without an alpha channel leaves alpha at 0, which its mask then makes up for.
    Canvas own(size, size), mask(size, size);
    own.Clear();
    mask.Clear();
    DrawIconEx(own.dc_, 0, 0, icon, size, size, 0, nullptr, DI_NORMAL);
    DrawIconEx(mask.dc_, 0, 0, icon, size, size, 0, nullptr, DI_MASK);
    GdiFlush();
    std::vector<uint32_t> pixels(own.pixels_, own.pixels_ + size_t(size) * size);
    if (std::none_of(pixels.begin(), pixels.end(), [](uint32_t p) { return p >> 24; }))
        for (size_t i = 0; i < pixels.size(); i++) pixels[i] = mask.pixels_[i] & 0xFFFFFF ? 0 : pixels[i] | 0xFF000000u;
    Picture(pixels, size, x, y);
}

void Canvas::Path(std::string_view path, float side, Box square, uint32_t colour) {
    struct Point {
        float x, y;
    };
    std::vector<std::vector<Point>> shapes;
    const float scale = square.w / side;
    std::vector<float> numbers;
    Point at{}, start{};
    char command = 0;
    auto point = [&](size_t i) { return Point{square.x + numbers[i] * scale, square.y + numbers[i + 1] * scale}; };
    auto finish = [&] {
        if (command == 'M' && numbers.size() >= 2) shapes.push_back({at = start = point(0)});
        for (size_t i = 0; command == 'L' && i + 1 < numbers.size(); i += 2) shapes.back().push_back(at = point(i));
        for (size_t i = 0; command == 'C' && i + 5 < numbers.size(); i += 6) {
            const Point a = at, b = point(i), c = point(i + 2), d = point(i + 4);
            constexpr int kSteps = 10;
            for (int s = 1; s <= kSteps; s++) {
                const float t = float(s) / kSteps, u = 1 - t;
                const float wa = u * u * u, wb = 3 * u * u * t, wc = 3 * u * t * t, wd = t * t * t;
                shapes.back().push_back(
                    {wa * a.x + wb * b.x + wc * c.x + wd * d.x, wa * a.y + wb * b.y + wc * c.y + wd * d.y});
            }
            at = d;
        }
        numbers.clear();
    };
    for (size_t i = 0; i < path.size();) {
        const char c = path[i];
        if ((c >= 'A' && c <= 'Z')) {
            finish();
            command = c;
            i++;
        } else if ((c >= '0' && c <= '9') || c == '-' || c == '.') {
            float value = 0;
            const auto end = std::from_chars(path.data() + i, path.data() + path.size(), value).ptr;
            numbers.push_back(value);
            i = size_t(end - path.data());
        } else
            i++;
    }
    finish();
    // Counted at 4 x 4 places of every pixel; a place is inside where the shapes go round it more often one way.
    constexpr int kFine = 4;
    for (int y = int(square.y); y < std::ceil(square.Bottom()); y++)
        for (int x = int(square.x); x < std::ceil(square.Right()); x++) {
            int inside = 0;
            for (int s = 0; s < kFine * kFine; s++) {
                const float px = float(x) + (float(s % kFine) + 0.5f) / kFine,
                            py = float(y) + (float(s / kFine) + 0.5f) / kFine;
                int turns = 0;
                for (const auto& shape : shapes)
                    for (size_t i = 0; i < shape.size(); i++) {
                        const Point &a = shape[i], &b = shape[(i + 1) % shape.size()];
                        if ((a.y <= py) == (b.y <= py)) continue;
                        if (a.x + (py - a.y) / (b.y - a.y) * (b.x - a.x) > px) turns += b.y > a.y ? 1 : -1;
                    }
                inside += turns != 0;
            }
            Blend(x, y, colour, float(inside) / (kFine * kFine));
        }
}

void Canvas::Text(std::wstring_view text, Box box, float size, int weight, uint32_t colour, const wchar_t* face) {
    Write(text, box, Font(size, weight, face), colour);
}

void Canvas::Glyph(std::wstring_view glyph, Box box, float size, uint32_t colour) {
    Write(glyph, box, Font(size, 400, GlyphFont()), colour);
}

void Canvas::Write(std::wstring_view text, Box box, HFONT font, uint32_t colour) {
    Canvas cover(int(std::ceil(box.w)), int(std::ceil(box.h)));
    cover.Clear();
    HGDIOBJ before = SelectObject(cover.dc_, font);
    SetTextColor(cover.dc_, RGB(255, 255, 255));
    SetBkMode(cover.dc_, TRANSPARENT);
    RECT r{0, 0, cover.width_, cover.height_};
    DrawTextW(cover.dc_, text.data(), int(text.size()), &r,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(cover.dc_, before);
    DeleteObject(font);
    GdiFlush();
    for (int y = 0; y < cover.height_; y++)
        for (int x = 0; x < cover.width_; x++)
            if (const uint32_t p = cover.pixels_[size_t(y) * cover.width_ + x] >> 8 & 0xFF)
                Blend(int(box.x) + x, int(box.y) + y, colour, float(p) / 255);
}

void Canvas::Save(const std::wstring& file) const {
    HANDLE out = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (out == INVALID_HANDLE_VALUE) return;
    const DWORD bytes = DWORD(width_) * height_ * 4;
    BITMAPFILEHEADER head{0x4D42, DWORD(sizeof(head) + sizeof(BITMAPINFOHEADER)) + bytes, 0, 0,
                          sizeof(head) + sizeof(BITMAPINFOHEADER)};
    BITMAPINFOHEADER info{sizeof(info), width_, -height_, 1, 32, BI_RGB};
    DWORD done;
    WriteFile(out, &head, sizeof(head), &done, nullptr);
    WriteFile(out, &info, sizeof(info), &done, nullptr);
    WriteFile(out, pixels_, bytes, &done, nullptr);
    CloseHandle(out);
}

float TextWidth(std::wstring_view text, float size, int weight, const wchar_t* face) {
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = Font(size, weight, face);
    HGDIOBJ before = SelectObject(dc, font);
    SIZE s{};
    GetTextExtentPoint32W(dc, text.data(), int(text.size()), &s);
    SelectObject(dc, before);
    DeleteObject(font);
    DeleteDC(dc);
    return float(s.cx);
}

Lettering Letters(std::wstring_view text, float size, int weight, const wchar_t* face, float stretch) {
    if (text.empty()) return {};
    // Room for any letter, and beside the first and the last for what leans out of its cell.
    const int pad = int(std::ceil(size / 4));
    Canvas paper(int(std::ceil(size * float(text.size()))) + 2 * pad, int(std::ceil(size * 1.5f)));
    paper.Clear();
    HFONT font = Font(size, weight, face);
    HGDIOBJ before = SelectObject(paper.Dc(), font);
    SetTextColor(paper.Dc(), RGB(255, 255, 255));
    SetBkMode(paper.Dc(), TRANSPARENT);
    // Condense at the font rasterizer, never by resampling the small glyphs afterwards.
    const XFORM fit{stretch, 0, 0, 1, float(pad), 0};
    const bool fitted = stretch < 1 && SetGraphicsMode(paper.Dc(), GM_ADVANCED) && SetWorldTransform(paper.Dc(), &fit);
    TextOutW(paper.Dc(), fitted ? 0 : pad, 0, text.data(), int(text.size()));
    SelectObject(paper.Dc(), before);
    DeleteObject(font);
    GdiFlush();
    Lettering word{paper.Width(), paper.Height()};
    word.cover.resize(size_t(word.width) * word.height);
    for (size_t i = 0; i < word.cover.size(); i++) word.cover[i] = uint8_t(paper.Pixels()[i] >> 8);
    word.ink = InkOf(word.width, word.height,
                     [&](int x, int y) { return float(word.cover[size_t(y) * word.width + x]) / 255; });
    return word;
}

}  // namespace own
