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

namespace own::svg {

using Microsoft::WRL::ComPtr;

std::vector<uint32_t> Draw(const std::wstring& file, int size) {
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
    const float side = float(size);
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
        FAILED(wic->CreateBitmap(size, size, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &target)) ||
        FAILED(d2d->CreateWicBitmapRenderTarget(target.Get(), &properties, &canvas)) || FAILED(canvas.As(&dc)) ||
        FAILED(dc->CreateSvgDocument(stream.Get(), {side, side}, &document)))
        return {};
    // As an <img>: with a view box its own width and height give way to the square, without one they are scaled into
    // it.
    D2D1_MATRIX_3X2_F fit = D2D1::Matrix3x2F::Identity();
    document->GetRoot(&root);
    if (root && root->IsAttributeSpecified(L"viewBox")) {
        root->RemoveAttribute(L"width");
        root->RemoveAttribute(L"height");
    } else if (root) {
        D2D1_SVG_LENGTH w{}, h{};
        if (SUCCEEDED(root->GetAttributeValue(L"width", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &w, sizeof(w))) &&
            SUCCEEDED(root->GetAttributeValue(L"height", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &h, sizeof(h))) &&
            w.units == D2D1_SVG_LENGTH_UNITS_NUMBER && h.units == D2D1_SVG_LENGTH_UNITS_NUMBER && w.value > 0 &&
            h.value > 0) {
            const float k = side / std::max(w.value, h.value);
            fit = D2D1::Matrix3x2F(k, 0, 0, k, (side - w.value * k) / 2, (side - h.value * k) / 2);
            document->SetViewportSize({w.value, h.value});
        }
    }
    dc->BeginDraw();
    const D2D1_COLOR_F clear{};
    dc->Clear(&clear);
    dc->SetTransform(fit);
    dc->DrawSvgDocument(document.Get());
    if (FAILED(dc->EndDraw())) return {};
    std::vector<uint32_t> pixels(size_t(size) * size);
    if (FAILED(target->CopyPixels(nullptr, UINT(size) * 4, UINT(pixels.size()) * 4,
                                  reinterpret_cast<BYTE*>(pixels.data()))))
        return {};
    return pixels;
}

}  // namespace own::svg
