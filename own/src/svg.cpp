// SPDX-License-Identifier: GPL-3.0-only
#include "svg.h"

#include <windows.h>
#include <d2d1_3.h>
#include <d2d1svg.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>

#include "file.h"
#include "ink.h"

namespace own::svg {

using Microsoft::WRL::ComPtr;

std::vector<uint32_t> Draw(const std::wstring& file, int size) {
    // Drawn twice: large first, where the few pixels of a mark do not blur what is measured, then as it is asked for.
    constexpr int kLarge = 128;
    const int paper = std::max(kLarge, size);
    const std::string text = ReadFileText(file);
    HMODULE library = LoadLibraryExW(L"d2d1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using Create = HRESULT(WINAPI*)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
    auto create = reinterpret_cast<Create>(GetProcAddress(library, "D2D1CreateFactory"));
    ComPtr<ID2D1Factory1> d2d;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> target;
    ComPtr<ID2D1RenderTarget> canvas;
    ComPtr<ID2D1DeviceContext5> dc;
    ComPtr<ID2D1SvgDocument> document;
    ComPtr<ID2D1SvgElement> root;
    const D2D1_RENDER_TARGET_PROPERTIES properties{D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                   {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED},
                                                   96,
                                                   96,
                                                   D2D1_RENDER_TARGET_USAGE_NONE,
                                                   D2D1_FEATURE_LEVEL_DEFAULT};
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(text.data()), UINT(text.size())));
    if (text.empty() || !create || !stream ||
        FAILED(create(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, &d2d)) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateBitmap(paper, paper, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &target)) ||
        FAILED(d2d->CreateWicBitmapRenderTarget(target.Get(), &properties, &canvas)) || FAILED(canvas.As(&dc)) ||
        FAILED(dc->CreateSvgDocument(stream.Get(), {float(size), float(size)}, &document)))
        return {};
    // As an <img>: with a view box its own width and height give way to the square, without one they are scaled into
    // it.
    D2D1_SIZE_F given{};
    document->GetRoot(&root);
    if (root && root->IsAttributeSpecified(L"viewBox")) {
        root->RemoveAttribute(L"width");
        root->RemoveAttribute(L"height");
    } else if (root) {
        D2D1_SVG_LENGTH w{}, h{};
        if (SUCCEEDED(root->GetAttributeValue(L"width", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &w, sizeof(w))) &&
            SUCCEEDED(root->GetAttributeValue(L"height", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &h, sizeof(h))) &&
            w.units == D2D1_SVG_LENGTH_UNITS_NUMBER && h.units == D2D1_SVG_LENGTH_UNITS_NUMBER && w.value > 0 &&
            h.value > 0)
            given = {w.value, h.value};
    }
    auto draw = [&](int side, float zoom, float x, float y) -> std::vector<uint32_t> {
        D2D1::Matrix3x2F fit(zoom, 0, 0, zoom, x, y);
        if (given.width > 0) {
            const float span = float(side) * zoom, k = span / std::max(given.width, given.height);
            fit = D2D1::Matrix3x2F(k, 0, 0, k, (span - given.width * k) / 2 + x, (span - given.height * k) / 2 + y);
        }
        document->SetViewportSize(given.width > 0 ? given : D2D1_SIZE_F{float(side), float(side)});
        dc->BeginDraw();
        const D2D1_COLOR_F clear{};
        dc->Clear(&clear);
        dc->SetTransform(fit);
        dc->DrawSvgDocument(document.Get());
        std::vector<uint32_t> pixels(size_t(side) * side);
        const WICRect part{0, 0, side, side};
        if (FAILED(dc->EndDraw()) || FAILED(target->CopyPixels(&part, UINT(side) * 4, UINT(pixels.size()) * 4,
                                                               reinterpret_cast<BYTE*>(pixels.data()))))
            return {};
        return pixels;
    };
    const std::vector<uint32_t> large = draw(kLarge, 1, 0, 0);
    if (large.empty()) return {};
    const Ink ink =
        InkOf(kLarge, kLarge, [&](int x, int y) { return float(large[size_t(y) * kLarge + x] >> 24) / 255; });
    if (!ink.Any()) return {};
    // Provider view boxes leave different margins. Fit the vector itself, preserving aspect and a little air
    // around the widest stroke, then rasterize just once at the final resolution.
    constexpr float kSpan = 0.92f;
    const float extent = std::max(ink.right.hard - ink.left.hard, ink.bottom.hard - ink.top.hard);
    const float zoom = std::max(1.0f, kSpan * kLarge / extent);
    auto move = [&](float mid, const InkEdge& low, const InkEdge& high) {
        return std::clamp(kLarge / 2 - mid * zoom, -low.hard * zoom, kLarge - high.hard * zoom) * float(size) / kLarge;
    };
    return draw(size, zoom, move(ink.SeenMidX(), ink.left, ink.right), move(ink.SeenMidY(), ink.top, ink.bottom));
}

}  // namespace own::svg
