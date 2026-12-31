// SPDX-License-Identifier: GPL-3.0-only
// The parts of an add-on's XAML window in the looks of Bloom's themes: the bubble of glass, its head, the groups under
// it, rows, buttons, a segmented choice, a switch, a number field, a slider, the gauges of a level, a
// question. All are drawn from a Look and its Tones (bloom_look.h), so one page builder serves every theme.
//
// What is pressed is one of XAML's own controls under a plate of the look, so Tab, Space, Enter and the arrows work and
// a screen reader knows what it is. A press by the pointer leaves the focus where it was.
//
//   namespace ui = bloom::ui;
//   ui::Handlers g_keep;                                       // what the open page has to let go of
//   const bloom::Look& look = bloom::LookFor(style, dark);
//   auto frame = ui::VStack(0);
//   auto on = ui::Switch(g_keep, look, tones, true, [](bool v) { TurnOn(v); });
//   frame.Children().Append(ui::Head(look, ui::HeadPiece(look, icon), L"Name", {on}));
//   ui::Bar bar = ui::MakeRuler(look, tones.accent);
//   bar.Set(0.81);
//   auto page = ui::Groups(look, {{.content = bar.root}});
//   double width = look.size.window;
//   frame.Children().Append(ui::FitRoom(look, page, ui::Inner(look, width), ui::PageRoom(look, room)));
//   auto flyout = ui::BareFlyout(ui::Bubble(look, glass, width, frame));
//
// Unloading. The code behind an event handler is the add-on's DLL, so every handler has to be gone before that DLL is:
// each part that listens takes the add-on's Handlers and puts its revokers there. Clear the list when the page is
// rebuilt and when the window closes, after the event that asked for it has finished (a handler must not take itself
// away). Nothing else here outlives a page: there are no timers, no threads, no composition objects and no brushes of
// this code's own, only elements and pictures that belong to XAML. FlyoutRule has a window and a class: Stop it.
//
// `look` must be one of LookFor's, whose tables live as long as the DLL; Tones are copied where they are needed.
#pragma once

#include <windows.h>

#include <dwmapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// winbase.h's macro would rename a method of Windows.UI.Xaml.Media.Animation.
#undef GetCurrentTime

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Documents.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Interop.h>
#include <winrt/Windows.UI.Xaml.Markup.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.h>

#include "bloom_language.h"
#include "bloom_look.h"
#include "bloom_motion.h"
#include "dew_shade.h"
#include "window_class.h"

namespace bloom::ui {

namespace wf = winrt::Windows::Foundation;
namespace wux = winrt::Windows::UI::Xaml;
namespace wuxc = winrt::Windows::UI::Xaml::Controls;
namespace wuxm = winrt::Windows::UI::Xaml::Media;
namespace wuxs = winrt::Windows::UI::Xaml::Shapes;

// ---- handlers -------------------------------------------------------------------------------------------------------

// The revokers of the open page's event handlers. A handler that holds its own element would keep it alive for good,
// and one left behind would call into a DLL that is gone.
struct Handlers : std::vector<std::shared_ptr<void>> {
    wux::Style plain{nullptr}, levelLine{nullptr};  // those of the page's controls, read once a page

    void clear() {
        std::vector<std::shared_ptr<void>>::clear();
        plain = levelLine = nullptr;
    }
};

template <class R>
void Keep(Handlers& keep, R&& revoker) {
    keep.push_back(std::make_shared<std::decay_t<R>>(std::forward<R>(revoker)));
}

// Calls `changed` when a property of `e` did.
template <class F>
void OnProperty(Handlers& keep, const wux::DependencyObject& e, const wux::DependencyProperty& property, F&& changed) {
    struct Watch {
        winrt::weak_ref<wux::DependencyObject> on;
        wux::DependencyProperty property;
        int64_t token;
        ~Watch() {
            if (auto e = on.get()) e.UnregisterPropertyChangedCallback(property, token);
        }
    };
    int64_t token = e.RegisterPropertyChangedCallback(
        property, [changed = std::forward<F>(changed)](auto&&, auto&&) { changed(); });
    keep.push_back(
        std::shared_ptr<void>(new Watch{e, property, token}, [](void* w) { delete static_cast<Watch*>(w); }));
}

// A pointer's event of `e`, also when the control it is, or one in it, has taken it for itself.
template <class F>
void OnPointer(Handlers& keep, const wux::UIElement& e, const wux::RoutedEvent& event, F&& action) {
    struct Watch {
        winrt::weak_ref<wux::UIElement> on;
        wux::RoutedEvent event;
        wf::IInspectable handler;
        ~Watch() {
            if (auto e = on.get()) e.RemoveHandler(event, handler);
        }
    };
    auto handler = winrt::box_value(wux::Input::PointerEventHandler(
        [action = std::forward<F>(action)](auto&&, wux::Input::PointerRoutedEventArgs const& args) { action(args); }));
    e.AddHandler(event, handler, true);
    keep.push_back(std::shared_ptr<void>(new Watch{e, event, handler}, [](void* w) { delete static_cast<Watch*>(w); }));
}

// A control takes its click itself; anything else is tapped.
template <class E, class F>
void OnClick(Handlers& keep, const E& e, F&& action) {
    if constexpr (std::is_convertible_v<const E&, wuxc::Primitives::ButtonBase>) {
        wuxc::Primitives::ButtonBase button = e;
        Keep(keep, button.Click(winrt::auto_revoke, [action = std::forward<F>(action)](auto&&, auto&&) { action(); }));
        // what it lies on may be pressed too, and is not meant
        Keep(keep, button.Tapped(winrt::auto_revoke,
                                 [](auto&&, wux::Input::TappedRoutedEventArgs const& args) { args.Handled(true); }));
        return;
    } else {
        Keep(keep, e.Tapped(winrt::auto_revoke,
                            [action = std::forward<F>(action)](auto&&, wux::Input::TappedRoutedEventArgs const& args) {
                                args.Handled(true);
                                action();
                            }));
    }
}

template <class E, class In, class Out>
void OnHover(Handlers& keep, const E& e, In&& enter, Out&& leave) {
    Keep(keep, e.PointerEntered(winrt::auto_revoke, [enter = std::forward<In>(enter)](auto&&, auto&&) { enter(); }));
    Keep(keep, e.PointerExited(winrt::auto_revoke, [leave = std::forward<Out>(leave)](auto&&, auto&&) { leave(); }));
}

// ---- brushes and boxes ----------------------------------------------------------------------------------------------

inline winrt::Windows::UI::Color ColorOf(uint32_t argb) {
    return {BYTE(argb >> 24), BYTE(argb >> 16), BYTE(argb >> 8), BYTE(argb)};
}

inline wuxm::SolidColorBrush Brush(uint32_t argb) {
    return wuxm::SolidColorBrush(ColorOf(argb));
}

// A brush that runs down an element, or `across` it from the left, through `stops`: where (0 to 1) and the colour
// there.
inline wuxm::LinearGradientBrush Gradient(const std::vector<std::pair<double, uint32_t>>& stops, bool across = false) {
    wuxm::LinearGradientBrush brush;
    brush.StartPoint({0, 0});
    brush.EndPoint(across ? wf::Point{1, 0} : wf::Point{0, 1});
    for (auto [at, argb] : stops) {
        wuxm::GradientStop stop;
        stop.Offset(at);
        stop.Color(ColorOf(argb));
        brush.GradientStops().Append(stop);
    }
    return brush;
}

inline wuxm::Brush Brush(const std::vector<Rim>& stops) {
    if (std::ranges::all_of(stops, [&](const Rim& r) { return r.colour == stops[0].colour; }))
        return Brush(stops[0].colour);
    std::vector<std::pair<double, uint32_t>> down;
    for (auto& stop : stops) down.emplace_back(stop.at, stop.colour);
    return Gradient(down);
}

inline wuxm::Brush Brush(Fill fill) {
    if (fill.top == fill.bottom) return Brush(fill.top);
    return Gradient({{0, fill.top}, {1, fill.bottom}});
}

inline wux::CornerRadius Round(double radius) {
    return {radius, radius, radius, radius};
}

// A Thickness or CornerRadius boxed by XAML itself. box_value boxes these structs in the add-on's DLL, and a style or a
// resource dictionary that keeps the box would release it after that DLL is unloaded.
inline wf::IInspectable XamlBox(wux::Thickness t) {
    wuxc::Border b;
    b.Padding(t);
    return b.GetValue(wuxc::Border::PaddingProperty());
}
inline wf::IInspectable XamlBox(wux::CornerRadius r) {
    wuxc::Border b;
    b.CornerRadius(r);
    return b.GetValue(wuxc::Border::CornerRadiusProperty());
}

inline wuxc::Border Box(double radius, uint32_t background) {
    wuxc::Border b;
    b.CornerRadius(Round(radius));
    b.Background(Brush(background));
    return b;
}

inline wuxc::StackPanel HStack(double spacing) {
    wuxc::StackPanel s;
    s.Orientation(wuxc::Orientation::Horizontal);
    s.Spacing(spacing);
    return s;
}

inline wuxc::StackPanel VStack(double spacing) {
    wuxc::StackPanel s;
    s.Spacing(spacing);
    return s;
}

// Columns: > 0 pixels, 0 as wide as what is in them, < 0 a share of the rest.
inline wuxc::Grid Columns(std::initializer_list<double> widths, double spacing) {
    wuxc::Grid g;
    g.ColumnSpacing(spacing);
    for (double w : widths) {
        wuxc::ColumnDefinition col;
        col.Width(w > 0    ? wux::GridLength{w, wux::GridUnitType::Pixel}
                  : w == 0 ? wux::GridLengthHelper::Auto()
                           : wux::GridLength{-w, wux::GridUnitType::Star});
        g.ColumnDefinitions().Append(col);
    }
    return g;
}

template <class E>
E InColumn(E e, int column) {
    wuxc::Grid::SetColumn(e, column);
    return e;
}

// The words shown while the pointer rests on `e`, which a screen reader reads as its name.
inline void SetTip(const wux::FrameworkElement& e, const std::wstring& words) {
    wuxc::ToolTipService::SetToolTip(e, winrt::box_value(words));
    wux::Automation::AutomationProperties::SetName(e, words);
}

// The same as a small card of the look: `words` beside the pointer, and what a screen reader calls `e`.
inline void SetTip(const Look& look, const wux::FrameworkElement& e, const std::wstring& words);

// ---- words ----------------------------------------------------------------------------------------------------------

inline constexpr PCWSTR kFont = L"Segoe UI, Malgun Gothic";  // Bloom's own pair, for Korean and English

// Segoe UI's line is this much of its size tall, and its letters stand this much of it above the line's bottom.
inline constexpr double kLineShare = 1.33, kDescentShare = 0.251;

// The weight of `t`, 600 for a title or a chosen thing. Malgun Gothic has no semibold and XAML takes its regular for
// 600; with its bold beside Segoe UI's semibold, Hangul stands out as much as Latin does.
inline void Weigh(const wuxc::TextBlock& t, int weight) {
    bool strong = weight == 600;
    t.FontFamily(wuxm::FontFamily(FontList(strong ? L"Segoe UI Semibold" : L"Segoe UI")));
    t.FontWeight({uint16_t(strong ? 700 : weight)});
}

inline wuxc::TextBlock Text(const std::wstring& words, double size, uint32_t ink, int weight = 400) {
    wuxc::TextBlock t;
    t.Text(words);
    Weigh(t, weight);
    t.FontSize(size);
    t.Foreground(Brush(ink));
    t.TextTrimming(wux::TextTrimming::CharacterEllipsis);
    t.VerticalAlignment(wux::VerticalAlignment::Center);
    return t;
}
inline wuxc::TextBlock Text(const std::wstring& words, const Type& type) {
    return Text(words, type.size, type.ink, type.weight);
}

// Words that break only between two words when they are wrapped. XAML breaks Hangul between any two syllables, which
// leaves single ones on a line of their own; a word joiner (U+2060) holds them together. Wrapped does this itself, and
// what is set in its text later goes through here.
inline std::wstring Unbroken(const std::wstring& words) {
    auto hangul = [](wchar_t c) { return c >= 0xAC00 && c <= 0xD7A3; };
    std::wstring joined;
    for (wchar_t c : words) {
        if (!joined.empty() && hangul(joined.back()) && (hangul(c) || c == L'.' || c == L',')) joined += L'\x2060';
        joined += c;
    }
    return joined;
}

inline wuxc::TextBlock Wrapped(const std::wstring& words, double size, uint32_t ink) {
    auto t = Text(Unbroken(words), size, ink);
    t.TextWrapping(wux::TextWrapping::Wrap);
    t.TextTrimming(wux::TextTrimming::None);
    return t;
}
inline wuxc::TextBlock Wrapped(const std::wstring& words, const Type& type) {
    return Wrapped(words, type.size, type.ink);
}

// A page's large figure: digits all as wide as each other, set a little tighter, in a line only as tall as `size`.
inline wuxc::TextBlock Figure(const std::wstring& words, double size, uint32_t ink, int weight) {
    auto t = Text(words, size, ink, weight);
    t.TextTrimming(wux::TextTrimming::None);
    t.CharacterSpacing(-20);
    wux::Documents::Typography::SetNumeralAlignment(t, wux::FontNumeralAlignment::Tabular);
    double over = (kLineShare - 1) * size / 2;
    // the room before a large digit is part of it: its stem is to stand where the words over and under it begin
    double hang = size >= 26 ? size * 0.05 : 0;
    t.Margin({-hang, -over, 0, -over});
    return t;
}
inline wuxc::TextBlock Figure(const std::wstring& words, const Type& type) {
    return Figure(words, type.size, type.ink, type.weight);
}

// Small words beside a Figure of the size `figure` in the same row, on its line.
inline wuxc::TextBlock Unit(const std::wstring& words, const Type& type, double figure) {
    auto t = Text(words, type);
    t.VerticalAlignment(wux::VerticalAlignment::Bottom);
    double line = (kDescentShare - (kLineShare - 1) / 2) * figure;
    t.Margin({0, 0, 0, line - kDescentShare * type.size});
    return t;
}

// A glyph from Segoe Fluent Icons (Segoe MDL2 Assets on older systems).
inline wuxc::TextBlock Glyph(const std::wstring& glyph, double size, uint32_t ink) {
    wuxc::TextBlock t;
    t.Text(glyph);
    t.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons, Segoe MDL2 Assets"));
    t.FontSize(size);
    t.Foreground(Brush(ink));
    t.VerticalAlignment(wux::VerticalAlignment::Center);
    t.HorizontalAlignment(wux::HorizontalAlignment::Center);
    return t;
}

inline wuxm::Brush HeldGlass(const Look& look);
inline void AllowHostBackdrop();

// Standalone XAML windows share one UI thread. A tip may outlive the appearance its control was made with.
inline const Look& (*tipLook)(bool dark);
inline winrt::weak_ref<wuxc::ToolTip> openTip;
inline bool tipDark, tipGlass;

inline void RefreshTip(bool glass) {
    tipGlass = glass;
    auto tip = openTip.get();
    if (!tip || !tip.IsOpen()) return;
    auto& look = tipLook(tipDark);
    if (!glass) return tip.Background(Brush(look.tip));
    AllowHostBackdrop();
    auto brush = HeldGlass(look).as<wuxm::AcrylicBrush>();
    const auto tint = At(look.panel, 0.5);
    brush.TintColor(ColorOf(tint | 0xFF000000));
    brush.TintOpacity((tint >> 24) / 255.0);
    tip.Background(brush);
}

inline void SetTip(const Look& look, const wux::FrameworkElement& e, const std::wstring& words) {
    auto text = Text(words, 12.5, look.text);
    text.TextWrapping(wux::TextWrapping::Wrap);
    text.TextTrimming(wux::TextTrimming::None);
    wuxc::ToolTip tip;
    tip.Content(text);
    tip.Background(Brush(look.tip));
    if (tipLook)
        tip.Loaded([dark = look.dark](const auto& sender, auto&&) {
            openTip = winrt::make_weak(sender.template as<wuxc::ToolTip>());
            tipDark = dark;
            RefreshTip(tipGlass);
        });
    tip.BorderBrush(Brush(look.tipLine));
    tip.BorderThickness({1, 1, 1, 1});
    tip.CornerRadius(Round(Corner(look, look.size.iconButton)));
    tip.Padding({10, 5, 10, 6});
    wuxc::ToolTipService::SetToolTip(e, tip);
    wux::Automation::AutomationProperties::SetName(e, words);
}

// ---- movement -------------------------------------------------------------------------------------------------------

namespace impl {

using Frames = wuxm::Animation::DoubleAnimationUsingKeyFrames;

inline wux::Media::Animation::KeyTime At(double seconds) {
    return wuxm::Animation::KeyTimeHelper::FromTimeSpan(
        std::chrono::duration_cast<wf::TimeSpan>(std::chrono::duration<double>(seconds)));
}

// One property of something, and how it moves.
struct Part {
    wuxm::Animation::Timeline move;
    wux::DependencyObject target;
    PCWSTR property;
};

// Moves the parts together. Each property has its own value again when that is over.
inline wuxm::Animation::Storyboard Run(std::initializer_list<Part> parts) {
    namespace anim = wuxm::Animation;
    anim::Storyboard story;
    for (auto& [move, target, property] : parts) {
        move.FillBehavior(anim::FillBehavior::Stop);
        anim::Storyboard::SetTarget(move, target);
        anim::Storyboard::SetTargetProperty(move, property);
        story.Children().Append(move);
    }
    story.Begin();
    story.SeekAlignedToLastTick({});  // else one frame shows the new value before it starts
    return story;
}
inline wuxm::Animation::Storyboard Run(const wuxm::Animation::Timeline& move,
                                       const wux::DependencyObject& target,
                                       PCWSTR property) {
    return Run({Part{move, target, property}});
}

inline wuxm::Animation::KeySpline Spline(const motion::Curve& curve) {
    wuxm::Animation::KeySpline spline;
    spline.ControlPoint1({curve.x1, curve.y1});
    spline.ControlPoint2({curve.x2, curve.y2});
    return spline;
}

// From one value to another in `ms` along a curve of bloom::motion's.
inline Frames Curved(double from, double to, int ms, const motion::Curve& curve) {
    Frames move;
    wuxm::Animation::DiscreteDoubleKeyFrame first;
    first.KeyTime(At(0));
    first.Value(from);
    move.KeyFrames().Append(first);
    wuxm::Animation::SplineDoubleKeyFrame last;
    last.KeyTime(At(ms / 1000.0));
    last.Value(to);
    last.KeySpline(Spline(curve));
    move.KeyFrames().Append(last);
    move.EnableDependentAnimation(true);
    return move;
}

// The same for a colour.
inline wuxm::Animation::ColorAnimationUsingKeyFrames Curved(winrt::Windows::UI::Color from,
                                                            winrt::Windows::UI::Color to,
                                                            int ms,
                                                            const motion::Curve& curve) {
    wuxm::Animation::ColorAnimationUsingKeyFrames move;
    wuxm::Animation::DiscreteColorKeyFrame first;
    first.KeyTime(At(0));
    first.Value(from);
    move.KeyFrames().Append(first);
    wuxm::Animation::SplineColorKeyFrame last;
    last.KeyTime(At(ms / 1000.0));
    last.Value(to);
    last.KeySpline(Spline(curve));
    move.KeyFrames().Append(last);
    move.EnableDependentAnimation(true);
    return move;
}

}  // namespace impl

// Lets `property` of `target`, which already has its new value, come there from `from` on a spring at rest (`pull`: one
// of bloom::motion's). When it is over the property has its own value again, so nothing is left behind. There at once
// while nothing may move, and then there is no storyboard to have.
inline wuxm::Animation::Storyboard Glide(const wux::DependencyObject& target,
                                         PCWSTR property,
                                         double from,
                                         double to,
                                         double pull = motion::kPlace) {
    namespace anim = wuxm::Animation;
    if (std::abs(from - to) < 1e-6 || !Moves()) return nullptr;
    impl::Frames move;
    anim::DiscreteDoubleKeyFrame first;
    first.KeyTime(impl::At(0));
    first.Value(from);
    move.KeyFrames().Append(first);
    // the spring's curve in pieces, each a Bezier curve with the same slope at both of its ends
    double before = 0;
    auto done = [](double pulled) { return 1 - (1 + pulled) * std::exp(-pulled); };
    auto slope = [](double pulled) { return pulled * std::exp(-pulled); };
    for (double pulled : {1.0, 2.5, 5.0, 7.0, motion::kRest}) {
        double way = done(pulled) - done(before), third = (pulled - before) / 3 / way;
        anim::KeySpline spline;
        spline.ControlPoint1({1 / 3.0f, float(std::min(slope(before) * third, 1.0))});
        spline.ControlPoint2({2 / 3.0f, float(std::max(1 - slope(pulled) * third, 0.0))});
        anim::SplineDoubleKeyFrame piece;
        piece.KeySpline(spline);
        piece.KeyTime(impl::At(pulled / pull));
        piece.Value(pulled == motion::kRest ? to : from + (to - from) * done(pulled));
        move.KeyFrames().Append(piece);
        before = pulled;
    }
    move.EnableDependentAnimation(true);
    return impl::Run(move, target, property);
}

// The same in `ms`, fast at first and at rest at the end. `fade`: it changes only how much of something is seen.
inline void EaseOut(const wux::DependencyObject& target,
                    PCWSTR property,
                    double from,
                    double to,
                    int ms,
                    bool fade = false) {
    namespace anim = wuxm::Animation;
    if (std::abs(from - to) < 1e-6 || !(fade ? Fades() : Moves())) return;
    anim::DoubleAnimation move;
    move.From(from);
    move.To(to);
    move.Duration(wux::DurationHelper::FromTimeSpan(std::chrono::milliseconds(ms)));
    anim::CubicEase ease;
    ease.EasingMode(anim::EasingMode::EaseOut);
    move.EasingFunction(ease);
    move.EnableDependentAnimation(true);
    impl::Run(move, target, property);
}

// Where something is seen that glides: another move of it starts there and ends the one before.
class Trail {
public:
    // How far off its place it is now.
    double Off() const {
        double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began_).count();
        return moves_ ? off_ * motion::Left(pull_ * seconds) : 0;
    }

