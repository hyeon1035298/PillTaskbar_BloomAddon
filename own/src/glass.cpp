// SPDX-License-Identifier: GPL-3.0-only
#include "glass.h"

#include "bloom_effects.h"
#include "bloom_frost.h"
#include "compositor.h"

namespace own {

struct Glass::Parts {
    float haze = 1;
    wuc::Desktop::DesktopWindowTarget target{nullptr};
    wuc::SpriteVisual visual{nullptr};
    wuc::CompositionRoundedRectangleGeometry shape{nullptr};
};

Glass::Glass() : parts_(std::make_unique<Parts>()) {}
Glass::~Glass() = default;

std::unique_ptr<Glass> Glass::Behind(HWND window, const bloom::Look& look, int blur) {
    if (!bloom::SystemAllowsGlass() || !AllowBackdrop(window)) return nullptr;
    try {
        std::unique_ptr<Glass> glass(new Glass);
        Parts& p = *glass->parts_;
        wuc::Compositor& compositor = TheCompositor();
        p.target = TargetOf(window);
        p.visual = compositor.CreateSpriteVisual();
        p.visual.RelativeSizeAdjustment({1, 1});
        if (!glass->Apply(look, blur, 1)) return nullptr;
        p.shape = compositor.CreateRoundedRectangleGeometry();
        p.visual.Clip(compositor.CreateGeometricClip(p.shape));
        p.target.Root(p.visual);
        return glass;
    } catch (const winrt::hresult_error&) {
        return nullptr;
    }
}

bool Glass::Apply(const bloom::Look& look, int blur, float opacity) {
    try {
        auto& p = *parts_;
        auto& compositor = TheCompositor();
        auto backdrop = compositor.CreateHostBackdropBrush();
        try {
            p.visual.Brush(bloom::frost::MakeBrush(compositor, backdrop, look.frost, float(blur)));
        } catch (const winrt::hresult_error&) {
            if (!blur) throw;
            // Some drivers support the host backdrop and frost but not the extra blur.
            p.visual.Brush(bloom::frost::MakeBrush(compositor, backdrop, look.frost));
        }
        p.haze = look.haze;
        Opacity(opacity);
        return true;
    } catch (const winrt::hresult_error&) {
        return false;
    }
}

void Glass::Opacity(float opacity) {
    parts_->visual.Opacity(parts_->haze * opacity);
}

void Glass::Shape(int width, int height, float radius, POINT source) {
    parts_->shape.Offset({-float(source.x), -float(source.y)});
    parts_->shape.Size({float(width), float(height)});
    parts_->shape.CornerRadius({radius, radius});
}

}  // namespace own
