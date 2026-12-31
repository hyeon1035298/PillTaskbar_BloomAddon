// SPDX-License-Identifier: GPL-3.0-only
// The frost of Bloom's glass (bloom_look.h's Frost) as an effect for composition: what lies behind a panel, blurred
// already, has its colours spread and its light brought into the frost's range, as bloom::Frosted counts it. The
// panel's tint, Look::panel, goes over it.
//
//   auto brush = bloom::frost::MakeBrush(compositor, compositor.CreateHostBackdropBrush(), look.frost);
//
// Two Direct2D effects that composition runs itself: a colour matrix and over it a gamma transfer. It only asks each
// one its CLSID, its properties by Direct2D's index and its sources, so they are described here instead of by Win2D.
//
// Unloading. The descriptions are objects of the add-on's DLL that a factory keeps: every brush and factory made of
// them has to be gone before the DLL is.
#pragma once

#include <windows.h>

#include <cstddef>
#include <utility>
#include <vector>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/base.h>

#include "bloom_look.h"

namespace bloom::frost {

// windows.graphics.effects.interop.h of the Windows SDK, which llvm-mingw does not have. The mapping argument is an
// int-sized enum there.
#undef INTERFACE
#define INTERFACE IGraphicsEffectD2D1Interop
DECLARE_INTERFACE_IID_(IGraphicsEffectD2D1Interop, IUnknown, "2FC57384-A068-44D7-A331-30982FCF7177") {
    STDMETHOD(GetEffectId)(GUID * id) PURE;
    STDMETHOD(GetNamedPropertyMapping)(LPCWSTR name, UINT * index, int* mapping) PURE;
    STDMETHOD(GetPropertyCount)(UINT * count) PURE;
    STDMETHOD(GetProperty)(UINT index, void** value) PURE;  // ABI IPropertyValue
    STDMETHOD(GetSource)(UINT index, void** source) PURE;   // ABI IGraphicsEffectSource
    STDMETHOD(GetSourceCount)(UINT * count) PURE;
};
#undef INTERFACE

}  // namespace bloom::frost

template <>
inline constexpr winrt::guid winrt::impl::guid_v<bloom::frost::IGraphicsEffectD2D1Interop>{
    0x2FC57384,
    0xA068,
    0x44D7,
    {0xA3, 0x31, 0x30, 0x98, 0x2F, 0xCF, 0x71, 0x77}};