    // Ends the move there is: what it moved is at its place.
    void Stop() {
        for (auto& story : stories_) story.Stop();
        stories_.clear();
        moves_ = false;
    }

    // Begins another, `off` its place now; Along says what goes with it.
    void Start(double off, double pull) {
        Stop();
        moves_ = Moves();
        off_ = off, pull_ = pull, began_ = std::chrono::steady_clock::now();
    }

    // `target`'s own value of `property` is its place, 0; it is `off` that now.
    void Glide(const wux::DependencyObject& target, PCWSTR property, double off, double pull) {
        Start(off, pull);
        Along(target, property, off, 0);
    }

    // Another property that changes with it in the same time.
    void Along(const wux::DependencyObject& target, PCWSTR property, double from, double to) {
        if (auto story = ui::Glide(target, property, from, to, pull_)) stories_.push_back(story);
    }

private:
    std::vector<wuxm::Animation::Storyboard> stories_;
    bool moves_ = false;
    double off_ = 0, pull_ = motion::kPlace;
    std::chrono::steady_clock::time_point began_{};
};

namespace impl {

// How far something is on its way, by the time its picture has taken.
class Clock {
public:
    void Start(int lasts) { lasts_ = lasts, began_ = std::chrono::steady_clock::now(); }
    double Ms() const {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began_).count();
    }
    bool Runs() const { return Ms() < lasts_; }
    double Part() const { return Runs() ? Ms() / lasts_ : 1; }

private:
    int lasts_ = 0;
    std::chrono::steady_clock::time_point began_{};
};

// A plate that is held down is a little smaller round its middle. It goes there, and back, from the size it is seen in.
class Press {
public:
    explicit Press(const wux::UIElement& plate) {
        plate.RenderTransformOrigin({0.5f, 0.5f});
        plate.RenderTransform(scale_);
    }

    void Hold(bool down) {
        const bool moves = Moves();
        const double from = from_ + (to_ - from_) * motion::Eased(motion::kEase, clock_.Part());
        const double to = down && moves ? motion::kPressScale : 1;
        if (to == to_) return;
        if (story_) story_.Stop();
        story_ = nullptr;
        from_ = from, to_ = to;
        clock_.Start(moves ? motion::kPressMs : 0);
        scale_.ScaleX(to);
        scale_.ScaleY(to);
        if (!moves) return;
        story_ = Run({{Curved(from, to, motion::kPressMs, motion::kEase), scale_, L"ScaleX"},
                      {Curved(from, to, motion::kPressMs, motion::kEase), scale_, L"ScaleY"}});
    }

private:
    wuxm::ScaleTransform scale_;
    wuxm::Animation::Storyboard story_{nullptr};
    double from_ = 1, to_ = 1;
    Clock clock_;
};

// A flat brush that comes to another colour from the one it is seen in.
class Tint {
public:
    explicit Tint(uint32_t colour) : brush_(Brush(colour)), from_(colour), to_(colour) {}

    const wuxm::SolidColorBrush& Ink() const { return brush_; }

    void Go(uint32_t to, bool soft) {
        if (to == to_) return;
        const uint32_t from = bloom::At(Fill{from_, to_}, motion::Eased(motion::kFill, clock_.Part()));
        if (story_) story_.Stop();
        story_ = nullptr;
        soft = soft && Fades();
        from_ = from, to_ = to;
        clock_.Start(soft ? motion::kFillMs : 0);
        brush_.Color(ColorOf(to));
        if (soft) story_ = Run(Curved(ColorOf(from), ColorOf(to), motion::kFillMs, motion::kFill), brush_, L"Color");
    }

private:
    wuxm::SolidColorBrush brush_;
    wuxm::Animation::Storyboard story_{nullptr};
    uint32_t from_, to_;
    Clock clock_;
};

// What lies along a line and moves on it, both its edges at a pace of their own. It stands after a spacer, and the two
// widths change together in the layout: so its corners stay round however long it is, and its edges never part.
class Runner {
public:
    using Way = motion::Extent (*)(const motion::Extent& from, const motion::Extent& to, double ms);

    explicit Runner(const wux::FrameworkElement& piece) : piece_(piece) {
        row_ = HStack(0);
        row_.HorizontalAlignment(wux::HorizontalAlignment::Left);
        row_.VerticalAlignment(wux::VerticalAlignment::Center);
        row_.IsHitTestVisible(false);
        room_.Width(0);
        piece_.Width(0);
        row_.Children().Append(room_);
        row_.Children().Append(piece_);
    }

    const wuxc::StackPanel& Root() const { return row_; }

    // To `to` in `lasts` ms along `way`, from where it is seen; `lasts` 0: there at once.
    void Go(const motion::Extent& to, int lasts, Way way) {
        if (to == to_) return;
        const motion::Extent from = clock_.Runs() ? way_(from_, to_, clock_.Ms()) : to_;
        if (story_) story_.Stop();
        story_ = nullptr;
        const bool moves = lasts > 0 && Moves();
        from_ = from, to_ = to, way_ = way;
        clock_.Start(moves ? lasts : 0);
        room_.Width(to.left);
        piece_.Width(to.width);
        if (!moves) return;
        Frames left, width;
        constexpr int kEvery = 10;  // ms from one point of the way to the next; between two it is as good as straight
        for (int ms = 0; ms < lasts + kEvery; ms += kEvery) {
            const int then = std::min(ms, lasts);
            const motion::Extent at = then < lasts ? way(from, to, then) : to;
            for (auto [frames, value] : {std::pair{left, at.left}, {width, at.width}}) {
                wuxm::Animation::LinearDoubleKeyFrame point;
                point.KeyTime(At(then / 1000.0));
                point.Value(value);
                frames.KeyFrames().Append(point);
            }
        }
        left.EnableDependentAnimation(true);
        width.EnableDependentAnimation(true);
        story_ = Run({{left, room_, L"Width"}, {width, piece_, L"Width"}});
    }

private:
    wuxc::StackPanel row_{nullptr};
    wuxc::Border room_;
    wux::FrameworkElement piece_;
    wuxm::Animation::Storyboard story_{nullptr};
    motion::Extent from_, to_;
    Way way_ = nullptr;
    Clock clock_;
};

}  // namespace impl

// ---- plates: a Surface of the look as an element --------------------------------------------------------------------

