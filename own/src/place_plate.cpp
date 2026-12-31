// SPDX-License-Identifier: GPL-3.0-only
#include "place_plate.h"

#include <shellscalingapi.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>
#include <vector>

#include "bloom_effects.h"
#include "bloom_look.h"
#include "bloom_motion.h"
#include "compositor.h"
#include "sheet.h"

namespace own {

namespace {

using winrt::Windows::Foundation::Numerics::float2;

// DIPs: how far the plate keeps from the edges of its place, its corners and its line.
constexpr float kApart = 8, kCorner = 12, kLine = 1;
// Off-white shares, without the blur behind it as well, and a dark line round it that a white page needs.
constexpr double kFill = .16, kFillAlone = .3, kEdge = .5, kShade = .3;

winrt::Windows::UI::Color Colour(uint32_t c) {
    return {uint8_t(c >> 24), uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)};
}

}  // namespace

struct PlacePlate::Parts {
    // The plate's own outline, or one that is larger by so many lines on each side.
    struct Outline {
        float grown;
        wuc::CompositionRoundedRectangleGeometry shape;
        wuc::CompositionSpriteShape drawn{nullptr};
    };

    // It outlives what is drawn on it.
    struct Window {
        HWND handle = MakeBackdrop();
        ~Window() {
            if (handle) DestroyWindow(handle);
        }
    } window;
    HMONITOR monitor = nullptr;
    wuc::Desktop::DesktopWindowTarget target{nullptr};
    wuc::ContainerVisual all{nullptr};
    std::vector<Outline> outlines;

    Parts() : target(TargetOf(window.handle)), all(TheCompositor().CreateContainerVisual()) {
        auto& compositor = TheCompositor();
        all.RelativeSizeAdjustment({1, 1});
        const bool glass = bloom::SystemAllowsGlass() && AllowBackdrop(window.handle);
        if (glass) {
            auto& outline = outlines.emplace_back(0.f, compositor.CreateRoundedRectangleGeometry());
            auto behind = compositor.CreateSpriteVisual();
            behind.RelativeSizeAdjustment({1, 1});
            behind.Brush(compositor.CreateHostBackdropBrush());
            behind.Clip(compositor.CreateGeometricClip(outline.shape));
            all.Children().InsertAtTop(behind);
        }
        auto plate = compositor.CreateShapeVisual();
        plate.RelativeSizeAdjustment({1, 1});
        // A line runs along its outline, half in and half out.
        for (const auto& [grown, ink, share] :
             {std::tuple{.5f, bloom::kDarkInk, kShade},
              std::tuple{-.5f, bloom::kOffWhite, bloom::HighContrast() ? 1 : kEdge}}) {
            auto& outline = outlines.emplace_back(grown, compositor.CreateRoundedRectangleGeometry());
            outline.drawn = compositor.CreateSpriteShape(outline.shape);
            outline.drawn.StrokeBrush(compositor.CreateColorBrush(Colour(bloom::Faded(ink, share))));
            plate.Shapes().Append(outline.drawn);
        }
        outlines.back().drawn.FillBrush(
            compositor.CreateColorBrush(Colour(bloom::Faded(bloom::kOffWhite, glass ? kFill : kFillAlone))));
        all.Children().InsertAtTop(plate);
        target.Root(all);
    }

    // Pixels from the corner of the screen.
    void Go(const RECT& to, float scale, bool glides) {
        const float line = std::max(1.f, std::round(kLine * scale));
        for (auto& [grown, shape, drawn] : outlines) {
            const float out = grown * line, apart = kApart * scale - out, corner = kCorner * scale + out;
            if (drawn) drawn.StrokeThickness(line);
            shape.CornerRadius({corner, corner});
            Set(shape, L"Offset", {float(to.left) + apart, float(to.top) + apart}, glides);
            Set(shape, L"Size", {float(to.right - to.left) - 2 * apart, float(to.bottom - to.top) - 2 * apart}, glides);
        }
    }

    static void Set(const wuc::CompositionRoundedRectangleGeometry& shape, PCWSTR what, float2 value, bool glides) {
        auto way = shape.Compositor().CreateVector2KeyFrameAnimation();
        way.InsertKeyFrame(1, value, Ease(shape.Compositor()));
        way.Duration(std::chrono::milliseconds(glides ? bloom::motion::kQuickMs : 1));
        shape.StartAnimation(what, way);
    }

    void Appear() {
        auto way = all.Compositor().CreateScalarKeyFrameAnimation();
        way.InsertKeyFrame(0, 0);
        way.InsertKeyFrame(1, 1, Ease(all.Compositor()));
        way.Duration(std::chrono::milliseconds(bloom::motion::kQuickMs));
        all.StartAnimation(L"Opacity", way);
    }

    static wuc::CompositionEasingFunction Ease(const wuc::Compositor& compositor) {
        const auto& ease = bloom::motion::kEase;
        return compositor.CreateCubicBezierEasingFunction({ease.x1, ease.y1}, {ease.x2, ease.y2});
    }
};

PlacePlate::PlacePlate() {
    try {
        parts_ = std::make_unique<Parts>();
    } catch (const winrt::hresult_error&) {
    }
}

PlacePlate::~PlacePlate() = default;

void PlacePlate::Show(HMONITOR monitor, const RECT& place) {
    MONITORINFO info{sizeof(info)};
    if (!parts_ || !GetMonitorInfoW(monitor, &info)) return;
    const RECT& screen = info.rcMonitor;
    const bool here = std::exchange(parts_->monitor, monitor) == monitor;
    UINT dpi = USER_DEFAULT_SCREEN_DPI, unused;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &unused);
    RECT to = place;
    OffsetRect(&to, -screen.left, -screen.top);
    try {
        parts_->Go(to, float(dpi) / USER_DEFAULT_SCREEN_DPI, here && bloom::Moves());
        if (here) return;
        // Above the other windows, but below the bar, the held icon and whatever else stays on top.
        SetWindowPos(parts_->window.handle, HWND_NOTOPMOST, screen.left, screen.top, screen.right - screen.left,
                     screen.bottom - screen.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (bloom::Fades()) parts_->Appear();
    } catch (const winrt::hresult_error&) {
    }
}

}  // namespace own