namespace bloom::frost {

namespace wf = winrt::Windows::Foundation;
namespace wge = winrt::Windows::Graphics::Effects;
namespace wuc = winrt::Windows::UI::Composition;

using Source = wge::IGraphicsEffectSource;

// One Direct2D effect: its CLSID, all of its properties in Direct2D's order (composition takes no fewer) and what goes
// into it. `name` is its own in the graph it is part of.
struct Effect
    : winrt::implements<Effect, wge::IGraphicsEffect, wge::IGraphicsEffectSource, IGraphicsEffectD2D1Interop> {
    Effect(PCWSTR name, const GUID& id, const std::vector<wf::IInspectable>& properties, std::vector<Source> sources)
        : name_(name), id_(id), sources_(std::move(sources)) {
        for (auto& p : properties) properties_.push_back(p.as<wf::IPropertyValue>());
    }

    winrt::hstring Name() const { return name_; }
    void Name(const winrt::hstring& name) { name_ = name; }

    STDMETHODIMP GetEffectId(GUID* id) noexcept override {
        if (!id) return E_POINTER;
        *id = id_;
        return S_OK;
    }
    // No property is named: nothing here is animated.
    STDMETHODIMP GetNamedPropertyMapping(LPCWSTR, UINT*, int*) noexcept override { return E_INVALIDARG; }
    STDMETHODIMP GetPropertyCount(UINT* count) noexcept override { return Count(properties_, count); }
    STDMETHODIMP GetProperty(UINT index, void** value) noexcept override { return Item(properties_, index, value); }
    STDMETHODIMP GetSource(UINT index, void** source) noexcept override { return Item(sources_, index, source); }
    STDMETHODIMP GetSourceCount(UINT* count) noexcept override { return Count(sources_, count); }

private:
    template <class T>
    static HRESULT Count(const std::vector<T>& of, UINT* count) noexcept {
        if (!count) return E_POINTER;
        *count = UINT(of.size());
        return S_OK;
    }
    template <class T>
    static HRESULT Item(const std::vector<T>& of, UINT index, void** item) noexcept {
        if (!item) return E_POINTER;
        if (index >= of.size()) return E_INVALIDARG;
        T copy = of[index];
        *item = winrt::detach_abi(copy);
        return S_OK;
    }

    winrt::hstring name_;
    GUID id_;
    std::vector<wf::IPropertyValue> properties_;
    std::vector<Source> sources_;
};

// Extend the edge pixels: a soft border would reveal an unblurred seam between
// adjoining pieces of a pill. Property order follows D2D1_GAUSSIANBLUR_PROP.
inline Source Blurred(const Source& source, float amount) {
    if (amount <= 0) return source;
    using wf::PropertyValue;
    constexpr GUID kGaussianBlur{0x1feb6d69, 0x2fe6, 0x4ac9, {0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5}};
    constexpr UINT32 kBalanced = 1, kHardBorder = 1;
    return winrt::make<Effect>(L"Blur", kGaussianBlur,
                               std::vector<wf::IInspectable>{PropertyValue::CreateSingle(amount),
                                                             PropertyValue::CreateUInt32(kBalanced),
                                                             PropertyValue::CreateUInt32(kHardBorder)},
                               std::vector<Source>{source})
        .as<Source>();
}

// `source` under `frost`.
inline wge::IGraphicsEffect EffectOf(const Frost& frost, const Source& source) {
    using wf::PropertyValue;
    // d2d1effects.h's, written out so that nothing has to define them
    constexpr GUID kColorMatrix{0x921f03d6, 0x641c, 0x47df, {0x85, 0x2d, 0xb4, 0xbb, 0x61, 0x53, 0xae, 0x11}};
    constexpr GUID kGammaTransfer{0x409444c4, 0xc419, 0x41a0, {0xb0, 0xc1, 0x8c, 0xd0, 0xc0, 0xa1, 0x8e, 0x42}};

    // Direct2D's 5 x 4 matrix, a row per input R, G, B, A and the offset: each colour further from its own light.
    std::vector<float> matrix(20);
    for (int in = 0; in < 3; in++) {
        for (int out = 0; out < 3; out++)
            matrix[in * 4 + out] = kLight[in] * (1 - frost.saturation) + (in == out ? frost.saturation : 0);
    }
    matrix[3 * 4 + 3] = 1;
    auto spread = winrt::make<Effect>(
        L"Spread", kColorMatrix,
        std::vector<wf::IInspectable>{PropertyValue::CreateSingleArray(matrix),
                                      PropertyValue::CreateUInt32(1),       // D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED
                                      PropertyValue::CreateBoolean(true)},  // the output kept between 0 and 1
        std::vector<Source>{source});

    // The amplitude, the exponent, the offset and whether it is off, for red, green, blue and alpha.
    std::vector<wf::IInspectable> range;
    for (int channel = 0; channel < 4; channel++) {
        const bool alpha = channel == 3;
        range.push_back(PropertyValue::CreateSingle(alpha ? 1 : frost.white - frost.black));
        range.push_back(PropertyValue::CreateSingle(alpha ? 1 : frost.bend));
        range.push_back(PropertyValue::CreateSingle(alpha ? 0 : frost.black));
        range.push_back(PropertyValue::CreateBoolean(alpha));
    }
    range.push_back(PropertyValue::CreateBoolean(true));  // the output kept between 0 and 1
    return winrt::make<Effect>(L"Range", kGammaTransfer, range, std::vector<Source>{spread.as<Source>()});
}

// Makes brushes of `effect`. Throws when composition cannot draw it.
inline wuc::CompositionEffectFactory FactoryOf(const wuc::Compositor& compositor, const wge::IGraphicsEffect& effect) {
    using Status = wuc::CompositionEffectFactoryLoadStatus;
    auto factory = compositor.CreateEffectFactory(effect);
    auto status = factory.LoadStatus();
    if (status != Status::Success && status != Status::Pending) {
        HRESULT why = factory.ExtendedError();
        winrt::throw_hresult(FAILED(why) ? why : E_FAIL);
    }
    return factory;
}

// `backdrop` under `frost`. Throws when composition cannot draw it.
inline wuc::CompositionEffectBrush MakeBrush(const wuc::Compositor& compositor,
                                             const wuc::CompositionBrush& backdrop,
                                             const Frost& frost,
                                             float blur = 0) {
    constexpr PCWSTR kBackdrop = L"Backdrop";
    Source source = wuc::CompositionEffectSourceParameter(kBackdrop);
    auto brush = FactoryOf(compositor, EffectOf(frost, Blurred(source, blur))).CreateBrush();
    brush.SetSourceParameter(kBackdrop, backdrop);
    return brush;
}

}  // namespace bloom::frost