namespace impl {

// How far a point is outside a box of half size `hx` by `hy` with round corners; negative inside it.
inline double Outside(double x, double y, double hx, double hy, double corner) {
    double qx = std::abs(x) - hx + corner, qy = std::abs(y) - hy + corner;
    return std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - corner;
}

// What a blur of the deviation `sigma` leaves of a shape `beyond` its edge.
inline double Left(double beyond, double sigma) {
    return 0.5 * std::erfc(beyond / (sigma * 1.4142135623730951));
}

// How much of a box, blurred by `sigma`, there is at a point. Corners smaller than the blur are lost in it, so it is
// the two pairs of blurred edges multiplied; larger ones keep their curve, as the blur of the distance to the box.
inline double Blurred(double x, double y, double hx, double hy, double corner, double sigma) {
    if (hx <= 0 || hy <= 0) return 0;
    if (corner >= sigma) return Left(Outside(x, y, hx, hy, corner), sigma);
    auto across = [&](double v, double half) {
        return Left(std::abs(v) - half, sigma) - Left(std::abs(v) + half, sigma);
    };
    return across(x, hx) * across(y, hy);
}

// The shadows round a box with round corners, as one picture that lies over the box's place and past it, clear where
// the box is. `width` and `height`: > 0 exactly that large; < 0 as large as its place, which
// is at least that large, so the picture's middle stretches. Null when there is nothing to draw.
inline wuxc::Image Shades(const Cast (&casts)[2], double corner, double width, double height) {
    constexpr double kReach = 1.25;  // of a blur: past that less than a hundredth of it is left
    constexpr int kWidestPage = 480;
    double side = 0, up = 0, below = 0;
    bool any = false;
    for (auto& c : casts) {
        if (!(c.colour >> 24)) continue;
        any = true;
        double reach = c.blur * kReach + c.spread;
        side = std::max(side, reach);
        up = std::max(up, reach - c.down);
        below = std::max(below, reach + c.down);
    }
    if (!any) return nullptr;
    int left = int(std::ceil(side)), top = int(std::ceil(up)), bottom = int(std::ceil(below));
    int w = int(std::lround(std::abs(width))), h = int(std::lround(std::abs(height)));
    // An Image asked for its height at a width answers in proportion to its picture. Where the place takes its height
    // from what is in it, a picture as wide as any page keeps the answer under what the content needs.
    int wide = height < 0 ? std::max(kWidestPage - w, 0) : 0;
    int cx = w + wide + 2 * left, cy = h + top + bottom, middle = left + w / 2;
    wuxm::Imaging::WriteableBitmap bitmap(cx, cy);
    auto* pixels = reinterpret_cast<uint32_t*>(bitmap.PixelBuffer().data());
    for (int py = 0; py < cy; py++) {
        for (int px = 0; px < cx; px++) {
            if (px > middle && px <= middle + wide) {
                pixels[py * cx + px] = pixels[py * cx + middle];
                continue;
            }
            double x = (px > middle ? px - wide : px) + 0.5 - left - w / 2.0, y = py + 0.5 - top - h / 2.0, out[4]{};
            double shown = std::clamp(Outside(x, y, w / 2.0, h / 2.0, corner) + 0.5, 0.0, 1.0);
            for (int i = shown > 0 ? 1 : -1; i >= 0; i--) {  // the first cast lies on top, as in CSS
                const Cast& c = casts[i];
                if (!(c.colour >> 24)) continue;
                double part = Blurred(x, y - c.down, w / 2.0 + c.spread, h / 2.0 + c.spread,
                                      std::max(corner + c.spread, 0.0), std::max(c.blur / 2.0, 0.01));
                double a = (c.colour >> 24) / 255.0 * part * shown;
                for (int k = 0; k < 3; k++) out[k] = out[k] * (1 - a) + a * (c.colour >> 8 * k & 0xFF);
                out[3] = out[3] * (1 - a) + a * 255;
            }
            uint32_t pixel = 0;
            for (int k = 0; k < 4; k++) pixel |= uint32_t(out[k] + 0.5) << 8 * k;
            pixels[py * cx + px] = pixel;
        }
    }
    bitmap.Invalidate();
    wuxc::Image image;
    image.Source(bitmap);
    image.Stretch(wuxm::Stretch::Fill);
    wux::Thickness slices{};
    if (width < 0) slices.Left = middle, slices.Right = cx - 1 - middle - wide;
    if (height < 0) slices.Top = top + h / 2, slices.Bottom = cy - 1 - slices.Top;
    if (width < 0 || height < 0) image.NineGrid(slices);
    image.Margin({-double(left), -double(top), -double(left), -double(bottom)});
    image.IsHitTestVisible(false);
    return image;
}

}  // namespace impl

// A Surface with round corners. What stands on it goes into `root`, over the plate; its shadows reach past `root` and
// take no room, so nothing round it may clip.
struct Plate {
    wuxc::Grid root{nullptr};
    wuxc::Border face{nullptr};  // the fill and the line inside its edge

    // Another fill under the same line.
    void Paint(Fill fill) const { face.Background(Brush(fill)); }
};

// `width` and `height`: > 0 exactly that large; < 0 as large as its place, which is at least that large.
inline Plate MakePlate(const Surface& s, double corner, double width, double height) {
    Plate p;
    p.root = wuxc::Grid();
    if (width > 0) p.root.Width(width);
    if (height > 0) p.root.Height(height);
    if (auto shades = impl::Shades(s.outside, corner, width, height)) p.root.Children().Append(shades);
    p.face = wuxc::Border();
    p.face.CornerRadius(Round(corner));
    p.face.BackgroundSizing(wuxc::BackgroundSizing::OuterBorderEdge);
    p.Paint(s.fill);
    if (s.Lined()) {
        p.face.BorderThickness({1, 1, 1, 1});
        p.face.BorderBrush(Brush(RimStops(s.rim, float(std::abs(height)), float(corner))));
    }
    p.root.Children().Append(p.face);
    return p;
}

// ---- what is pressed ------------------------------------------------------------------------------------------------

namespace impl {

inline constexpr PCWSTR kXaml = L"http://schemas.microsoft.com/winfx/2006/xaml/presentation";

// A control that draws nothing of its own but the ring of the keyboard's focus: its plate is its content.
inline wux::Style PlainStyle(Handlers& keep) {
    if (keep.plain) return keep.plain;
    std::wstring xaml = L"<Style xmlns=\"" + std::wstring(kXaml) + L"\" TargetType=\"ButtonBase\">";
    for (auto [name, value] :
         std::initializer_list<std::pair<PCWSTR, PCWSTR>>{{L"Background", L"Transparent"},
                                                          {L"BorderThickness", L"0"},
                                                          {L"Padding", L"0"},
                                                          {L"MinWidth", L"0"},
                                                          {L"MinHeight", L"0"},
                                                          {L"HorizontalAlignment", L"Stretch"},
                                                          {L"VerticalAlignment", L"Stretch"},
                                                          {L"HorizontalContentAlignment", L"Stretch"},
                                                          {L"VerticalContentAlignment", L"Stretch"}})
        xaml += std::wstring(L"<Setter Property=\"") + name + L"\" Value=\"" + value + L"\"/>";
    xaml +=
        L"<Setter Property=\"Template\"><Setter.Value><ControlTemplate TargetType=\"ButtonBase\">"
        L"<ContentPresenter Background=\"{TemplateBinding Background}\" Content=\"{TemplateBinding Content}\""
        L" HorizontalContentAlignment=\"Stretch\" VerticalContentAlignment=\"Stretch\"/>"
        L"</ControlTemplate></Setter.Value></Setter></Style>";
    return keep.plain = wux::Markup::XamlReader::Load(xaml).as<wux::Style>();
}

// The ring round what has the keyboard's focus, `past` it.
inline void FocusRing(const wuxc::Control& c, const Look& look, double corner, double past = 3) {
    constexpr double kThick = 2;
    c.UseSystemFocusVisuals(true);
    c.CornerRadius(Round(corner));
    c.FocusVisualPrimaryBrush(Brush(look.text));
    c.FocusVisualPrimaryThickness({kThick, kThick, kThick, kThick});
    c.FocusVisualSecondaryThickness({});
    c.FocusVisualMargin({-past, -past, -past, -past});
}

// A control of XAML's with `content` as all there is to see of it.
template <class C>
C Plain(Handlers& keep, const Look& look, const wux::UIElement& content, double corner) {
    C c;
    c.Style(PlainStyle(keep));
    c.AllowFocusOnInteraction(false);
    FocusRing(c, look, corner);
    c.Content(content);
    return c;
}

inline winrt::Windows::UI::Color Clear(uint32_t argb) {
    return ColorOf(argb & 0x00FFFFFF);
}

// The fill `to` on a plate that had `from`, going there while things may fade.
inline void FadeTo(const Plate& plate, Fill from, Fill to) {
    plate.Paint(to);
    if (from == to || !Fades()) return;
    auto go = [](const wux::DependencyObject& target, uint32_t was, uint32_t now) {
        // nothing is no colour: it is the other one, seen through
        Run(Curved(was >> 24 ? ColorOf(was) : Clear(now), now >> 24 ? ColorOf(now) : Clear(was), motion::kPressMs,
                   motion::kEase),
            target, L"Color");
    };
    auto brush = plate.face.Background();
    if (auto flat = brush.try_as<wuxm::SolidColorBrush>()) {
        go(flat, from.top, to.top);
    } else if (auto down = brush.try_as<wuxm::GradientBrush>()) {
        go(down.GradientStops().GetAt(0), from.top, to.top);
        go(down.GradientStops().GetAt(1), from.bottom, to.bottom);
    }
}

}  // namespace impl

using impl::FocusRing;  // for a control of the add-on's own

// The fills of what is pressed: at rest, under the pointer, and held down.
struct Fills {
    Fill rest, over, down;
};

// The plate of a control answers the pointer and the keys: its tone is there at once and goes softly, and while the
// pointer holds it down the plate, not what stands on it, is a little smaller. `lit` is told whether it is under the
// pointer or held.
inline void Answer(Handlers& keep,
                   const wuxc::Primitives::ButtonBase& control,
                   const Plate& plate,
                   std::function<Fills()> fills,
                   std::function<void(bool)> lit = {}) {
    struct State {
        Fill shown;
        impl::Press press;
    };
    auto state = std::make_shared<State>(State{fills().rest, impl::Press(plate.root)});
    auto look = [=, on = winrt::make_weak(control)] {
        auto c = on.get();
        if (!c) return;
        bool held = c.IsPressed(), over = held || c.IsPointerOver();
        Fills f = fills();
        Fill to = held ? f.down : over ? f.over : f.rest;
        if (over)
            plate.Paint(to);
        else if (state->shown != to)
            impl::FadeTo(plate, state->shown, to);
        state->shown = to;
        if (lit) lit(over);
        state->press.Hold(held && c.IsPointerOver());
    };
    OnProperty(keep, control, wuxc::Primitives::ButtonBase::IsPointerOverProperty(), look);
    OnProperty(keep, control, wuxc::Primitives::ButtonBase::IsPressedProperty(), look);
}

// ---- the window -----------------------------------------------------------------------------------------------------

// The clear room round the glass inside a Bubble: DewShade takes the glass to lie this far inside its element.
inline constexpr double kBubbleEdge = 1;

// The glass that holds what is behind it down, without the panel's tint (see the top of bloom_look.h).
inline wuxm::Brush HeldGlass(const Look& look) {
    wuxm::AcrylicBrush glass;
    glass.BackgroundSource(wuxm::AcrylicBackgroundSource::HostBackdrop);
    glass.TintColor(ColorOf(look.glass.grey));
    glass.TintOpacity(0);
    glass.TintLuminosityOpacity(look.glass.hold);
    glass.FallbackColor(ColorOf(look.glass.fallback));
    glass.Opacity(look.haze);
    return glass;
}

// The width a Bubble's element has for a panel `width` wide; also to resize it (Width).
inline double BubbleWidth(double width) {
    return width + 2 * kBubbleEdge;
}

// What a panel holds stands Sizes::padX from its sides: its head's words, and what lies on the look's regions, which
// reach that much further out as the words on them keep from their edge.
inline double Reach(const Look& look) {
    return look.size.padX - look.size.regionGap;
}
inline double Inner(const Look& look, double width) {
    return width - 2 * look.size.padX;
}

// What is left under the head of a window that may be `room` tall (FlyoutRoom).
inline double PageRoom(const Look& look, double room) {
    const Sizes& z = look.size;
    return room - 2 * kBubbleEdge - z.overHead - z.head - z.underHead - z.regionGap;
}

// Draws the glass for the height the bubble has with what is in it now: the light along a panel's edge bends round its
// corners however tall it is. Call it when another page went into it.
inline void FitBubble(const Look& look, bool glass, const wuxc::Border& bubble) {
    double height = bubble.Height();
    if (std::isnan(height)) {
        bubble.Measure({float(bubble.Width()), INFINITY});
        height = bubble.DesiredSize().Height;
    }
    height -= 2 * kBubbleEdge;
    auto held = bubble.Child().as<wuxc::Grid>().Children().GetAt(0).as<wuxc::Border>();
    if (glass) {
        if (!held.Background()) held.Background(HeldGlass(look));
        auto brush = held.Background().as<wuxm::AcrylicBrush>();
        brush.TintColor(ColorOf(look.glass.grey));
        brush.TintLuminosityOpacity(look.glass.hold);
        brush.FallbackColor(ColorOf(look.glass.fallback));
        brush.Opacity(look.haze);
    } else if (held.Background())
        held.Background(nullptr);
    auto panel = held.Child().as<wuxc::Border>();
    panel.Background(Brush(glass ? look.panel : look.solid));
    panel.BorderBrush(Brush(RimStops(look, float(height), look.corner.panel)));
}

// Only the current XAML thread owns these popup windows.
inline void AllowHostBackdrop() {
    EachPopupWindow([](HWND window) {
        BOOL allow = TRUE;
        DwmSetWindowAttribute(window, 17 /* DWMWA_USE_HOSTBACKDROPBRUSH */, &allow, sizeof(allow));
    });
}

// The window of an add-on: the look's glass or its solid panel, the line inside its outline, and `content`, a head and
// what stands under it (FitRoom), within its margins. A flyout's content; its shadows are a DewShade's (ShadowInk,
// ShadowForm).
inline wuxc::Border Bubble(const Look& look, bool glass, double width, const wux::UIElement& content) {
    wuxc::Border held;
    held.CornerRadius(Round(look.corner.panel));
    wuxc::Border panel;
    panel.CornerRadius(Round(look.corner.panel));
    panel.BackgroundSizing(wuxc::BackgroundSizing::OuterBorderEdge);
    panel.BorderThickness({1, 1, 1, 1});
    held.Child(panel);
    wuxc::Border inside;
    inside.Padding({look.size.padX, look.size.overHead, look.size.padX, look.size.regionGap});
    inside.Child(content);
    wuxc::Grid both;
    both.Children().Append(held);
    both.Children().Append(inside);
    wuxc::Border root;
    root.Width(BubbleWidth(width));
    root.Padding({kBubbleEdge, kBubbleEdge, kBubbleEdge, kBubbleEdge});
    root.RequestedTheme(look.dark ? wux::ElementTheme::Dark : wux::ElementTheme::Light);
    root.Child(both);
#ifdef BLOOM_WIDGET
    // A new popup does not inherit a reused HWND's backdrop. Enable it when the content joins the
    // visual tree, before the first frame, rather than waiting for the flyout's Opened handler.
    root.Loaded([](auto&&, auto&&) { AllowHostBackdrop(); });
#endif
    FitBubble(look, glass, root);
    return root;
}

// Puts another page into a window: `build` takes what was in it out and the new one in. While the window is used with
// the keyboard its focus goes along, to the control of the same name or to the page's first.
inline void Repage(const wux::FrameworkElement& window, const std::function<void()>& build) {
    using wux::Automation::AutomationProperties;
    using wux::Input::FocusManager;
    auto in = [&](const wux::DependencyObject& e) {  // whether it is in the window
        for (auto at = e; at; at = wuxm::VisualTreeHelper::GetParent(at))
            if (at == window) return true;
        return false;
    };
    auto root = window.XamlRoot();
    auto held = root ? FocusManager::GetFocusedElement(root).try_as<wuxc::Control>() : nullptr;
    if (!held || held.FocusState() != wux::FocusState::Keyboard || !in(held)) return build();
    const winrt::hstring name = AutomationProperties::GetName(held);
    held = nullptr;
    build();
    window.UpdateLayout();
    std::function<wuxc::Control(const wux::DependencyObject&)> named = [&](const wux::DependencyObject& e) {
        wuxc::Control found{nullptr};
        for (int i = 0, n = wuxm::VisualTreeHelper::GetChildrenCount(e); i < n && !found; i++) {
            auto child = wuxm::VisualTreeHelper::GetChild(e, i);
            auto control = child.try_as<wuxc::Control>();
            found = control && control.IsTabStop() && AutomationProperties::GetName(control) == name ? control
                                                                                                     : named(child);
        }
        return found;
    };
    auto to = name.empty() ? nullptr : named(window);
    if (!to) to = FocusManager::FindFirstFocusableElement(window).try_as<wuxc::Control>();
    if (to) to.Focus(wux::FocusState::Keyboard);
}

