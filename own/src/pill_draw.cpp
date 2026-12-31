// SPDX-License-Identifier: GPL-3.0-only
#include "pill_detail.h"

#include <utility>
#include <shobjidl.h>

#include "badge_rules.h"
#include "bloom_effects.h"
#include "bloom_motion.h"
#include "edit_link.h"
#include "meter.h"
#include "picture_size.h"
#include "running_clock.h"
#include "song_place.h"
#include "names.h"

namespace own {

using namespace pill_detail;

namespace {
// Bloom's mark, in a square of 72.
constexpr std::string_view kPetals =
    "M36,36.56C40.22,34.87 45.56,26.39 45.56,19.77"
    "C45.56,14.26 42.7,10.4 40.22,10.68L36,14.11L31.78,10.68"
    "C29.3,10.4 26.44,14.26 26.44,19.77C26.44,26.39 31.78,34.87 36,36.56Z"
    "M37.34,37.53C40.25,41.02 49.97,43.48 56.26,41.44"
    "C61.5,39.73 64.28,35.82 63.26,33.55L58.69,30.59L60.65,25.52"
    "C60.14,23.08 55.59,21.55 50.35,23.25C44.06,25.29 37.64,33 37.34,37.53Z"
    "M36.83,39.1C34.41,42.95 35.07,52.95 38.96,58.31"
    "C42.2,62.76 46.78,64.2 48.63,62.52L50.02,57.26L55.45,57.56"
    "C57.62,56.33 57.67,51.52 54.43,47.07C50.54,41.71 41.23,37.99 36.83,39.1Z"
    "M35.17,39.1C30.77,37.99 21.46,41.71 17.57,47.07"
    "C14.33,51.52 14.38,56.33 16.55,57.56L21.98,57.26L23.37,62.52"
    "C25.22,64.2 29.8,62.76 33.04,58.31C36.93,52.95 37.59,42.95 35.17,39.1Z"
    "M34.66,37.53C34.36,33 27.94,25.29 21.65,23.25"
    "C16.41,21.55 11.86,23.08 11.35,25.52L13.31,30.59L8.74,33.55"
    "C7.72,35.82 10.5,39.73 15.74,41.44C22.03,43.48 31.75,41.02 34.66,37.53Z";
constexpr float kMiddleX = 36, kMiddleY = 37.97f, kMiddle = 4.22f;  // the flower's middle and its radius

// Windows' four squares, in a square of 24.
constexpr std::string_view kWindowsMark =
    "M3,3L11.4,3L11.4,11.4L3,11.4ZM12.6,3L21,3L21,11.4L12.6,11.4ZM3,12.6L11.4,12.6L11.4,21L3,21ZM12.6,12.6L21,12.6L21,"
    "21L12.6,21Z";

// The window whose bar an app's button draws. Windows draws none in high contrast.
const Badge* ProgressOf(const Button& b) {
    const Badge* progress = badge::Choose(b.badges).progress;
    return progress && !bloom::HighContrast() ? progress : nullptr;
}
}  // namespace

void Pill::StepAppLights() {
    const Button* held = AppAt(press_.from);
    const Button* hot = held ? held : AppAt(fileItem_ >= 0 ? fileItem_ : over_);
    const Button* receiving = press_.preview.armed ? AppAt(press_.preview.target)
                              : receiving_.empty() ? nullptr
                                                   : AppAt(AppItem(receiving_));
    if (hot) appLights_.try_emplace(hot->app.id);
    if (receiving) appLights_.try_emplace(receiving->app.id);
    if (appLights_.empty()) return;
    const ULONGLONG now = GetTickCount64();
    bool moving = false;
    auto step = [&](AppLight::Step& light, bool on, bool motion, int ms) {
        const float target = on ? 1.f : 0.f;
        if (light.on != on) {
            light.on = on;
            light.since = now;
            light.from = (motion ? bloom::Moves() : bloom::Fades()) ? light.value : target;
        }
        const double part = double(now - light.since) / ms;
        if (part >= 1 || light.from == target) {
            light.value = target;
        } else {
            moving = true;
            light.value = std::lerp(light.from, target, float(bloom::motion::Eased(bloom::motion::kEase, part)));
        }
    };
    // Same timing as a folder's feedback on the Windows bar. Track by identity, not
    // by index: reversing a drag may put a different icon in the very same slot.
    constexpr int kCarriedMs = 167, kReceivingMs = 250;
    for (auto& [id, light] : appLights_) {
        step(light.hover, hot && hot->app.id == id, false, bloom::motion::kQuickMs);
        step(light.press, held && held->app.id == id, true, bloom::motion::kPressMs);
        step(light.receiving, receiving && receiving->app.id == id, true, kReceivingMs);
        step(light.carried, receiving && held && held->app.id == id, true, kCarriedMs);
        step(light.away, heldIcon_ && held && held->app.id == id, false, kCarriedMs);
    }
    if (moving && !SetTimer(Window(), kAppLightTimer, kAppFrameMs, nullptr)) {
        for (auto& [id, light] : appLights_) {
            light.hover.value = float(light.hover.on);
            light.press.value = float(light.press.on);
            light.receiving.value = float(light.receiving.on);
            light.carried.value = float(light.carried.on);
            light.away.value = float(light.away.on);
        }
    }
    std::erase_if(appLights_, [](const auto& entry) {
        const auto& light = entry.second;
        return !light.hover.on && !light.hover.value && !light.press.value && !light.receiving.on &&
               !light.receiving.value && !light.carried.on && !light.carried.value && !light.away.on &&
               !light.away.value;
    });
}

void Pill::DrawIcon(Canvas& c, const Item& item, int size, int x, int y, float opacity) {
    const Button& button = shown_.buttons[item.index];
    if (button.app.size == size)
        c.Picture(button.app.pixels, size, x, y, opacity);
    else if (button.app.size > 0) {
        const auto fit = FitPicture(button.app, size);
        if (fit.size) c.Picture(fit.pixels, size, x, y, opacity);
    } else if (button.icon)
        c.Icon(button.icon, size, x, y);
    else
        c.Text(item.name.substr(0, 1), {float(x), float(y), float(size), float(size)}, Scale(18), 600, look_.text);
}

void Pill::DrawApp(Canvas& c, const Item& item) {
    const Button& button = shown_.buttons[item.index];
    const Box& b = item.box;
    const float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
    const float room = std::min(b.w, b.h);
    const int side = AppSide(options_);
    const float plate = std::min(room, Scale(float(PlateSide(options_))));
    const auto light = appLights_.find(button.app.id);
    const float hover = light == appLights_.end() ? 0 : light->second.hover.value;
    const float press = light == appLights_.end() ? 0 : light->second.press.value;
    const float receiving = light == appLights_.end() ? 0 : light->second.receiving.value;
    const float carried = light == appLights_.end() ? 0 : light->second.carried.value;
    const float away = light == appLights_.end() ? 0 : light->second.away.value;
    const float scale = std::lerp(1.f, float(bloom::motion::kPressScale), press);
    const float inset = plate * (1 - scale) / 2;
    const Box square{std::round(cx - plate / 2) + inset, std::round(cy - plate / 2) + inset, plate * scale,
                     plate * scale};
    constexpr float kButtonRadius = 40 * 0.27f;
    const float corner = look_.style == bloom::Style::kGlass ? square.h / 2 : Scale(kButtonRadius) * scale;
    bool active = false, flashing = false;
    for (const AppWindow& w : button.windows) {
        active |= w.active;
        flashing |= w.flashing;
    }
    // A folder is a launcher even when it groups running windows. Only the pointer lights it.
    const bool running = !button.app.folder && !button.windows.empty();
    bloom::Surface surface{};
    if (running) {
        constexpr double kAskShare = 0.4;
        if (flashing)
            surface.fill = bloom::Flat(bloom::Faded(look_.warn.mark, kAskShare));
        else if (active)
            surface = look_.picked;
        else if ((look_.region.fill.top >> 24) == 255)
            surface = look_.region;
        else
            surface.fill = bloom::Flat(look_.plane2);
    }
    if (hover) {
        const uint32_t glow = bloom::Faded(look_.plane1, hover * (look_.plane1 >> 24) / 255.);
        surface.fill = {bloom::Joined(glow, surface.fill.top), bloom::Joined(glow, surface.fill.bottom)};
    }
    if (running || hover) {
        const float stack = running && button.windows.size() > 1 ? std::min(Scale(kStack), square.w / 3) : 0;
        c.AppPlate(square, corner, Scale(1), surface, stack, Side());
    }
    constexpr float kPlateFrom = .7f, kTargetInPlate = .82f, kCarried = .85f, kCarriedOpacity = .8f, kAway = .35f;
    if (receiving) {
        const float d = std::lerp(kPlateFrom, 1.f, receiving) * room;
        const float alpha = receiving * (options_.dark ? 56 : 36) / 255;
        c.Fill({cx - d / 2, cy - d / 2, d, d}, std::min(d / 2, corner), bloom::Flat(bloom::Faded(look_.text, alpha)));
    }
    const float factor = std::lerp(1.f, kTargetInPlate, receiving) * std::lerp(1.f, kCarried, carried);
    const float opacity = std::lerp(1.f, kCarriedOpacity, carried) * std::lerp(1.f, kAway, away);
    const int icon = std::min(int(room), int(std::lround(Scale(float(side)) * factor)));
    const int x = std::min(int(std::lround(cx - icon / 2.f)), int(std::ceil(b.Right())) - icon);
    const int y = std::min(int(std::lround(cy - icon / 2.f)), int(std::ceil(b.Bottom())) - icon);
    DrawIcon(c, item, icon, x, y, opacity);
    const Badge* overlay = badge::Choose(button.badges).overlay;
    // A full-size badge must not replace a small app icon.
    const int mark = std::min((2 * icon + 1) / 3, int(std::lround(Scale(kBadge))));
    const int markX = std::min(int(b.Right()), x + icon + int(Scale(3))) - mark;
    int markY = std::min(int(b.Bottom()), y + icon + int(Scale(3))) - mark;
    if (const Badge* progress = ProgressOf(button)) {
        constexpr float kGap = 2, kLeast = 8;
        const float edge = std::ceil(b.x), end = std::floor(b.Right());
        const float least = std::min(Scale(kLeast), end - edge);
        float high = Scale(kProgress);
        const float inset = Scale(kProgressInset);
        Box line{cx - plate / 2 + inset, cy + plate / 2 - high - Scale(2), plate - 2 * inset, high};
        // Keep the ordinary track where it is. A badge that only grazes the edge by a fraction of a
        // pixel need not shorten the track.
        if (overlay && markY + mark >= line.y + 1) {
            const auto free = badge::Beside({line.x, line.Right()}, float(markX), Scale(kGap), least, edge);
            line.x = free.from;
            line.w = free.to - free.from;
        }
        if (line.w < least) {
            // Small buttons have room below the icon, or (on a vertical bar) beside the badge.
            // Reserve a separate lane instead of consuming all the pixels with fixed insets.
            high = std::max(1.f, std::round(Scale(2)));
            const float width = std::min(end - edge, std::max(least, plate - Scale(4)));
            line = {std::round(cx - width / 2), std::floor(b.Bottom() - Scale(1)) - high, width, high};
            line.x = std::clamp(line.x, edge, std::max(edge, end - width));
            if (overlay && markY + mark > line.y) {
                if (markX - edge >= least) {
                    const auto free = badge::Beside({line.x, line.Right()}, float(markX), Scale(1), least, edge);
                    line.x = free.from;
                    line.w = free.to - free.from;
                } else {
                    markY = int(line.y) - mark;
                }
            }
        }
        if (line.w <= 0 || line.y < b.y) return;
        c.Fill(line, high / 2, bloom::Flat(look_.track));
        const auto lit = badge::Lit(*progress, high / line.w, bloom::Moves() ? double(GetTickCount64()) : -1);
        const uint32_t colour = progress->progressState == TBPF_ERROR    ? look_.danger.mark
                                : progress->progressState == TBPF_PAUSED ? look_.warn.mark
                                                                         : look_.ok.mark;
        if (lit.to > lit.from)
            c.Fill({line.x + line.w * lit.from, line.y, line.w * (lit.to - lit.from), line.h}, high / 2,
                   bloom::Flat(colour));
    }
    if (overlay) c.Icon(overlay->overlay.get(), mark, markX, markY);
}

void Pill::DrawFocus(Canvas& c, int number) {
    if (number != focused_ || press_.dragging) return;
    const Box& b = items_[number].box;
    const float dx = std::min(2.f, b.w / 4), dy = std::min(4.f, b.h / 4);
    c.Ring({b.x + dx, b.y + dy, b.w - 2 * dx, b.h - 2 * dy}, Scale(10), Scale(2), look_.text);
}

void Pill::TickClock(const std::wstring& time) {
    if (!shown_.clockRoom.seconds || shown_.clock == time) return;
    shown_.clock = time;
    if (island_ && options_.islandClock) island_->TickClock();
    if (clockSlot_ < 0) return;
    Item& item = items_[clockSlot_];
    item.name = time + L", " + shown_.date;
    const int visible = pages_.VisibleIndex(page_, clockSlot_);
    if (visible < 0) return;
    if (pages_.Last()) visible_[visible].name = item.name;
    if (over_ == clockSlot_ && tip_.Visible()) Describe(item);
    if (!picture_) return;
    PictureHead& head = picture_->Head();
    if (head.width != place_.right - place_.left || head.height != place_.bottom - place_.top) return;
    Canvas& c = picture_->Paper();
    InterlockedIncrement(&head.drawing);
    if (!clockBack_.Restore(c, item.box)) {
        InterlockedIncrement(&head.drawing);
        return Draw();
    }
    clockInk_.Draw(c, item.box, dpi_, Side(), time, shown_.day, true, look_);
    DrawFocus(c, clockSlot_);
    GdiFlush();
    if (there_ && hidden_ < 1) Place();
    InterlockedIncrement(&head.drawing);
    Tell();
    options_.Capture(c);
}

void Pill::DrawMeter(Canvas& c, const Item& item) {
    const usage::Meter& m = shown_.meters[item.index];
    if (item.shortened) {
        c.Text(m.figure + (m.number ? L"%" : L""), item.box, Scale(12), kClockWeight, look_.text);
        return;
    }
    const auto drawn = shown_.marks.find(m.icon);
    meter::Draw(c, {options_, look_, tones_, dpi_, Side()}, m, drawn == shown_.marks.end() ? nullptr : &drawn->second,
                item.box);
}

void Pill::DrawSong(Canvas& c, const Item& item) {
    const Box& b = item.box;
    if (!song_.key && song_.wide > std::min(b.w, b.h)) {
        const float size = std::min(b.w, b.h);
        song_cell::DrawCover(c, shown_.song, b.x + (b.w - size) / 2, b.y + (b.h - size) / 2, size, look_.plane2,
                             look_.dim);
        return;
    }
    const auto part = [&](int number) {
        return number >= 0 && number < int(items_.size()) ? items_[number].part : Part::kStart;
    };
    const auto on = [&](int number) { return part(number) == Part::kSong || part(number) == Part::kSongKey; };
    song_cell::State state{.over = on(over_), .keys = on(over_) || on(focused_)};
    if (part(over_) == Part::kSongKey) state.overKey = items_[over_].index;
    const float x = Side() ? b.x + (b.w - song_.wide) / 2 : b.x,
                y = b.y + ((Side() ? song_.wide : b.h) - song_.high) / 2;
    song_cell::Draw(c, x, y, song_, shown_.song, state, look_, options_.gauge);
}

void Pill::SongMoves() {
    const bool here =
        shown_.song.there && std::any_of(items_.begin() + pages_.First(page_), items_.begin() + pages_.End(page_),
                                         [](const Item& i) { return i.part == Part::kSong; });
    const bool call =
        shown_.call.start && std::any_of(items_.begin() + pages_.First(page_), items_.begin() + pages_.End(page_),
                                         [](const Item& i) { return i.part == Part::kCall; });
    const UINT ms = !there_ || hidden_ >= 1 ? 0 : call ? kCallTickMs : here ? song_cell::NextMs(song_, shown_.song) : 0;
    if (ms)
        SetTimer(Window(), kSongTimer, ms, nullptr);
    else
        KillTimer(Window(), kSongTimer);
    ProgressMoves();
}

// A timer only while a bar without a number can be seen and may move.
void Pill::ProgressMoves() {
    const auto moves = [this](const Item& i) {
        const Badge* progress = i.part == Part::kApp ? ProgressOf(shown_.buttons[i.index]) : nullptr;
        return progress && progress->progressState == TBPF_INDETERMINATE;
    };
    if (there_ && hidden_ < 1 && editing_ == edit::View::kEnd &&
        std::any_of(items_.begin() + pages_.First(page_), items_.begin() + pages_.End(page_), moves) && bloom::Moves())
        SetTimer(Window(), kProgressTimer, kProgressFrameMs, nullptr);
    else
        KillTimer(Window(), kProgressTimer);
}

// Kept: working out its outline takes longer than all the rest of a drawing.
void Pill::DrawMark(int side) {
    Canvas c(side, side);
    c.Clear();
    const Box square{0, 0, float(side), float(side)};
    if (options_.start == StartButton::kWindows) {
        c.Path(kWindowsMark, kWindowsSquare, square, tones_.accent);
    } else {
        const float unit = square.w / kFlowerSquare, r = kMiddle * unit;
        c.Path(kPetals, kFlowerSquare, square, look_.text);
        // An accent too close to the petals to be told from them leaves a hole there.
        const uint32_t middle = bloom::Contrast(tones_.accent, look_.text) < kTold ? look_.solid.top : tones_.accent;
        c.Fill({kMiddleX * unit - r, kMiddleY * unit - r, 2 * r, 2 * r}, r, bloom::Flat(middle));
    }
    GdiFlush();
    mark_.assign(c.Pixels(), c.Pixels() + size_t(side) * side);
}

void Pill::Draw() {
    const int width = place_.right - place_.left, height = place_.bottom - place_.top;
    if (!picture_ || picture_->Head().width != width || picture_->Head().height != height)
        if (auto made = Picture::Make(number_, turn_ + 1, width, height)) {
            picture_ = std::move(made);
            turn_++;
        }
    if (!picture_ || picture_->Head().width != width || picture_->Head().height != height)
        return;  // no memory: the last drawing stays
    InterlockedIncrement(&picture_->Head().drawing);
    Canvas& c = picture_->Paper();
    c.Clear();
    const Box all{0, 0, float(width), float(height)};
    const float radius = Radius();
    c.Fill(all, radius, sheet_->HasGlass() ? look_.panel : look_.solid);
    c.Rim(all, radius, Scale(1), look_);

    StepAppLights();
    for (int number = pages_.First(page_); number < pages_.End(page_); ++number) {
        const Item& item = items_[number];
        const Box& b = item.box;
        const float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
        auto square = [&](float side) {
            side = std::min({side, b.w, b.h});
            return Box{std::round(cx - side / 2), std::round(cy - side / 2), side, side};
        };
        const bool over = number == over_;
        switch (item.part) {
            case Part::kStart: {
                if (over) c.Fill(square(Scale(kStart - 7)), Scale(12), bloom::Flat(look_.plane1));
                const int side = std::min(
                    int(std::min(b.w, b.h)),
                    int(std::lround(Scale(options_.start == StartButton::kWindows ? kWindowsMarkSize : kFlower))));
                if (mark_.size() != size_t(side) * side) DrawMark(side);
                c.Picture(mark_, side, std::min(int(std::lround(cx)) - side / 2, int(b.Right()) - side),
                          std::min(int(std::lround(cy)) - side / 2, int(b.Bottom()) - side));
                break;
            }
            case Part::kSearch:
            case Part::kTaskView:
            case Part::kWidgets: {
                if (over) c.Fill(square(Scale(kStart - 7)), Scale(12), bloom::Flat(look_.plane1));
                const auto glyph = item.part == Part::kSearch     ? L"\uE721"
                                   : item.part == Part::kTaskView ? L"\uE7C4"
                                                                  : L"\uF034";
                c.Glyph(glyph, b, std::min({b.w, b.h, Scale(kShellIcon)}), look_.text);
                break;
            }
            case Part::kDesktop: {
                // As on Windows' own taskbar the corner shows nothing until the pointer is over it:
                // a line that always stands there reads as a divider at the end of the pill.
                if (!over) break;
                const float line = std::min({b.w, b.h, std::max(1.f, std::round(Scale(2)))});
                const float length = std::min(Scale(24), (Side() ? b.w : b.h) * .6f);
                const float w = Side() ? length : line, h = Side() ? line : length;
                c.Fill({cx - w / 2, cy - h / 2, w, h}, line / 2, bloom::Flat(look_.text));
                break;
            }
            case Part::kApp:
                DrawSlot(c, number);
                break;
            case Part::kUsage:
                DrawMeter(c, item);
                break;
            case Part::kSong:
                DrawSong(c, item);
                break;
            case Part::kCall: {
                if (over) c.Fill(b, std::min(b.w, b.h) / 2, bloom::Flat(look_.plane1));
                const auto& call = shown_.call;
                const auto time = bloom::ClockWords((media::Now() - int64_t(call.start)) / 10'000'000);
                const float icon = std::min({Scale(kCallIcon), b.w, b.h});
                const float left = Side() || item.shortened ? cx - icon / 2 : b.x + Scale(kCallGap);
                const float top = !Side() || item.shortened ? cy - icon / 2 : b.y + Scale(4);
                if (call.icon)
                    c.Icon(call.icon.get(), int(icon), int(std::round(left)), int(std::round(top)));
                else
                    c.Glyph(L"\uE717", {left, top, icon, icon}, icon * .7f, look_.text);
                if (item.shortened) break;
                const float after = left + icon + Scale(kCallGap);
                const Box label = Side() ? Box{b.x, top + icon, b.w, b.Bottom() - top - icon}
                                         : Box{after, b.y, b.Right() - after, b.h};
                c.Text(time, label, Scale(Side() ? kCallSideText : kCallText), kClockWeight, look_.text);
                break;
            }
            case Part::kMic: {
                const Box key = square(Scale(kMicSide - 2));
                const bool off = shown_.call.muted;
                c.Fill(key, key.w / 2, bloom::Flat(off ? look_.text : over ? look_.plane2 : look_.plane1));
                const auto ink = off ? (options_.dark ? bloom::kDarkInk : bloom::kOffWhite) : look_.text;
                c.Glyph(off ? L"\uF781" : L"\uE720", key, key.w * .48f, item.enabled ? ink : look_.faint);
                break;
            }
            case Part::kSongKey:
                if (splitSong_) {
                    const wchar_t* glyphs[] = {L"\uE892", shown_.song.playing ? L"\uE769" : L"\uE768", L"\uE893"};
                    if (over && item.enabled) c.Fill(square(Scale(kTrayCell - 4)), Scale(8), bloom::Flat(look_.plane1));
                    c.Glyph(glyphs[item.index], b, Scale(14), item.enabled ? look_.text : look_.quiet);
                }
                break;
            case Part::kSign: {
                const system_signs::Sign& sign = shown_.signs[item.index];
                if (over) c.Fill(square(Scale(kTrayCell - 4)), Scale(8), bloom::Flat(look_.plane1));
                if (sign.glyph.empty())
                    c.Text(sign.text, b, Scale(12), kClockWeight, look_.text);
                else
                    c.Glyph(sign.glyph, b, Scale(kTrayIcon), look_.text);
                break;
            }
            case Part::kTrayMore: {
                const bool open = tray_.Window();
                const bool forward = (edge_ == Edge::kBottom || edge_ == Edge::kLeft) != open;
                const auto glyph = Side() ? (forward ? L"\uE76C" : L"\uE76B") : (forward ? L"\uE70E" : L"\uE70D");
                if (over || open) c.Fill(square(Scale(kTrayCell - 4)), Scale(8), bloom::Flat(look_.plane1));
                c.Glyph(glyph, b, std::min({Scale(14), b.w, b.h}), look_.text);
                break;
            }
            case Part::kTray: {
                const TrayIcon& icon = shown_.tray[item.index];
                const float box = std::max(1.f, std::min({b.w, b.h, Scale(kTrayCell)}) - Scale(2));
                if (over) c.Fill(square(box), Scale(8), bloom::Flat(look_.plane1));
                const int side = WidgetSide(std::min(b.w, b.h), Scale(1));
                const int x = int(std::lround(cx - side * .5f)), y = int(std::lround(cy - side * .5f));
                if (icon.widget != Widget::kOther) {
                    auto& drawing = widgetDrawings_[item.index];
                    drawing.Fit(icon, side);
                    if (!drawing.pixels.empty()) c.Picture(drawing.pixels, side, x, y);
                } else if (icon.icon && side > 0)
                    c.Icon(icon.icon.get(), side, x, y);
                break;
            }
            case Part::kClock: {
                if (over && b.w > Scale(4)) {
                    const float height = Side() ? b.h : std::min(b.h, Scale(36));
                    c.Fill({b.x + Scale(2), cy - height / 2, b.w - Scale(4), height}, Scale(8),
                           bloom::Flat(look_.plane1));
                }
                if (shown_.clockRoom.seconds) clockBack_.Keep(c, b);
                clockInk_.Draw(c, b, dpi_, Side(), shown_.clock, shown_.day, shown_.clockRoom.seconds, look_);
                break;
            }
        }
        DrawFocus(c, number);
    }
    DrawTurns(c);

    GdiFlush();
    Place();
    PictureHead& head = picture_->Head();
    head.radius = radius;
    head.material = {look_.frost, look_.haze, options_.blur, sheet_->HasGlass()};
    head.shown = IsWindowVisible(Window());
    InterlockedIncrement(&head.drawing);
    Tell();
    options_.Capture(c);
}

}  // namespace own