// A Bubble's shadows, for DewShade::Show.
inline DewShadows ShadowInk(const Look& look) {
    return {look.wide.colour, look.foot.colour};
}
inline DewForm ShadowForm(const Look& look) {
    return {look.corner.panel,
            {look.wide.down, look.wide.blur, look.wide.spread},
            {look.foot.down, look.foot.blur, look.foot.spread}};
}

// A flyout that shows `content` and nothing of its own: the Bubble in it draws the glass. Its shadow stays off, as
// every showing of a flyout that casts one leaves handles of the compositor behind in the process for good.
inline wuxc::Flyout BareFlyout(const wux::UIElement& content) {
    wux::Style style{winrt::xaml_typename<wuxc::FlyoutPresenter>()};
    auto set = [setters = style.Setters()](const wux::DependencyProperty& property, const wf::IInspectable& value) {
        setters.Append(wux::Setter(property, value));
    };
    set(wuxc::Control::PaddingProperty(), XamlBox(wux::Thickness{}));
    set(wuxc::Control::BackgroundProperty(), Brush(0));
    set(wuxc::Control::BorderThicknessProperty(), XamlBox(wux::Thickness{}));
    set(wuxc::Control::CornerRadiusProperty(), XamlBox(Round(0)));
    set(wuxc::FlyoutPresenter::IsDefaultShadowEnabledProperty(), winrt::box_value(false));
    set(wux::FrameworkElement::MinWidthProperty(), winrt::box_value(0.0));
    set(wux::FrameworkElement::MinHeightProperty(), winrt::box_value(0.0));
    set(wux::FrameworkElement::MaxWidthProperty(), winrt::box_value(10000.0));
    set(wux::FrameworkElement::MaxHeightProperty(), winrt::box_value(10000.0));
    wuxc::Flyout flyout;
    flyout.FlyoutPresenterStyle(style);
    flyout.Content(content);
    flyout.ShouldConstrainToRootBounds(false);
    flyout.ShowMode(wuxc::Primitives::FlyoutShowMode::Standard);
    flyout.AreOpenCloseAnimationsEnabled(Moves());
    return flyout;
}

// One add-on window at a time. Every Bloom add-on has a message-only window with the same title, whose class is the
// add-on's own; before an add-on's window opens it asks all the others to close theirs.
struct FlyoutRule {
    static constexpr PCWSTR kTitle = L"Bloom.Addon.Flyout";
    HWND window = nullptr;
    bloom::WindowClass registration;

    static UINT CloseMessage() {
        static UINT message = RegisterWindowMessageW(L"Bloom.Addon.CloseFlyout");
        return message;
    }

    // On the thread the flyout is on. `close` closes the add-on's window.
    bool Start(HINSTANCE dll, const std::wstring& className, void (*close)()) {
        if (window) return false;
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = Proc;
        wc.hInstance = dll;
        wc.lpszClassName = className.c_str();
        if (!registration.Register(wc)) return false;
        window = CreateWindowExW(0, className.c_str(), kTitle, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, dll, nullptr);
        if (window)
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(close));
        else
            registration.Stop();
        return window != nullptr;
    }

    // Before the DLL goes: its window procedure is in it.
    void Stop() {
        if (registration.Owns(window)) {
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            if (!DestroyWindow(window) && registration.Owns(window)) {
                Wh_Log(L"Flyout window still open: %u", GetLastError());
                return;
            }
        }
        window = nullptr;
        if (!registration.Stop()) Wh_Log(L"Flyout class still registered: %u", GetLastError());
    }

    void CloseOthers() const {
        for (HWND w = nullptr; (w = FindWindowExW(HWND_MESSAGE, w, nullptr, kTitle));)
            if (w != window) PostMessageW(w, CloseMessage(), 0, 0);
    }

private:
    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == CloseMessage()) {
            if (auto close = reinterpret_cast<void (*)()>(GetWindowLongPtrW(hwnd, GWLP_USERDATA))) close();
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
};

// ---- the head -------------------------------------------------------------------------------------------------------

// An icon's seat, before a window's name or a row's: Sizes::seat large, on `ground` (0: the look's own). An icon in a
// head is Sizes::headIcon large. While what a window is for is on, its seat takes Tones::on and the icon Tones::onInk.
inline wux::FrameworkElement Seat(const Look& look, const wux::FrameworkElement& icon, uint32_t ground = 0) {
    icon.HorizontalAlignment(wux::HorizontalAlignment::Center);
    icon.VerticalAlignment(wux::VerticalAlignment::Center);
    double size = look.size.seat;
    auto piece = MakePlate(Surface{.fill = Flat(ground ? ground : look.raised)}, Corner(look, float(size)), size, size);
    piece.root.Children().Append(icon);
    return piece.root;
}
inline wux::FrameworkElement HeadPiece(const Look& look, const wux::FrameworkElement& icon, uint32_t ground = 0) {
    return Seat(look, icon, ground);
}

// The title row: `lead` (Seat, BackButton, or nothing), the name, and what stands at its right end (HeadButtons, a
// switch). What is higher than the row reaches past it.
inline wuxc::Grid Head(const Look& look,
                       const wux::FrameworkElement& lead,
                       const std::wstring& name,
                       const std::vector<wux::FrameworkElement>& right) {
    auto row = Columns({0, -1, 0}, 0);
    row.Height(look.size.head);
    auto place = [&look](const wux::FrameworkElement& e) {
        e.VerticalAlignment(wux::VerticalAlignment::Center);
        double over = (e.Height() - look.size.head) / 2;
        if (!(over > 0)) return;  // nor when it has no height of its own
        auto margin = e.Margin();
        margin.Top = margin.Bottom = -over;
        e.Margin(margin);
    };
    auto title = Text(name, look.type.head);
    if (lead) {
        place(lead);
        row.Children().Append(lead);
        title.Margin({look.size.headGap, 0, 0, 0});
    }
    row.Children().Append(InColumn(title, 1));
    auto end = HStack(10);
    for (auto& e : right) {
        place(e);
        end.Children().Append(e);
    }
    row.Children().Append(InColumn(end, 2));
    return row;
}

// ---- buttons --------------------------------------------------------------------------------------------------------

// kMain: the one button a window is for, in the accent. kPlain: any other. kPiece: any other on the bare panel. kGhost:
// only words or an icon until the pointer is on it. kDanger: ends or deletes something.
enum class Kind { kMain, kPlain, kPiece, kGhost, kDanger };

// What a button that cannot be pressed now is dimmed to.
inline constexpr double kUnusable = 0.45;

struct Button {
    wuxc::Button root{nullptr};
    Plate plate;
    wuxc::StackPanel content{nullptr};  // the glyph and the words; another mark can be put before them
    wuxc::TextBlock glyph{nullptr}, label{nullptr};

    void Enable(bool on) const {
        root.IsEnabled(on);
        root.Opacity(on ? 1 : kUnusable);
    }
};

// `glyph` and `label` may each be empty; with no label it is an icon button, whose words are its tip (SetTip). `height`
// 0 takes the look's: Sizes::main for the main one, Sizes::button for others, Sizes::iconButton for an icon.
inline Button MakeButton(Handlers& keep,
                         const Look& look,
                         const Tones& tones,
                         Kind kind,
                         const std::wstring& glyph,
                         const std::wstring& label,
                         std::function<void()> action,
                         double height = 0) {
    constexpr double kLeast = 76;  // the width of a high one
    bool icon = label.empty();
    if (height <= 0) height = icon ? look.size.iconButton : kind == Kind::kMain ? look.size.main : look.size.button;
    Surface surface;
    Fills fills{};
    uint32_t ink = look.text;
    switch (kind) {
        case Kind::kMain:
            surface = tones.main, fills.over = tones.mainOver, fills.down = tones.mainDown, ink = tones.mainInk;
            break;
        case Kind::kPlain:
            surface = look.control, fills.over = look.controlOver;
            break;
        case Kind::kPiece:
            surface = look.piece, fills.over = look.pieceOver;
            break;
        case Kind::kGhost:
            fills.over = Flat(look.plane1), ink = look.dim;
            break;
        case Kind::kDanger:
            surface.fill = Flat(look.dangerFill), fills.over = Flat(Mix(kDarkInk, look.dangerFill, 0.12));
            fills.down = Flat(Mix(kDarkInk, look.dangerFill, 0.2)), ink = look.dangerInk;
            break;
    }
    fills.rest = surface.fill;
    if (fills.down == Fill{}) fills.down = Further(look, fills.over);
    Button b;
    double corner = Corner(look, float(height));
    b.plate = MakePlate(surface, corner, icon ? height : -height, height);
    b.plate.root.IsHitTestVisible(false);
    b.content = HStack(8);
    b.content.HorizontalAlignment(wux::HorizontalAlignment::Center);
    b.content.VerticalAlignment(wux::VerticalAlignment::Center);
    bool high = height >= look.size.main;
    double side = icon ? 0 : high ? 18 : 13;
    b.content.Margin({side, 0, side, 0});
    if (!glyph.empty()) {
        b.glyph = Glyph(glyph, icon ? high ? 15 : 13 : 14, ink);
        b.content.Children().Append(b.glyph);
    }
    if (!icon) {
        bool strong = kind == Kind::kMain || kind == Kind::kDanger;
        b.label = Text(label, high ? look.type.name.size : look.type.key.size, ink, strong ? 600 : 400);
        b.content.Children().Append(b.label);
    }
    wuxc::Grid all;
    all.Children().Append(b.plate.root);
    all.Children().Append(b.content);
    b.root = impl::Plain<wuxc::Button>(keep, look, all, corner);
    b.root.Height(height);
    if (icon) b.root.Width(height);
    if (!icon && high) b.root.MinWidth(kLeast);
    if (!icon) wux::Automation::AutomationProperties::SetName(b.root, label);
    uint32_t lit = kind == Kind::kGhost ? look.text : ink;
    auto inked = [=, mark = b.glyph, words = b.label](bool over) {
        if (mark) mark.Foreground(Brush(over ? lit : ink));
        if (words) words.Foreground(Brush(over ? lit : ink));
    };
    Answer(keep, b.root, b.plate, [fills] { return fills; }, lit == ink ? std::function<void(bool)>() : inked);
    OnClick(keep, b.root, std::move(action));
    return b;
}

// A ghost button of an icon alone, with `tip` as its words.
inline Button IconButton(Handlers& keep,
                         const Look& look,
                         const Tones& tones,
                         const std::wstring& glyph,
                         const std::wstring& tip,
                         std::function<void()> action) {
    auto b = MakeButton(keep, look, tones, Kind::kGhost, glyph, L"", std::move(action));
    SetTip(look, b.root, tip);
    return b;
}

// An icon button that is on or off, as its IsChecked says: on, it stands on a plane. IsChecked may be set from outside
// without `changed` being called.
inline wuxc::Primitives::ToggleButton ToggleKey(Handlers& keep,
                                                const Look& look,
                                                const std::wstring& glyph,
                                                const std::wstring& tip,
                                                bool on,
                                                std::function<void(bool)> changed) {
    const double size = look.size.iconButton, corner = Corner(look, float(size));
    auto plate = MakePlate({}, corner, size, size);
    auto mark = Glyph(glyph, 13, look.dim);
    wuxc::Grid all;
    all.Children().Append(plate.root);
    all.Children().Append(mark);
    auto root = impl::Plain<wuxc::Primitives::ToggleButton>(keep, look, all, corner);
    root.Width(size);
    root.Height(size);
    root.IsThreeState(false);
    root.IsChecked(on);
    SetTip(look, root, tip);
    auto state = std::make_shared<bool>(on);
    auto fills = [&look, state] {
        Fill over = Flat(*state ? look.tileOnHover : look.plane1);
        return Fills{*state ? Flat(look.tileOn) : Fill{}, over, Further(look, over)};
    };
    auto inked = [&look, state, mark](bool over) { mark.Foreground(Brush(*state || over ? look.text : look.dim)); };
    auto show = [=](bool over) {
        plate.Paint(over ? fills().over : fills().rest);
        inked(over);
    };
    show(false);
    Answer(keep, root, plate, fills, inked);
    OnProperty(keep, root, wuxc::Primitives::ToggleButton::IsCheckedProperty(), [=, on = winrt::make_weak(root)] {
        auto toggle = on.get();
        if (!toggle) return;
        *state = toggle.IsChecked() && toggle.IsChecked().Value();
        show(toggle.IsPointerOver());
    });
    OnClick(keep, root, [on = winrt::make_weak(root), changed] {
        if (auto toggle = on.get()) changed(toggle.IsChecked() && toggle.IsChecked().Value());
    });
    return root;
}

// How far an icon button reaches past its icon: with that margin the icon itself stands where a row ends.
inline double PastIcon(const Look& look) {
    return (look.size.iconButton - 13) / 2;
}

// The icon buttons at the end of a head.
inline wuxc::StackPanel HeadButtons(const Look& look, const std::vector<wux::FrameworkElement>& buttons) {
    auto row = HStack(4);
    row.Height(look.size.iconButton);
    row.Margin({0, 0, -PastIcon(look), 0});
    for (auto& b : buttons) row.Children().Append(b);
    return row;
}

// The way back that leads a page's head, where the window's own seat is.
inline wuxc::Button BackButton(Handlers& keep,
                               const Look& look,
                               const Tones& tones,
                               const std::wstring& tip,
                               std::function<void()> action) {
    auto b = MakeButton(keep, look, tones, Kind::kPiece, L"\uE72B", L"", std::move(action), look.size.seat);
    b.glyph.FontSize(13);
    b.glyph.Foreground(Brush(look.dim));
    SetTip(look, b.root, tip);
    return b.root;
}

// ---- one of several -------------------------------------------------------------------------------------------------

// The choices lie side by side in a well, the chosen one on a plane of its own, which goes to another as soon as that
// is held down, and back when it is let go of elsewhere. Tab stops at them once, the arrows go from one to the next.
struct Segment {
    struct State {
        const Look* look;
        Plate chosen;
        std::optional<impl::Press> press;   // of the plane
        std::optional<impl::Runner> plane;  // it, over all the columns
        std::vector<Plate> cells;
        std::vector<wuxc::RadioButton> keys;
        std::vector<wuxc::TextBlock> labels;
        int on = -1, held = -1;  // the chosen one, and the one the pointer holds down
    };
    std::shared_ptr<State> s;
    wuxc::Grid root{nullptr};

    void Paint(int i, bool hover) const {
        const Look& look = *s->look;
        s->labels[i].Foreground(Brush(i == s->on || hover ? look.text : look.dim));
    }

    // Shows choice `index` as the chosen one, under 0 none, without calling `picked`. `glide`: its plane goes there.
    void Select(int index, bool glide = false) const {
        s->on = index;
        for (size_t i = 0; i < s->cells.size(); i++) {
            if (int(i) == index) s->cells[i].Paint({});
            s->keys[i].IsChecked(int(i) == index);
            Weigh(s->labels[i], int(i) == index ? 600 : 400);
            Paint(int(i), s->keys[i].IsPointerOver());
        }
        Place(glide);
    }

    // The plane lies on the one that is held, else on the chosen one, as wide as that one's column is now.
    void Place(bool glide) const {
        const int at = s->held >= 0 ? s->held : s->on;
        const bool seen = s->chosen.root.Visibility() == wux::Visibility::Visible;
        s->chosen.root.Visibility(at < 0 ? wux::Visibility::Collapsed : wux::Visibility::Visible);
        if (at < 0) return;
        auto columns = root.ColumnDefinitions();
        motion::Extent to{0, columns.GetAt(uint32_t(at)).ActualWidth()};
        if (!(to.width > 0)) return;  // it has no place yet; the keys tell when it has
        for (int i = 0; i < at; i++) to.left += columns.GetAt(uint32_t(i)).ActualWidth();
        s->plane->Go(to, glide && seen ? motion::kGlideMs : 0, motion::Slid);
    }
};

// How choices stand in their place.
struct SegmentForm {
    double pad = 9;       // beside each one's words, at the least
    bool bare = false;    // on the bare panel, without a well
    bool spread = false;  // nothing now: they always share the width evenly
};

// As wide as its place, or in an Auto column as its words. `on` under 0: none is chosen.
inline Segment MakeSegment(Handlers& keep,
                           const Look& look,
                           const std::vector<std::wstring>& names,
                           int on,
                           std::function<void(int)> picked,
                           const SegmentForm& form = {}) {
    const double high = look.size.cell, well = form.bare ? 0 : look.size.segWell;
    const double corner = std::min<double>(look.corner.segment, high / 2);
    Segment seg;
    seg.s = std::make_shared<Segment::State>();
    seg.s->look = &look;
    seg.root = wuxc::Grid();
    if (!form.bare) {
        seg.root.Background(Brush(look.segWell));
        seg.root.CornerRadius(Round(corner + well));
        seg.root.Padding({well, well, well, well});
    }
    seg.root.TabFocusNavigation(wux::Input::KeyboardNavigationMode::Once);
    seg.root.XYFocusKeyboardNavigation(wux::Input::XYFocusKeyboardNavigationMode::Enabled);
    seg.s->chosen = MakePlate(form.bare ? look.picked : Surface{.fill = Flat(look.segOn)}, corner, -36, high);
    seg.s->press.emplace(seg.s->chosen.root);
    seg.s->plane.emplace(seg.s->chosen.root);
    std::vector<wux::UIElement> above;  // the words, over the chosen one's plate
    // The incoming and outgoing controls can coexist in one XamlRoot during a transition.
    // Sharing a radio group would clear the new selection as the old page is detached.
    static std::atomic<uint64_t> sequence{};
    const auto group = L"segment-" + std::to_wstring(++sequence);
    int i = 0;
    for (auto& name : names) {
        auto cell = MakePlate({}, corner, -36, high);
        cell.root.IsHitTestVisible(false);
        auto key = impl::Plain<wuxc::RadioButton>(keep, look, cell.root, corner);
        key.GroupName(group);
        auto label = Text(name, look.type.key.size, look.dim, 600);
        label.TextTrimming(wux::TextTrimming::None);
        label.HorizontalAlignment(wux::HorizontalAlignment::Center);
        label.IsHitTestVisible(false);
        // the words of the chosen one are heavier: there is room for them from the start, so that no cell moves
        label.Measure({INFINITY, INFINITY});
        const double heavy = label.DesiredSize().Width;
        Weigh(label, 400);
        label.Measure({INFINITY, INFINITY});
        wuxc::ColumnDefinition col;
        col.Width({1, wux::GridUnitType::Star});
        col.MinWidth(std::ceil(std::max(label.DesiredSize().Width + 2 * form.pad, heavy)));
        seg.root.ColumnDefinitions().Append(col);
        wux::Automation::AutomationProperties::SetName(key, name);
        seg.root.Children().Append(InColumn(key, i));
        above.push_back(InColumn(label, i));
        seg.s->cells.push_back(cell);
        seg.s->keys.push_back(key);
        seg.s->labels.push_back(label);
        // through a weak one, as the handlers are held by an element of the segment itself
        std::weak_ptr<Segment::State> state = seg.s;
        Answer(
            keep, key, cell,
            [state, i, &look] {
                auto s = state.lock();
                if (!s || i == s->on) return Fills{};
                return Fills{{}, Flat(look.plane1), {}};  // held, it has the plane of the chosen one
            },
            [state, i, &look](bool over) {
                if (auto s = state.lock()) s->labels[i].Foreground(Brush(i == s->on || over ? look.text : look.dim));
            });
        OnProperty(keep, key, wuxc::Primitives::ButtonBase::IsPressedProperty(),
                   [state, i, root = winrt::make_weak(seg.root)] {
                       auto s = state.lock();
                       auto on = root.get();
                       if (!s || !on) return;
                       const bool down = s->keys[i].IsPressed() && s->keys[i].IsPointerOver();
                       if (down == (s->held == i)) return;
                       s->held = down ? i : -1;
                       s->press->Hold(down);
                       Segment{s, on}.Place(true);
                   });
        Keep(keep, key.SizeChanged(winrt::auto_revoke, [state, root = winrt::make_weak(seg.root)](auto&&, auto&&) {
            auto s = state.lock();
            auto on = root.get();
            if (s && on) Segment{s, on}.Place(false);
        }));
        Keep(keep,
             key.Checked(winrt::auto_revoke, [state, i, picked, root = winrt::make_weak(seg.root)](auto&&, auto&&) {
                 auto s = state.lock();
                 auto on = root.get();
                 if (!s || !on || i == s->on) return;  // Select says so itself
                 Segment{s, on}.Select(i, s->keys[i].IsPointerOver());
                 picked(i);
             }));
        Keep(keep, key.Tapped(winrt::auto_revoke,
                              [](auto&&, wux::Input::TappedRoutedEventArgs const& args) { args.Handled(true); }));
        i++;
    }
    wuxc::Grid::SetColumnSpan(seg.s->plane->Root(), std::max(i, 1));
    seg.root.Children().Append(seg.s->plane->Root());
    for (auto& label : above) seg.root.Children().Append(label);
    seg.Select(on);
    keep.push_back(seg.s);  // the keys answer while the page is there, also for a caller that keeps only `root`
    return seg;
}

// ---- on or off ------------------------------------------------------------------------------------------------------

// The switch: the accent's track while on, a quiet one while off, and a knob that gets longer while the pointer holds
// it. `name` is what a screen reader calls it. It is on or off as its IsChecked says, which may be set from outside
// without `changed` being called.
inline wuxc::Primitives::ToggleButton Switch(Handlers& keep,
                                             const Look& look,
                                             const Tones& tones,
                                             bool on,
                                             std::function<void(bool)> changed,
                                             const std::wstring& name = {}) {
    constexpr double kPast = 8;  // so far beside it a press turns it too
    const Sizes& z = look.size;
    struct State {
        bool on;
        impl::Tint ground, ink;
        impl::Runner knob;
    };
    auto ground = [lit = tones.accent, quiet = look.switchOff](bool on, bool over) {
        constexpr int kLess = 25, kMore = 15;  // of its alpha, under the pointer
        const uint32_t own = on ? lit : quiet;
        const int alpha = int(own >> 24) + (!over ? 0 : on ? -kLess : kMore);
        return uint32_t(std::clamp(alpha, 0, 255)) << 24 | (own & 0x00FFFFFF);
    };
    auto ink = [on = tones.onAccent, off = look.knobOff](bool v) { return v ? on : off; };
    // held it is longer, away from the end it is at
    auto place = [wide = z.switchWidth, gap = z.switchGap, own = z.switchKnobWide](bool on, bool held) {
        const double width = own + (held ? motion::kStretch : 0);
        return motion::Extent{on ? wide - gap - width : gap, width};
    };

    wuxc::Grid all, seen, thumb;
    auto track = Box(look.corner.track, 0), knob = Box(look.corner.knob, 0),
         shade = Box(look.corner.knob, kHandleShade);
    shade.Margin({0, 1, 0, -1});
    thumb.Height(z.switchKnob);
    thumb.Children().Append(shade);
    thumb.Children().Append(knob);
    auto state =
        std::make_shared<State>(State{on, impl::Tint(ground(on, false)), impl::Tint(ink(on)), impl::Runner(thumb)});
    state->knob.Go(place(on, false), 0, motion::Turned);
    track.Background(state->ground.Ink());
    knob.Background(state->ink.Ink());
    track.Width(z.switchWidth);
    track.Height(z.switchHeight);
    seen.Margin({kPast, kPast, kPast, kPast});
    seen.Children().Append(track);
    seen.Children().Append(state->knob.Root());
    all.Children().Append(seen);
    all.IsHitTestVisible(false);
    // a dark knob on a light track stands out by itself
    auto shaded = [shade, dark = look.dark](bool on) { shade.Opacity(on && dark ? 0 : 1); };
    shaded(on);
    auto root = impl::Plain<wuxc::Primitives::ToggleButton>(keep, look, all, look.corner.track);
    root.FocusVisualMargin({kPast - 3, kPast - 3, kPast - 3, kPast - 3});
    root.CornerRadius(Round(look.corner.track + 3));
    root.Width(z.switchWidth + 2 * kPast);
    root.Height(z.switchHeight + 2 * kPast);
    root.Margin({-kPast, -kPast, -kPast, -kPast});
    root.IsThreeState(false);
    root.IsChecked(on);
    if (!name.empty()) wux::Automation::AutomationProperties::SetName(root, name);
    auto show = [=, at = winrt::make_weak(root)] {
        auto toggle = at.get();
        if (!toggle) return;
        const bool v = toggle.IsChecked() && toggle.IsChecked().Value(), over = toggle.IsPointerOver();
        const bool turned = v != std::exchange(state->on, v), soft = over || !turned;  // not what a key or a page does
        state->ground.Go(ground(v, over), soft);
        state->ink.Go(ink(v), soft);
        shaded(v);
        state->knob.Go(place(v, over && toggle.IsPressed() && Moves()), soft ? motion::kTravelMs : 0, motion::Turned);
    };
    OnProperty(keep, root, wuxc::Primitives::ToggleButton::IsCheckedProperty(), show);
    OnProperty(keep, root, wuxc::Primitives::ButtonBase::IsPressedProperty(), show);
    OnProperty(keep, root, wuxc::Primitives::ButtonBase::IsPointerOverProperty(), show);
    OnClick(keep, root, [on = winrt::make_weak(root), changed] {
        if (auto toggle = on.get()) changed(toggle.IsChecked() && toggle.IsChecked().Value());
    });
    return root;
}

// ---- a number to type -----------------------------------------------------------------------------------------------

// A text box with nothing of its own but its words and its caret.
inline void BareTextBox(const wuxc::TextBox& box, const Look& look, const Tones& tones, double size) {
    box.FontFamily(wuxm::FontFamily(FontList(L"Segoe UI")));
    box.FontSize(size);
    box.Padding({0, 0, 0, 0});
    box.MinWidth(0);
    box.MinHeight(0);
    box.BorderThickness({0, 0, 0, 0});
    box.VerticalAlignment(wux::VerticalAlignment::Center);
    box.IsSpellCheckEnabled(false);
    box.PlaceholderForeground(Brush(look.faint));  // its resources miss the focused state
    // Windows writes selected words in white, so the accent under them is as deep as white needs.
    box.SelectionHighlightColor(Brush(Readable(tones.accent, kOffWhite)));
    auto res = box.Resources();
    for (auto [key, argb] :
         std::initializer_list<std::pair<PCWSTR, uint32_t>>{{L"TextControlBackground", 0},
                                                            {L"TextControlBackgroundPointerOver", 0},
                                                            {L"TextControlBackgroundFocused", 0},
                                                            {L"TextControlBorderBrush", 0},
                                                            {L"TextControlBorderBrushPointerOver", 0},
                                                            {L"TextControlBorderBrushFocused", 0},
                                                            {L"TextControlForeground", look.text},
                                                            {L"TextControlForegroundPointerOver", look.text},
                                                            {L"TextControlForegroundFocused", look.text},
                                                            {L"TextControlButtonForeground", look.dim},
                                                            {L"TextControlButtonForegroundPointerOver", look.text},
                                                            {L"TextControlButtonForegroundPressed", look.text},
                                                            {L"TextControlButtonBackgroundPressed", 0}})
        res.Insert(winrt::box_value(key), Brush(argb));
    res.Insert(winrt::box_value(L"TextControlThemeMinHeight"), winrt::box_value(0.0));
    res.Insert(winrt::box_value(L"TextControlThemeMinWidth"), winrt::box_value(0.0));
    res.Insert(winrt::box_value(L"TextControlThemePadding"), XamlBox(wux::Thickness{}));
    res.Insert(winrt::box_value(L"TextControlBorderThemeThickness"), XamlBox(wux::Thickness{}));
}

// What a number field is made of.
struct NumberSpec {
    int value = 0, lo = 0, hi = 100;
    std::wstring unit{};                 // after the number
    double height = 30, width = 0;       // width 0: as wide as the longest number and its unit
    std::function<void(int)> changed{};  // another number was typed or turned to
    std::function<void()> enter{};       // Enter was pressed; the number has been taken
};

struct NumberField {
    wuxc::Grid root{nullptr};
    wuxc::TextBox box{nullptr};
    std::function<void()> take;  // takes what is typed now, for a control that acts on it without taking the focus
};

// Press to type, the wheel over it steps by 1, Enter or leaving it takes the number.
inline NumberField MakeNumberField(Handlers& keep, const Look& look, const Tones& tones, const NumberSpec& spec) {
    double size = spec.height >= 36 ? 14 : 13, side = spec.height >= 36 ? 18 : 12;
    NumberField f;
    auto plate =
        MakePlate(look.field, Corner(look, float(spec.height)), spec.width > 0 ? spec.width : -36, spec.height);
    f.root = plate.root;
    wuxc::Border edge;  // shows that the field takes the pointer, and the keys
    edge.CornerRadius(plate.face.CornerRadius());
    edge.BorderThickness({1, 1, 1, 1});
    edge.BorderBrush(Brush(0));
    edge.IsHitTestVisible(false);
    f.root.Children().Append(edge);
    constexpr double kApart = 4;  // the number from the unit, and more room after the two than before them
    auto row = Columns({0, 0}, kApart);
    // in a width of its own the number is in the middle with all the room there is
    row.Margin(spec.width > 0 ? wux::Thickness{kApart, 0, kApart, 0} : wux::Thickness{side, 0, side + kApart, 0});
    row.HorizontalAlignment(wux::HorizontalAlignment::Center);
    f.box = wuxc::TextBox();
    BareTextBox(f.box, look, tones, size);
    wux::Input::InputScope scope;
    wux::Input::InputScopeName number;
    number.NameValue(wux::Input::InputScopeNameValue::Number);
    scope.Names().Append(number);
    f.box.InputScope(scope);
    row.Children().Append(f.box);
    if (!spec.unit.empty()) row.Children().Append(InColumn(Text(spec.unit, size, look.faint), 1));
    f.root.Children().Append(row);
    if (spec.width <= 0) {  // as wide as with its longest number, so that it stays so while one is typed
        f.box.Text(std::wstring(std::to_wstring(spec.hi).size(), L'0'));
        row.Measure({INFINITY, INFINITY});
        f.root.MinWidth(std::ceil(row.DesiredSize().Width));
    }
    f.box.Text(std::to_wstring(spec.value));

    auto current = std::make_shared<int>(spec.value);
    auto set = [box = f.box, current, lo = spec.lo, hi = spec.hi, changed = spec.changed](int v) {
        v = std::clamp(v, lo, hi);
        box.Text(std::to_wstring(v));
        if (v == *current) return;
        *current = v;
        if (changed) changed(v);
    };
    f.take = [box = f.box, current, set] {
        std::wstring text(box.Text());
        wchar_t* end = nullptr;
        long v = wcstol(text.c_str(), &end, 10);
        bool typed = end && end != text.c_str();
        set(typed ? int(std::clamp(v, -1000000L, 1000000L)) : *current);
    };
    auto held = std::make_shared<bool>(false);
    auto draw = [edge, held, line = Faded(look.text, 0.25)](bool hover) {
        edge.BorderBrush(Brush(hover || *held ? line : 0));
    };
    OnHover(keep, f.root, [draw] { draw(true); }, [draw] { draw(false); });
    OnClick(keep, f.root, [box = f.box] {
        box.Focus(wux::FocusState::Programmatic);
        box.SelectAll();
    });
    Keep(keep, f.box.GotFocus(winrt::auto_revoke, [box = f.box, held, draw](auto&&, auto&&) {
        *held = true;
        draw(true);
        box.SelectAll();
    }));
    Keep(keep, f.box.LostFocus(winrt::auto_revoke, [held, draw, take = f.take](auto&&, auto&&) {
        *held = false;
        draw(false);
        take();
    }));
    Keep(keep, f.box.KeyDown(winrt::auto_revoke,
                             [take = f.take, enter = spec.enter](auto&&, wux::Input::KeyRoutedEventArgs const& args) {
                                 if (args.Key() != winrt::Windows::System::VirtualKey::Enter) return;
                                 args.Handled(true);
                                 take();
                                 if (enter) enter();
                             }));
    Keep(keep,
         f.root.PointerWheelChanged(
             winrt::auto_revoke, [root = f.root, current, set](auto&&, wux::Input::PointerRoutedEventArgs const& args) {
                 args.Handled(true);
                 int delta = args.GetCurrentPoint(root).Properties().MouseWheelDelta();
                 if (delta) set(*current + (delta > 0 ? 1 : -1));
             }));
    return f;
}

// ---- sliders --------------------------------------------------------------------------------------------------------

// A level to turn: a thin line from end to end, in the accent as far as its handle. What the pointer does on it is the
// add-on's. For a level on its own there is LevelLine, which sees to the pointer and the keys itself.
struct Slide {
    wuxc::Grid root{nullptr};  // takes the pointer, a little over and under the line too
    wuxc::Border done{nullptr}, rest{nullptr};
    wuxm::TranslateTransform place{nullptr};
    double way = 0, along = 0;  // the handle's way, and its size along the line

    void Set(double share) const {
        double x = way * std::clamp(share, 0.0, 1.0);
        place.X(x);
        done.Width(x + along / 2);  // as far as the handle's middle, which covers its end
    }

    // The level at `x` of the root: the handle's middle comes to stand there.
    double At(double x) const { return std::clamp((x - along / 2) / way, 0.0, 1.0); }
};

// The margin of a ring of the shade under a handle, which goes `past` it on each side and lies a DIP lower.
inline wux::Thickness RingRoom(float past) {
    return {-past, 1 - past, -past, -past - 1};
}

inline Slide MakeSlide(const Look& look, const Tones& tones, double width) {
    constexpr double kLeast = 24;
    const Handle& h = look.handle;
    Slide s;
    s.along = h.along, s.way = width - h.along;
    s.root = wuxc::Grid();
    s.root.Width(width);
    s.root.Height(std::max<double>(h.across, kLeast));
    s.root.Background(Brush(0));
    s.done = Box(h.line / 2, tones.accent);
    s.rest = Box(h.line / 2, look.track);
    s.done.HorizontalAlignment(wux::HorizontalAlignment::Left);
    for (auto& line : {s.rest, s.done}) {
        line.Height(h.line);
        line.VerticalAlignment(wux::VerticalAlignment::Center);
        line.IsHitTestVisible(false);
        s.root.Children().Append(line);
    }
    wuxc::Grid handle;
    handle.Width(h.along);
    handle.Height(h.across);
    for (float past : kHandleRings) {
        if (!h.floats) break;
        auto ring = Box(h.corner + past, kHandleShade);
        ring.Margin(RingRoom(past));
        handle.Children().Append(ring);
    }
    handle.Children().Append(Box(h.corner, look.text));
    handle.HorizontalAlignment(wux::HorizontalAlignment::Left);
    handle.VerticalAlignment(wux::VerticalAlignment::Center);
    handle.IsHitTestVisible(false);
    s.place = wuxm::TranslateTransform();
    handle.RenderTransform(s.place);
    s.root.Children().Append(handle);
    s.Set(0);
    return s;
}

namespace impl {

// XAML's slider: the line from end to end, over it the level as far as the handle's middle, and the handle over both.
// Slider itself puts the handle where it belongs by the width of HorizontalDecreaseRect.
inline wux::Style LevelLineStyle(Handlers& keep, const Look& look) {
    if (keep.levelLine) return keep.levelLine;
    const Handle& h = look.handle;
    auto n = [](double v) {
        wchar_t text[32]{};
        swprintf(text, 32, L"%g", v);
        std::ranges::replace(text, L',', L'.');  // what the process has set for its locale may write one
        return std::wstring(text);
    };
    std::wstring line = L" Height=\"" + n(h.line) + L"\" CornerRadius=\"" + n(h.line / 2) + L"\"", shade;
    wchar_t ink[16];
    swprintf(ink, 16, L"#%08X", unsigned(kHandleShade));
    for (float past : kHandleRings) {
        if (!h.floats) break;
        auto room = RingRoom(past);
        shade += L"<Border Margin=\"" + n(room.Left) + L"," + n(room.Top) + L"," + n(room.Right) + L"," +
                 n(room.Bottom) + L"\" CornerRadius=\"" + n(h.corner + past) + L"\" Background=\"" + ink + L"\"/>";
    }
    std::wstring xaml = L"<Style xmlns=\"" + std::wstring(kXaml) +
                        L"\" xmlns:x=\"http://schemas.microsoft.com/winfx/2006/xaml\" TargetType=\"Slider\">"
                        L"<Setter Property=\"Template\"><Setter.Value><ControlTemplate TargetType=\"Slider\">"
                        L"<Grid x:Name=\"HorizontalTemplate\" Background=\"Transparent\"><Grid.ColumnDefinitions>"
                        L"<ColumnDefinition Width=\"Auto\"/><ColumnDefinition Width=\"Auto\"/><ColumnDefinition/>"
                        L"</Grid.ColumnDefinitions>"
                        L"<Rectangle x:Name=\"HorizontalTrackRect\" Grid.ColumnSpan=\"3\" Fill=\"Transparent\"/>"
                        L"<Border Grid.ColumnSpan=\"3\"" +
                        line +
                        L" Background=\"{TemplateBinding Background}\"/>"
                        L"<Rectangle x:Name=\"HorizontalDecreaseRect\" Fill=\"Transparent\"/>"
                        L"<Border x:Name=\"Done\"" +
                        line + L" Margin=\"0,0," + n(-h.along / 2) +
                        L",0\" Background=\"{TemplateBinding Foreground}\"/>"
                        L"<Thumb x:Name=\"HorizontalThumb\" Grid.Column=\"1\" Width=\"" +
                        n(h.along) + L"\" Height=\"" + n(h.across) +
                        L"\" MinWidth=\"0\" MinHeight=\"0\" Background=\"{TemplateBinding BorderBrush}\" "
                        L"UseSystemFocusVisuals=\"False\">"
                        L"<Thumb.Template><ControlTemplate TargetType=\"Thumb\"><Grid>" +
                        shade + L"<Border Background=\"{TemplateBinding Background}\" CornerRadius=\"" + n(h.corner) +
                        L"\"/></Grid></ControlTemplate></Thumb.Template></Thumb>"
                        L"</Grid></ControlTemplate></Setter.Value></Setter></Style>";
    return keep.levelLine = wux::Markup::XamlReader::Load(xaml).as<wux::Style>();
}

inline wux::FrameworkElement Named(const wux::DependencyObject& in, std::wstring_view name) {
    for (int i = 0, n = wuxm::VisualTreeHelper::GetChildrenCount(in); i < n; i++) {
        auto child = wuxm::VisualTreeHelper::GetChild(in, i);
        auto e = child.try_as<wux::FrameworkElement>();
        if (e && std::wstring_view(e.Name()) == name) return e;
        if (auto below = Named(child, name)) return below;
    }
    return nullptr;
}

}  // namespace impl

struct LevelLineSpec {
    std::wstring name;  // what it sets, for a screen reader
    int value = 0, lo = 0, hi = 100;
    double high = 28;                  // what takes a press, the line in its middle
    std::function<void(int)> moved{};  // another value, at every step of the pointer
    std::function<void()> settled{};   // the pointer let go, or a key or the wheel put it there at once
};

// A level on a line, filled from its left end in the accent as far as its handle. A press puts the handle
// there and holds it; the arrows step by 1 and Page Up and Page Down by 10, Home and End go to the ends, and so does
// the wheel by 1 once the pointer has moved on it (not where a page was scrolled until the line came under it).
struct LevelLine {
    struct State {
        int shown = 0, given = 0;  // the value, and the last one given from outside
        bool held = false, own = false, pointed = false;
        int turned = 0;    // of the wheel, less than a notch
        double share = 0;  // of the way
        Trail trail;       // of the handle, in DIPs
        wuxm::TranslateTransform handle{nullptr};
        wuxm::ScaleTransform done{nullptr};  // of the level's line
        double along = 0;                    // the handle's size along the line
        uint32_t lit = 0, ink = 0, faint = 0;
    };
    std::shared_ptr<State> s;
    wuxc::Slider root{nullptr};

    // Shows another value, without calling `moved`; while the handle is held it waits until that is let go. `glide`:
    // the handle goes there, for a value that comes from elsewhere while it is looked at.
    void Show(int value, bool glide = true) const {
        s->given = value;
        if (s->held || value == s->shown) return;
        s->own = true;
        root.Value(value);
        s->own = false;
        Moved(root, *s, value, glide ? motion::kPlace : 0);
    }

    // What it sets is not in effect: the line without its colour.
    void Mute(bool muted) const {
        root.Foreground(Brush(muted ? 0 : s->lit));
        root.BorderBrush(Brush(muted ? s->faint : s->ink));
    }

    // The value is another one now. Its picture glides there on a spring (`pull`), or is there at once (0).
    static void Moved(const wuxc::Slider& root, State& s, int value, double pull) {
        double span = root.Maximum() - root.Minimum(), way = root.ActualWidth() - s.along;
        double share = span > 0 ? (value - root.Minimum()) / span : 0;
        double off = way > 0 ? (s.share - share) * way + s.trail.Off() : 0;
        s.shown = value;
        s.share = share;
        if (!(way > 0)) return;
        if (!s.handle && !Parts(root, s)) return;
        if (pull <= 0 || std::abs(off) < motion::kLeast) off = 0;
        s.trail.Glide(s.handle, L"X", off, pull > 0 ? pull : motion::kPlace);
        // the line, held at its left end, is as much longer or shorter as the handle is off its place
        const double done = way * share + s.along / 2;
        if (off) s.trail.Along(s.done, L"ScaleX", std::max(done + off, 0.0) / done, 1);
    }

private:
    static bool Parts(const wuxc::Slider& root, State& s) {
        auto handle = impl::Named(root, L"HorizontalThumb"), done = impl::Named(root, L"Done");
        if (!handle || !done) return false;
        handle.RenderTransform(s.handle = wuxm::TranslateTransform());
        done.RenderTransformOrigin({0, 0.5f});
        done.RenderTransform(s.done = wuxm::ScaleTransform());
        return true;
    }
};

inline LevelLine MakeLevelLine(Handlers& keep,
                               const Look& look,
                               const Tones& tones,
                               double width,
                               const LevelLineSpec& spec) {
    constexpr int kPage = 10;
    LevelLine u;
    u.s = std::make_shared<LevelLine::State>();
    u.s->shown = u.s->given = spec.value;
    u.s->share = spec.hi > spec.lo ? double(spec.value - spec.lo) / (spec.hi - spec.lo) : 0;
    u.s->along = look.handle.along;
    u.s->lit = tones.accent, u.s->ink = look.text, u.s->faint = look.faint;
    wuxc::Slider line;
    u.root = line;
    line.Style(impl::LevelLineStyle(keep, look));
    line.Width(width);
    line.Height(spec.high);
    line.MinWidth(0);
    line.MinHeight(0);
    line.Margin({});
    line.Padding({});
    line.BorderThickness({});
    line.HorizontalAlignment(wux::HorizontalAlignment::Center);
    line.IsThumbToolTipEnabled(false);
    line.Minimum(spec.lo);
    line.Maximum(spec.hi);
    line.StepFrequency(1);
    line.SmallChange(1);
    line.LargeChange(kPage);
    line.Value(spec.value);
    line.Background(Brush(look.track));
    u.Mute(false);
    impl::FocusRing(line, look, look.corner.row, 4);
    if (!spec.name.empty()) wux::Automation::AutomationProperties::SetName(line, spec.name);

    auto put = [s = u.s, moved = spec.moved, on = winrt::make_weak(line)](int value, double pull) {
        auto root = on.get();
        if (!root || value == s->shown) return false;
        s->given = value;
        LevelLine::Moved(root, *s, value, pull);
        if (moved) moved(value);
        return true;
    };
    auto settle = [settled = spec.settled] {
        if (settled) settled();
    };
    Keep(keep, line.ValueChanged(winrt::auto_revoke, [=, s = u.s](auto&&, auto const& args) {
        if (s->own) return;
        int value = int(std::lround(args.NewValue()));
        // the slider itself puts the value where it was pressed before anyone else hears of the press
        bool press = !s->held && GetKeyState(VK_LBUTTON) < 0;
        if (put(value, press ? motion::kQuick : 0) && !s->held && !press) settle();
        if (press) s->held = true;
    }));
    OnPointer(keep, line, wux::UIElement::PointerPressedEvent(), [s = u.s](auto&&) { s->held = true; });
    auto let_go = [=, s = u.s, on = winrt::make_weak(line)](auto&&) {
        if (!std::exchange(s->held, false)) return;
        settle();
        if (auto root = on.get(); root && s->given != s->shown) LevelLine{s, root}.Show(s->given);
    };
    OnPointer(keep, line, wux::UIElement::PointerCaptureLostEvent(), let_go);
    OnPointer(keep, line, wux::UIElement::PointerReleasedEvent(), let_go);
    OnPointer(keep, line, wux::UIElement::PointerEnteredEvent(), [s = u.s](auto&&) {
        s->pointed = false;
        s->turned = 0;
    });
    OnPointer(keep, line, wux::UIElement::PointerMovedEvent(), [s = u.s](auto&&) { s->pointed = true; });
    auto step = [=, s = u.s, on = winrt::make_weak(line)](int by) {
        auto root = on.get();
        if (!root || s->held) return;
        int value = std::clamp(s->shown + by, int(root.Minimum()), int(root.Maximum()));
        s->own = true;
        root.Value(value);
        s->own = false;
        if (put(value, 0)) settle();
    };
    OnPointer(keep, line, wux::UIElement::PointerWheelChangedEvent(),
              [step, s = u.s, on = winrt::make_weak(line)](wux::Input::PointerRoutedEventArgs const& args) {
                  auto root = on.get();
                  if (!root || !s->pointed) return;
                  args.Handled(true);
                  // a touchpad or a fine wheel sends parts of a notch
                  s->turned += args.GetCurrentPoint(root).Properties().MouseWheelDelta();
                  int notches = s->turned / WHEEL_DELTA;
                  s->turned %= WHEEL_DELTA;
                  if (notches) step(notches);
              });
    Keep(keep, line.KeyDown(winrt::auto_revoke, [step](auto&&, wux::Input::KeyRoutedEventArgs const& args) {
        using winrt::Windows::System::VirtualKey;
        if (args.Key() != VirtualKey::PageUp && args.Key() != VirtualKey::PageDown) return;
        args.Handled(true);
        step(args.Key() == VirtualKey::PageUp ? kPage : -kPage);
    }));
    return u;
}

// ---- levels ---------------------------------------------------------------------------------------------------------

// A level on a line as wide as its place: a ruler of strokes or a thin bar.
struct Bar {
    wuxc::Grid root{nullptr};    // a bar's first child is its track, a Border
    wuxc::Border fill{nullptr};  // a bar's level
    wuxm::ScaleTransform stretch{nullptr};
    std::shared_ptr<Trail> trail;  // of a bar's end, in shares of the whole
    struct Strokes {
        std::vector<wuxs::Rectangle> all;  // a ruler's
        wuxm::Brush lit{nullptr}, rest{nullptr};
        int last = -1;  // the last one that is lit
    };
    std::shared_ptr<Strokes> ruler;
    double endShare = 0;  // minimum visible part at either end of a short widget line

    void Set(double share) const {
        share = share > 0 ? std::min(share, 1.0) : 0;
        if (ruler) {
            Light(LitStrokes(share, int(ruler->all.size()) - 1));
            return;
        }
        // Star columns snap to whole pixels. Keep a partial reading distinct from both empty and full.
        if (endShare && share > 0 && share < 1) share = std::clamp(share, endShare, 1 - endShare);
        trail->Stop();
        auto columns = root.ColumnDefinitions();
        columns.GetAt(0).Width({share, wux::GridUnitType::Star});
        columns.GetAt(1).Width({1 - share, wux::GridUnitType::Star});
        fill.Visibility(share > 0 ? wux::Visibility::Visible : wux::Visibility::Collapsed);
    }

    // Set, coming there from `from`, or from where it is seen on its way there: when what it shows was changed, not as
    // a page opens. A ruler's strokes are lit at once, and so is a change too small to be followed.
    void Move(double from, double share) const {
        const double seen = ruler ? 0 : std::clamp(from + trail->Off(), 0.0, 1.0);
        Set(share);
        if (ruler || !(share > 0)) return;
        share = std::min(share, 1.0);
        if (std::abs(seen - share) * root.ActualWidth() < motion::kLeast) return;
        trail->Start(seen - share, motion::kPlace);
        trail->Along(stretch, L"ScaleX", seen / share, 1);
    }

    void Paint(uint32_t colour) const {
        if (!ruler) return fill.Background(Brush(colour));
        ruler->lit = Brush(colour);
        for (int i = 0; i <= ruler->last; i++) ruler->all[i].Fill(ruler->lit);
    }

private:
    void Light(int last) const {
        for (int i = std::min(last, ruler->last) + 1; i <= std::max(last, ruler->last); i++)
            ruler->all[i].Fill(i <= last ? ruler->lit : ruler->rest);
        ruler->last = last;
    }
};

// Ticks across an element.
inline wuxm::Brush Ticks(uint32_t argb) {
    constexpr double kTick = 2, kStep = 5.6;
    uint32_t none = argb & 0x00FFFFFF;
    auto brush = Gradient({{0, argb}, {kTick / kStep, argb}, {kTick / kStep, none}, {1, none}}, true);
    brush.MappingMode(wuxm::BrushMappingMode::Absolute);
    brush.EndPoint({float(kStep), 0});
    brush.SpreadMethod(wuxm::GradientSpreadMethod::Repeat);
    return brush;
}

// A thin line, filled for exactly its share. `colour`: Tones::accent, or an AI's or a state's mark. `height` 0 takes
// Sizes::bar.
inline Bar MakeBar(const Look& look, uint32_t colour, double height = 0) {
    if (height <= 0) height = look.size.bar;
    Bar bar;
    bar.root = Columns({-1, -1}, 0);  // the level and what is left, by their shares
    bar.root.Height(height);
    auto track = Box(height / 2, look.track);
    wuxc::Grid::SetColumnSpan(track, 2);
    bar.root.Children().Append(track);
    bar.fill = Box(height / 2, colour);
    bar.stretch = wuxm::ScaleTransform();
    bar.fill.RenderTransform(bar.stretch);
    bar.root.Children().Append(bar.fill);
    bar.trail = std::make_shared<Trail>();
    bar.Set(0);
    return bar;
}

// How high the strokes of a ruler are where nobody says otherwise: those at its quarters, and the others.
inline constexpr double kGaugeHigh = 8, kGaugeLow = 5;

// A ruler of strokes from one end of its place to the other, those at the quarters higher. `width`: about how wide that
// place is, for how many there are (0: a window's whole content). XAML puts each stroke on whole pixels.
inline Bar MakeRuler(const Look& look, uint32_t colour, double width = 0, double height = kGaugeHigh) {
    constexpr double kStroke = 2;
    int last = RulerStrokes(width > 0 ? width : Inner(look, look.size.window)) - 1, quarter = last / 4;
    double low = std::round(height * kGaugeLow / kGaugeHigh);
    Bar bar;
    bar.ruler = std::make_shared<Bar::Strokes>();
    bar.ruler->lit = Brush(colour);
    bar.ruler->rest = Brush(look.track);
    bar.root = wuxc::Grid();
    bar.root.Height(height);
    for (int i = 0; i <= last; i++) {
        wuxc::ColumnDefinition col;
        col.Width(i < last ? wux::GridLength{1, wux::GridUnitType::Star}
                           : wux::GridLength{kStroke, wux::GridUnitType::Pixel});
        bar.root.ColumnDefinitions().Append(col);
        wuxs::Rectangle stroke;
        stroke.Width(kStroke);
        stroke.Height(i % quarter ? low : height);
        stroke.RadiusX(kStroke / 2);
        stroke.RadiusY(kStroke / 2);
        stroke.HorizontalAlignment(wux::HorizontalAlignment::Left);
        stroke.VerticalAlignment(wux::VerticalAlignment::Center);
        stroke.Fill(bar.ruler->rest);
        bar.root.Children().Append(InColumn(stroke, i));
        bar.ruler->all.push_back(stroke);
    }
    return bar;
}

// Any other level, a line or a ruler `height` tall, as the user has it for all of Bloom.
inline Bar MakeLevel(const Look& look, uint32_t colour, double height = kGaugeHigh) {
    return g_gauge == UsageShape::kRuler ? MakeRuler(look, colour, 0, height) : MakeBar(look, colour);
}

// Keep the baseline and height of the digits. Only narrow ink that would crowd the
// processor's 16.5 DIP opening, leaving two DIPs on each side before pixel snapping.
inline void FitWidgetNumber(const wuxc::TextBlock& text, double left, double right) {
    constexpr double kRoom = 12.5;
    double width = right - left;
    auto fit = text.RenderTransform().try_as<wuxm::ScaleTransform>();
    if (width <= kRoom) {
        if (fit) text.RenderTransform(nullptr);
        return;
    }
    if (!fit) {
        fit = wuxm::ScaleTransform();
        text.RenderTransform(fit);
    }
    fit.CenterX((left + right) / 2);
    fit.ScaleX(kRoom / width);
}

// The short strip below a tray glyph fits inside the lower margin of its 25 DIP slot.
inline constexpr double kWidgetRail = 2, kWidgetGap = 1;
inline Bar WidgetLevel(const Look& look, uint32_t colour, double width) {
    if (g_gauge == UsageShape::kRuler) return MakeRuler(look, colour, width, kWidgetRail);
    auto bar = MakeBar(look, colour, kWidgetRail);
    if (width >= 2) bar.endShare = 1 / width;
    return bar;
}

// What there is of an account's allowance under its figure, in the shape the user picked. One without a `root` has
// nothing there: the figure stands alone, or EdgeGauge is round the account.
inline Bar MakeGauge(const Look& look, uint32_t colour, UsageShape shape, double width = 0) {
    if (shape == UsageShape::kRuler) return MakeRuler(look, colour, width);
    if (shape == UsageShape::kLine) return MakeBar(look, colour);
    return {};
}

// A level along the edge of a plate, from its upper left corner round to the right.
struct EdgeGauge {
    wuxc::Grid root{nullptr};  // over the plate, without taking the pointer
    wuxs::Path track{nullptr}, lit{nullptr};
    double length = 0;  // of the edge, in strokes

    void Set(double share) const {
        share = std::clamp(share, 0.0, 1.0);
        lit.Visibility(share > 0 ? wux::Visibility::Visible : wux::Visibility::Collapsed);
        lit.StrokeDashOffset(length * (1 - share));
    }
    void Move(double from, double share) const {
        Set(share);
        if (share > 0) Glide(lit, L"StrokeDashOffset", length * (1 - std::clamp(from, 0.0, 1.0)), length * (1 - share));
    }
    void Paint(uint32_t colour) const { lit.Stroke(Brush(colour)); }
};

// Round a plate `width` by `height` with corners of `corner`.
inline EdgeGauge MakeEdgeGauge(const Look& look, uint32_t colour, double width, double height, double corner) {
    constexpr double kStroke = 2;
    const float in = kStroke / 2, w = float(width) - in, h = float(height) - in, r = float(std::max(corner - in, 0.5));
    auto edge = [&] {
        wuxm::PathFigure figure;
        figure.StartPoint({in + r, in});
        figure.IsClosed(true);
        auto line = [&](float x, float y) {
            wuxm::LineSegment to;
            to.Point({x, y});
            figure.Segments().Append(to);
        };
        auto bend = [&](float x, float y) {
            wuxm::ArcSegment to;
            to.Point({x, y});
            to.Size({r, r});
            to.SweepDirection(wuxm::SweepDirection::Clockwise);
            figure.Segments().Append(to);
        };
        line(w - r, in), bend(w, in + r);
        line(w, h - r), bend(w - r, h);
        line(in + r, h), bend(in, h - r);
        line(in, in + r), bend(in + r, in);
        wuxm::PathGeometry shape;
        shape.Figures().Append(figure);
        wuxs::Path path;
        path.Data(shape);
        path.StrokeThickness(kStroke);
        return path;
    };
    EdgeGauge gauge;
    gauge.root = wuxc::Grid();
    gauge.root.Width(width);
    gauge.root.Height(height);
    gauge.root.IsHitTestVisible(false);
    gauge.track = edge();
    gauge.track.Stroke(Brush(look.track));
    gauge.lit = edge();
    gauge.length = (2 * (w - in - 2 * r) + 2 * (h - in - 2 * r) + 2 * 3.14159265358979323846 * r) / kStroke;
    wuxm::DoubleCollection dash;
    dash.Append(gauge.length);
    dash.Append(gauge.length);
    gauge.lit.StrokeDashArray(dash);
    gauge.root.Children().Append(gauge.track);
    gauge.root.Children().Append(gauge.lit);
    gauge.Paint(colour);
    gauge.Set(0);
    return gauge;
}

// A page's large figure with its gauge under it.
struct Meter {
    wuxc::Grid root{nullptr};
    Bar bar;
};

// `words`: the figure and what stands beside it, in a row `height` tall.
inline Meter MakeMeter(const Look& look, uint32_t colour, const wux::FrameworkElement& words, double height) {
    Meter meter{wuxc::Grid(), MakeLevel(look, colour)};
    words.Height(height);
    words.VerticalAlignment(wux::VerticalAlignment::Top);
    meter.bar.root.Margin({0, height + look.size.figureGap, 0, 0});
    meter.bar.root.VerticalAlignment(wux::VerticalAlignment::Top);
    meter.root.Children().Append(words);
    meter.root.Children().Append(meter.bar.root);
    return meter;
}

// A level on a circle, from its top round to the right. Words go into `root`, over it.
struct Ring {
    wuxc::Grid root{nullptr};
    wuxs::Path arc{nullptr};
    wuxs::Ellipse start{nullptr};  // the arc's round beginning; the dash that draws it has only a round end
    double length = 0;             // the circle's, in strokes

    void Set(double share) const {
        share = std::clamp(share, 0.0, 1.0);
        auto seen = share > 0 ? wux::Visibility::Visible : wux::Visibility::Collapsed;
        arc.Visibility(seen);
        start.Visibility(seen);
        arc.StrokeDashOffset(length * (1 - share));
    }

    // Set, coming there from `from`: when what it shows was changed, not as a page opens.
    void Move(double from, double share) const {
        Set(share);
        if (share > 0) Glide(arc, L"StrokeDashOffset", length * (1 - std::clamp(from, 0.0, 1.0)), length * (1 - share));
    }

    void Paint(uint32_t colour) const {
        arc.Stroke(Brush(colour));
        start.Fill(Brush(colour));
    }
};

inline Ring MakeRing(const Look& look, uint32_t colour, double size, double stroke) {
    Ring ring;
    ring.root = wuxc::Grid();
    ring.root.Width(size);
    ring.root.Height(size);
    wuxs::Ellipse track;
    track.Stroke(Brush(look.track));
    track.StrokeThickness(stroke);
    ring.root.Children().Append(track);
    // The circle as a path of its own, which begins at the top; XAML does not say where an Ellipse's dashes begin.
    float radius = float((size - stroke) / 2), middle = float(size / 2);
    wuxm::PathFigure figure;
    figure.StartPoint({middle, middle - radius});
    for (float y : {middle + radius, middle - radius}) {
        wuxm::ArcSegment half;
        half.Point({middle, y});
        half.Size({radius, radius});
        half.SweepDirection(wuxm::SweepDirection::Clockwise);
        figure.Segments().Append(half);
    }
    wuxm::PathGeometry circle;
    circle.Figures().Append(figure);
    ring.length = 2 * 3.14159265358979323846 * radius / stroke;
    ring.arc = wuxs::Path();
    ring.arc.Data(circle);
    ring.arc.StrokeThickness(stroke);
    ring.arc.StrokeDashCap(wuxm::PenLineCap::Round);
    wuxm::DoubleCollection dash;
    dash.Append(ring.length);
    dash.Append(ring.length + 2);  // the round end of the next dash stays out of sight
    ring.arc.StrokeDashArray(dash);
    ring.root.Children().Append(ring.arc);
    ring.start = wuxs::Ellipse();
    ring.start.Width(stroke);
    ring.start.Height(stroke);
    ring.start.HorizontalAlignment(wux::HorizontalAlignment::Center);
    ring.start.VerticalAlignment(wux::VerticalAlignment::Top);
    ring.root.Children().Append(ring.start);
    ring.Paint(colour);
    ring.Set(0);
    return ring;
}

// The strokes of a dial that is drawn as a ruler: how many, each so manieth of them longer, how long those and the
// others are, how thick, and how far their outer ends stay inside the circle.
struct DialStrokes {
    int count, longer;
    double high, low, thick, edge;
};
inline constexpr DialStrokes kDialStrokes{72, 6, 12, 8, 2, 2}, kSmallDialStrokes{24, 1, 2.6, 2.6, 1.5, 0.4};

// A level on a circle in the shape the user has for every gauge (g_gauge): MakeRing's, or strokes that point at its
// middle. What it goes round goes into `root`.
struct Dial {
    wuxc::Grid root{nullptr};
    std::optional<Ring> ring;
    std::shared_ptr<Bar::Strokes> strokes;  // where it has no ring

    void Set(double share) const {
        if (ring) return ring->Set(share);
        int last = share > 0 ? LitStrokes(std::min(share, 1.0), int(strokes->all.size()) - 1) : -1;
        for (int i = std::min(last, strokes->last) + 1; i <= std::max(last, strokes->last); i++)
            strokes->all[i].Fill(i <= last ? strokes->lit : strokes->rest);
        strokes->last = last;
    }
};

inline Dial MakeDial(const Look& look, uint32_t colour, double size, double stroke, const DialStrokes& form) {
    Dial dial;
    if (g_gauge != UsageShape::kRuler) {
        dial.ring = MakeRing(look, colour, size, stroke);
        dial.root = dial.ring->root;
        return dial;
    }
    dial.root = wuxc::Grid();
    dial.root.Width(size);
    dial.root.Height(size);
    dial.strokes = std::make_shared<Bar::Strokes>();
    dial.strokes->lit = Brush(colour);
    dial.strokes->rest = Brush(look.track);
    for (int i = 0; i < form.count; i++) {
        double high = i % form.longer ? form.low : form.high;
        wuxs::Rectangle one;  // at the top, turned round the circle's middle
        one.Width(form.thick);
        one.Height(high);
        one.RadiusX(form.thick / 2);
        one.RadiusY(form.thick / 2);
        one.HorizontalAlignment(wux::HorizontalAlignment::Center);
        one.VerticalAlignment(wux::VerticalAlignment::Top);
        one.Margin({0, form.edge, 0, 0});
        one.RenderTransformOrigin({0.5f, float((size / 2 - form.edge) / high)});
        wuxm::RotateTransform turn;
        turn.Angle(360.0 * i / form.count);
        one.RenderTransform(turn);
        one.UseLayoutRounding(false);
        one.Fill(dial.strokes->rest);
        dial.root.Children().Append(one);
        dial.strokes->all.push_back(one);
    }
    return dial;
}

// The sign on a player's large key: a solid arrow, or two solid bars while the song plays. Drawn, as an older Windows'
// icon font has no solid ones, and an arrow's weight, not its box, lies in the middle.
struct PlayMark {
    wuxc::Grid root{nullptr};
    wuxs::Path arrow{nullptr};
    wuxc::StackPanel bars{nullptr};

    void Show(bool playing) const {
        arrow.Visibility(playing ? wux::Visibility::Collapsed : wux::Visibility::Visible);
        bars.Visibility(playing ? wux::Visibility::Visible : wux::Visibility::Collapsed);
    }
};

inline PlayMark MakePlayMark(uint32_t ink, double side) {
    // parts of the side: a bar's width and the room between the two, the arrow's length, and how round the corners are
    constexpr double kBar = 0.29, kGap = 0.24, kLong = 0.84, kRound = 0.16;
    double round = side * kRound, inset = round / 2;
    PlayMark mark;
    mark.root = wuxc::Grid();
    mark.root.Width(side);
    mark.root.Height(side);
    mark.root.IsHitTestVisible(false);
    // a third of an arrow's length from its back is its middle; the line that rounds its corners reaches `inset` past
    // it
    double back = side / 2 - side * kLong / 3;
    wuxm::PathFigure figure;
    figure.StartPoint({float(back + inset), float(inset)});
    figure.IsClosed(true);
    for (auto [x, y] : {std::pair{back + side * kLong - inset, side / 2}, {back + inset, side - inset}}) {
        wuxm::LineSegment line;
        line.Point({float(x), float(y)});
        figure.Segments().Append(line);
    }
    wuxm::PathGeometry shape;
    shape.Figures().Append(figure);
    mark.arrow = wuxs::Path();
    mark.arrow.Data(shape);
    mark.arrow.Fill(Brush(ink));
    mark.arrow.Stroke(Brush(ink));
    mark.arrow.StrokeThickness(round);
    mark.arrow.StrokeLineJoin(wuxm::PenLineJoin::Round);
    mark.root.Children().Append(mark.arrow);
    mark.bars = HStack(side * kGap);
    mark.bars.HorizontalAlignment(wux::HorizontalAlignment::Center);
    for (int i = 0; i < 2; i++) {
        auto bar = Box(inset, ink);
        bar.Width(side * kBar);
        bar.Height(side);
        mark.bars.Children().Append(bar);
    }
    mark.root.Children().Append(mark.bars);
    mark.Show(false);
    return mark;
}

// ---- groups and rows ------------------------------------------------------------------------------------------------

// `content` on the look's region, `room` over and under it; `last`: the region lies in the panel's lower corners
// and is as round there as they want it.
inline wuxc::Grid Region(const Look& look, const wux::FrameworkElement& content, double room, bool last) {
    auto region = MakePlate(look.region, look.corner.region, -80, -40);
    double in = look.corner.region, out = last ? look.corner.outer : in;
    region.face.CornerRadius({in, in, out, out});
    content.Margin({Reach(look), room, Reach(look), room});
    region.root.Children().Append(content);
    return region.root;
}

// What stands together under a panel's head.
struct Group {
    wux::FrameworkElement content{nullptr};
    std::wstring title{}, end{};  // over it, and at the title's right end
    bool rows = false;            // rows, which have room of their own over and under them (Rows)
    bool flush = false;           // begins and ends with controls, as far from the region's ends as from its sides
};

// What the region under it is called, and at the right end what goes on there.
inline wuxc::Grid Caption(const Look& look, const std::wstring& title, const wux::FrameworkElement& end = nullptr) {
    constexpr double kHigh = 18;
    auto head = Columns({-1, 0}, 8);
    head.Height(kHigh);
    head.Margin({Reach(look), 0, Reach(look), look.size.captionGap});
    head.Children().Append(Text(title, look.type.caption));
    if (end) head.Children().Append(InColumn(end, 1));
    return head;
}

// The groups one under another, each on the look's region. For FitRoom.
inline wuxc::StackPanel Groups(const Look& look, const std::vector<Group>& groups) {
    constexpr double kRow = 4;
    const Sizes& z = look.size;
    double reach = Reach(look);
    auto stack = VStack(0);
    for (size_t i = 0; i < groups.size(); i++) {
        auto& [content, title, end, rows, flush] = groups[i];
        bool first = i == 0, last = i + 1 == groups.size();
        auto part = VStack(0);
        if (!first) part.Margin({0, title.empty() ? z.between : z.captionOver, 0, 0});
        if (!title.empty())
            part.Children().Append(
                Caption(look, title, end.empty() ? nullptr : Text(end, look.type.caption.size, look.quiet)));
        part.Children().Append(Region(look, content, rows ? kRow : flush ? reach : z.room, last));
        stack.Children().Append(part);
    }
    return stack;
}

// Rows one under another.
inline wuxc::StackPanel Rows(const Look&, const std::vector<wux::FrameworkElement>& rows) {
    auto stack = VStack(0);
    for (auto& row : rows) stack.Children().Append(row);
    return stack;
}

// `content` on a card of the look, for what stands out in a group.
inline wuxc::Grid Card(const Look& look, const wux::FrameworkElement& content) {
    auto card = MakePlate(look.card, look.corner.card, -90, -44).root;
    card.Children().Append(content);
    return card;
}

// A row: something before it (or null), a name, with a quieter line under it where there is one to say, then what it
// ends with. Sizes::row high, or Sizes::rowTwo with that line, and higher where the line takes several.
inline wuxc::Grid OptionRow(const Look& look,
                            const wux::FrameworkElement& lead,
                            const std::wstring& title,
                            const std::wstring& sub,
                            const std::vector<wux::FrameworkElement>& right) {
    constexpr double kEnds = 7;  // over and under the words where they decide its height
    wuxc::Grid g;
    g.ColumnSpacing(look.size.iconGap);
    g.MinHeight(sub.empty() ? look.size.row : look.size.rowTwo);
    int column = 0;
    auto add = [&](const wux::FrameworkElement& e, bool star) {
        wuxc::ColumnDefinition col;
        col.Width(star ? wux::GridLength{1, wux::GridUnitType::Star} : wux::GridLengthHelper::Auto());
        g.ColumnDefinitions().Append(col);
        e.VerticalAlignment(wux::VerticalAlignment::Center);
        g.Children().Append(InColumn(e, column++));
    };
    if (lead) add(lead, false);
    auto words = VStack(0);
    words.Margin({0, kEnds, 0, kEnds});
    if (!title.empty()) words.Children().Append(Text(title, look.type.row));
    if (!sub.empty()) words.Children().Append(Wrapped(sub, look.type.note));
    add(words, true);
    for (auto& e : right) add(e, false);
    return g;
}

// What a row with two lines ends with: a value over a word, both at its right end.
inline wuxc::StackPanel RowEnd(const Look& look, const std::wstring& value, const std::wstring& word) {
    auto end = VStack(0);
    auto over = Text(value, look.type.name.size, look.text);
    wux::Documents::Typography::SetNumeralAlignment(over, wux::FontNumeralAlignment::Tabular);
    for (auto& t : {over, Text(word, look.type.note)}) {
        t.HorizontalAlignment(wux::HorizontalAlignment::Right);
        end.Children().Append(t);
    }
    return end;
}

// A row that is pressed as a whole (OptionRow, or one of the add-on's own), on a plane that goes 8 past it at each side
// under the pointer and while it is `chosen`.
inline Button RowKey(Handlers& keep,
                     const Look& look,
                     const wux::FrameworkElement& row,
                     const std::wstring& name,
                     std::function<void()> action,
                     bool chosen = false) {
    constexpr double kPast = 8;
    Button b;
    const double corner = look.corner.row;
    b.plate = MakePlate({.fill = Flat(chosen ? look.selected : 0)}, corner, -2 * corner, -2 * corner);
    b.plate.root.IsHitTestVisible(false);
    wuxc::Grid all;
    all.Children().Append(b.plate.root);
    row.Margin({kPast, 0, kPast, 0});
    all.Children().Append(row);
    b.root = impl::Plain<wuxc::Button>(keep, look, all, corner);
    b.root.Margin({-kPast, 0, -kPast, 0});
    b.root.FocusVisualMargin({});
    wux::Automation::AutomationProperties::SetName(b.root, name);
    Fill rest = Flat(chosen ? look.selected : 0), over = chosen ? rest : Flat(look.plane1);
    Fills fills{rest, over, Further(look, over)};
    Answer(keep, b.root, b.plate, [fills] { return fills; });
    OnClick(keep, b.root, std::move(action));
    return b;
}

// A question that is asked where it came up, on a plane of its own: a title, what it means, and its answers at the
// right, the one it is about last.
inline wuxc::Grid QuestionCard(const Look& look,
                               const std::wstring& title,
                               const std::wstring& words,
                               const std::vector<wux::FrameworkElement>& answers) {
    auto card = MakePlate({.fill = Flat(look.well)}, look.corner.card, -90, -44).root;
    auto all = VStack(0);
    all.Margin({look.size.room, look.size.room, look.size.room, look.size.room});
    auto head = Wrapped(title, look.type.name);
    Weigh(head, look.type.name.weight);
    all.Children().Append(head);
    if (!words.empty()) {
        auto more = Wrapped(words, look.type.note);
        more.Margin({0, 2, 0, 0});
        all.Children().Append(more);
    }
    auto row = HStack(8);
    row.HorizontalAlignment(wux::HorizontalAlignment::Right);
    row.Margin({0, look.size.room, 0, 0});
    for (auto& answer : answers) row.Children().Append(answer);
    all.Children().Append(row);
    card.Children().Append(all);
    return card;
}

inline wuxc::ScrollViewer Scrolled(const wux::UIElement& content, double maxHeight) {
    wuxc::ScrollViewer scroll;
    scroll.MaxHeight(maxHeight);
    scroll.HorizontalScrollBarVisibility(wuxc::ScrollBarVisibility::Disabled);
    scroll.VerticalScrollBarVisibility(wuxc::ScrollBarVisibility::Auto);
    scroll.Content(content);
    return scroll;
}

// What stands under a panel's head: `groups` as tall as they are, or scrolling when that is more than `room`
// (PageRoom). `inner`: the panel's width within its margins (Inner). Scrolled regions are cut as the last of them is
// round.
inline wux::UIElement FitRoom(const Look& look, const wux::FrameworkElement& groups, double inner, double room) {
    double reach = Reach(look);
    groups.Margin({});
    groups.Measure({float(inner + 2 * reach), INFINITY});
    if (groups.DesiredSize().Height <= room) {
        groups.Margin({-reach, look.size.underHead, -reach, 0});
        return groups;
    }
    double in = look.corner.region, out = look.corner.outer;
    wuxc::Border cut;
    cut.CornerRadius({in, in, out, out});
    cut.Margin({-reach, look.size.underHead, -reach, 0});
    cut.Child(Scrolled(groups, room));
    return cut;
}

// The tallest, in DIPs, that a window opened from `widget` can be on its monitor: beside a taskbar at the monitor's
// side (`aside`) all of the work area, else what `bar` leaves of the monitor, less a gap over and under it.
inline double FlyoutRoom(const wux::UIElement& widget,
                         const RECT& monitor,
                         const RECT& work,
                         const RECT& bar,
                         bool aside) {
    constexpr double kGap = 8;
    auto root = widget.XamlRoot();
    double scale = root ? root.RasterizationScale() : 0;
    auto tall = [](const RECT& r) { return r.bottom - r.top; };
    LONG free = aside ? tall(work) : tall(monitor) - tall(bar);
    return scale > 0 && free > 0 ? free / scale - 2 * kGap : INFINITY;
}

}  // namespace bloom::ui
