// SPDX-License-Identifier: GPL-3.0-only
#include "pill_detail.h"

#include <utility>
#include <shobjidl.h>

#include "access.h"
#include "badge_rules.h"
#include "edit_link.h"
#include "meter.h"
#include "widget_pixels.h"
#include "running_clock.h"
#include "names.h"

namespace own {

using namespace pill_detail;

namespace {
float TrayLength(Widget widget, bool side) {
    if (side) return kTrayCell;
    switch (widget) {
        case Widget::kBrightness:
            return 41;
        case Widget::kCoffee:
            return 34;
        case Widget::kMemory:
            return 39;
        default:
            return kTrayCell;
    }
}

std::wstring NameOf(const Button& b) {
    std::wstring name = b.app.name;
    if (name.empty()) name = b.windows.empty() ? b.app.id : b.windows.front().title;
    if (b.windows.size() > 1) name += L", " + std::to_wstring(b.windows.size()) + L" windows";
    for (const AppWindow& w : b.windows)
        if (w.flashing) name += L", needs attention";
    const auto [progress, overlay] = badge::Choose(b.badges);
    if (overlay && !overlay->overlayText.empty()) name += L", " + overlay->overlayText;
    if (progress && progress->measured) name += L", " + std::to_wstring(progress->progress) + L" %";
    if (progress && progress->progressState == TBPF_ERROR) name += L", stopped by an error";
    return name;
}

const wchar_t* SongKeyName(int key) {
    constexpr bloom::Phrase kNames[song_cell::kKeys] = {
        {L"이전 곡", L"Previous", L"前の曲", L"上一首"},
        {L"재생/일시정지", L"Play/pause", L"再生/一時停止", L"播放/暂停"},
        {L"다음 곡", L"Next", L"次の曲", L"下一首"}};
    return Say(kNames[key]);
}

const wchar_t* ShellName(Part part) {
    return part == Part::kSearch ? bloom::Say({L"검색", L"Search", L"検索", L"搜索"})
                                 : bloom::Say({L"바탕 화면 보기", L"Show desktop", L"デスクトップを表示", L"显示桌面"});
}

std::wstring NameOf(const media::Song& song) {
    if (song.title.empty() && song.artist.empty())
        return bloom::Say({L"미디어 플레이어", L"Media player", L"メディアプレーヤー", L"媒体播放器"});
    return song.title + (song.title.empty() || song.artist.empty() ? L"" : L", ") + song.artist;
}
}  // namespace

float Pill::MeterLength(const usage::Meter& m) const {
    return meter::Length({options_, look_, tones_, dpi_, Side()}, m);
}

// The two settings measure from the resting ink, not the hit rectangles. Hover never moves the row.
void Pill::SpaceUsage(size_t first, size_t end, float& length) {
    const auto inset = [&](const Item& item) {
        const float along = Side() ? item.box.h : item.box.w;
        const float room = std::min(item.box.w, item.box.h);
        auto centered = [&](float size) { return (along - std::min(room, Scale(size))) / 2; };
        switch (item.part) {
            case Part::kApp: {
                const Button& b = shown_.buttons[item.index];
                return centered(float(!b.app.folder && !b.windows.empty() ? PlateSide(options_) : AppSide(options_)));
            }
            case Part::kStart:
                return centered(options_.start == StartButton::kWindows ? kWindowsMarkSize : kFlower);
            case Part::kSearch:
            case Part::kTaskView:
            case Part::kWidgets:
                return centered(kShellIcon);
            case Part::kTrayMore:
                return centered(kChevronInk);
            case Part::kTray: {
                const int size = WidgetSide(room, Scale(1));
                auto& drawing = widgetDrawings_[item.index];
                drawing.Fit(shown_.tray[item.index], size);
                // A tray bitmap centres its ink on a transparent square.
                int blank = size;
                for (int i = 0; i < int(drawing.pixels.size()) && blank; ++i)
                    if (drawing.pixels[i] >> 24) blank = std::min(blank, Side() ? i / size : i % size);
                return (along - size) / 2 + (blank == size ? 0 : blank);
            }
            case Part::kSign: {
                const auto& sign = shown_.signs[item.index];
                if (Side() || !sign.glyph.empty()) return centered(kTrayIcon);
                return std::max(0.f, (along - TextWidth(sign.text, Scale(12), kClockWeight)) / 2);
            }
            case Part::kClock:
                return Side() ? 0.f : Scale(clock_face::kPadding / 2);
            case Part::kCall:
                return Scale(kCallGap + (Side() ? 4 : kCallGap));
            case Part::kSong:
                return Scale(kSongApart) + (song_.high - song_.dial) / 2;
            case Part::kDesktop:
                return along + Scale(kPadding);
            default:
                return 0.f;
        }
    };
    const float before =
        std::max(0.f, Scale(float(options_.usageBefore)) - (first ? inset(items_[first - 1]) : Scale(kPadding)));
    const float after =
        std::max(0.f, Scale(float(options_.usageAfter)) - (end < items_.size() ? inset(items_[end]) : Scale(kPadding)));
    for (size_t i = first; i < items_.size(); ++i) {
        Box& b = items_[i].box;
        (Side() ? b.y : b.x) += before + (i >= end ? after : 0);
    }
    length += before + after;
}

// Along the bar first, as if it were at the bottom; a side bar is the same with x and y exchanged.
void Pill::Layout(const Shown* next) {
    const auto remember = [&](int n) {
        if (n < 0 || n >= int(items_.size())) return std::pair{Part::kStart, -1};
        const Item& i = items_[n];
        return std::pair{i.part, next ? Match(i, shown_, *next) : i.index};
    };
    const int firstWas = pages_.First(page_);
    const bool atEnd = page_ > 0 && page_ == pages_.Last();
    const auto focus = remember(focused_), hover = remember(over_), anchor = remember(firstWas > 0 ? firstWas : -1);
    const auto held = remember(press_.from), file = remember(fileItem_);
    if (press_.from >= 0 && next) {
        const auto* source = AppAt(press_.from);
        if (held.second < 0 || !source || source->pinned != next->buttons[held.second].pinned)
            CancelApp(true, false);
        else if (!std::equal(
                     shown_.buttons.begin(), shown_.buttons.end(), next->buttons.begin(), next->buttons.end(),
                     [](const Button& a, const Button& b) { return a.app.id == b.app.id && a.pinned == b.pinned; })) {
            press_.preview = {};
            press_.to = -1;
        }
    }
    const RECT hoverBox = over_ < 0 ? RECT{} : OnScreen(items_[over_]);
    if (next) {
        shown_ = *next;
        SizeIcons();
    }
    items_.clear();
    const RECT m = Whole(monitor_);
    const int from = Side() ? m.top : m.left, to = Side() ? m.bottom : m.right;
    const int margin = int(std::lround(Scale(kMargin)));
    const auto along = overflow::Space(to - from, margin);
    const auto across = overflow::Space(Side() ? m.right - m.left : m.bottom - m.top, margin);
    const float high = std::min(float(across.room), std::round(Scale(float(options_.height) - 2 * kMargin)));
    const float cell = Scale(float(AppSide(options_) + options_.spacing));
    float at = Scale(kPadding);
    auto add = [&](Part part, int index, float length, std::wstring name) {
        Box box = Side() ? Box{0, at, high, length} : Box{at, 0, length, high};
        items_.push_back({part, index, box, std::move(name)});
        at += length;
    };
    if (options_.start != StartButton::kHidden)
        add(Part::kStart, 0, Scale(kStart),
            options_.start == StartButton::kBloom ? L"Bloom" : bloom::Say({L"시작", L"Start", L"スタート", L"开始"}));
    if (buttons_.search && !options_.hideSearch) add(Part::kSearch, 0, Scale(kStart), ShellName(Part::kSearch));
    if (!buttons_.taskView.empty()) add(Part::kTaskView, 0, Scale(kStart), buttons_.taskView);
    if (!buttons_.widgets.empty()) add(Part::kWidgets, 0, Scale(kStart), buttons_.widgets);
    for (size_t i = 0; i < shown_.buttons.size(); i++) add(Part::kApp, int(i), cell, NameOf(shown_.buttons[i]));
    const size_t firstMeter = items_.size();
    if (!shown_.meters.empty()) {
        for (size_t i = 0; i < shown_.meters.size(); i++) {
            const usage::Meter& m = shown_.meters[i];
            if (i) at += Scale(meter::Apart(options_.usageShape));
            add(Part::kUsage, int(i), Scale(MeterLength(m)), m.accessible.empty() ? m.title : m.accessible);
        }
    }
    // The tray as Windows has it: the arrow that opens the other icons, then the icons that stay out.
    const bool more = std::any_of(shown_.tray.begin(), shown_.tray.end(),
                                  [](const TrayIcon& icon) { return !icon.hidden && icon.widget == Widget::kOther; });
    if (more) add(Part::kTrayMore, 0, Scale(kTrayCell), tray_.Name());
    for (size_t i = 0; i < shown_.tray.size(); i++) {
        const TrayIcon& icon = shown_.tray[i];
        if (!icon.hidden && icon.widget != Widget::kOther)
            add(Part::kTray, int(i), Scale(TrayLength(icon.widget, Side())), icon.tip);
    }
    // Windows' bell stands after its clock.
    auto signs = [&](bool bell) {
        for (size_t i = 0; i < shown_.signs.size(); i++)
            if ((shown_.signs[i].kind == system_signs::Kind::kBell) == bell)
                add(Part::kSign, int(i), Scale(kTrayCell), shown_.signs[i].name);
    };
    signs(false);
    clockSlot_ = -1;
    if (options_.clock != Clock::kHidden && !shown_.clock.empty()) {
        const Part before = items_.empty() ? Part::kStart : items_.back().part;
        if (before == Part::kTrayMore || before == Part::kTray || before == Part::kSign) at += Scale(kBeforeClock);
        clockSlot_ = int(items_.size());
        add(Part::kClock, 0, clock_face::Length(shown_.clock, shown_.day, shown_.clockRoom, Side(), Scale(1)),
            shown_.clock + L", " + shown_.date);
    }
    signs(true);
    // The call and the song come after the clock, the call first: what plays is the last thing on the pill.
    if (shown_.call.start) {
        at += Scale(kCallGap);
        const auto& call = shown_.call;
        const float width = TextWidth(L"0:00:00", Scale(kCallText), kClockWeight) + Scale(kCallIcon + 3 * kCallGap);
        add(Part::kCall, 0, Side() ? Scale(kCallIcon + 2 * kCallGap + kCallSideText) : width,
            bloom::Say({L"Discord 통화 중", L"In a Discord call", L"Discordで通話中", L"Discord 通话中"}));
        add(Part::kMic, 0, Scale(kMicSide),
            call.muted ? bloom::Say({L"마이크 켜기", L"Unmute microphone", L"マイクのミュート解除", L"取消麦克风静音"})
                       : bloom::Say({L"마이크 끄기", L"Mute microphone", L"マイクをミュート", L"麦克风静音"}));
        items_.back().enabled = call.speaks;
        at += Scale(kCallGap);
    }
    splitSong_ = false;
    if (shown_.song.there) {
        const media::Song& song = shown_.song;
        song_ = song_cell::Measure(song, options_, Scale(1), Side());
        at += Scale(kSongApart);
        // Its keys have places of their own, beside it and not on it, whether they are to be seen or not.
        add(Part::kSong, 0, song_.key > 0 ? song_.keys : song_.wide, NameOf(song));
        for (int i = 0; song_.key > 0 && i < song_cell::kKeys; i++) {
            const bool last = i == song_cell::kKeys - 1;
            add(Part::kSongKey, i, last ? song_.wide - song_.keys - float(i) * song_.key : song_.key, SongKeyName(i));
            items_.back().enabled = song_cell::Can(song, i);
        }
        at += Scale(kSongApart);
    }
    // The last logical cell, not a second hit surface at the screen edge or over the clock.
    if (desktop_) add(Part::kDesktop, 0, Scale(kDesktopCell), ShellName(Part::kDesktop));
    if (!shown_.meters.empty()) SpaceUsage(firstMeter, firstMeter + shown_.meters.size(), at);
    at += Scale(kPadding);
    const int natural = int(std::lround(at)), thick = int(high);
    const int length = std::min(natural, along.room);
    pages_.Reset(int(items_.size()), length, int(std::lround(Scale(kPageButton))));
    if (natural > length) Paginate(high);
    const int first = options_.align == Align::kStart ? from + along.inset
                      : options_.align == Align::kEnd ? to - along.inset - length
                                                      : (from + to - length) / 2;
    const int inset = across.inset;
    switch (edge_) {
        case Edge::kBottom:
            place_ = {first, m.bottom - inset - thick, first + length, m.bottom - inset};
            break;
        case Edge::kTop:
            place_ = {first, m.top + inset, first + length, m.top + inset + thick};
            break;
        case Edge::kLeft:
            place_ = {m.left + inset, first, m.left + inset + thick, first + length};
            break;
        case Edge::kRight:
            place_ = {m.right - inset - thick, first, m.right - inset, first + length};
            break;
    }
    SetPropW(Window(), kPillDepth, HANDLE(MAKELPARAM(inset + thick, Side())));
    const auto restore = [&](const auto& key, int fallback) {
        if (key.second >= 0)
            for (int n = 0; n < int(items_.size()); ++n)
                if (items_[n].part == key.first && items_[n].index == key.second) return n;
        return std::min(fallback, int(items_.size()) - 1);
    };
    focused_ = restore(focus, focused_);
    // Start and shell buttons can appear ahead of a captured app. Keep its drag in logical slots.
    if (press_.from >= 0) {
        const int shift = restore(held, -1) - press_.from;
        for (auto* slot : {&press_.from, &press_.to, &press_.preview.slot, &press_.preview.target})
            if (*slot >= 0) *slot += shift;
    }
    if (fileItem_ >= 0) fileItem_ = restore(file, -1);
    if (focused_ >= 0)
        page_ = pages_.PageOf(focused_);
    else if (atEnd)
        page_ = pages_.Last();
    else
        page_ = firstWas ? pages_.PageOf(restore(anchor, firstWas)) : 0;
    if (!pages_.Last()) wheel_ = overTurn_ = 0;
    if (over_ >= 0) {
        const int now = restore(hover, -1);
        const RECT r = now >= 0 ? OnScreen(items_[now]) : RECT{};
        if (now != over_ || pages_.PageOf(now) != page_ || !EqualRect(&r, &hoverBox))
            PauseHover();
        else if (tip_.Visible())
            Describe(items_[now]);
    }
    PublishPage();
}

void Pill::Paginate(float high) {
    // Keep the full title and transport together if they can stand on one page. On a still shorter
    // edge give the keys their own slots rather than dropping them with the title.
    splitSong_ = shown_.song.there && song_.key > 0 && song_.wide > pages_.Room();
    if (splitSong_) song_ = song_cell::Measure(shown_.song, options_, Scale(1), true);
    auto start = [&](const Box& b) { return int(std::lround(Side() ? b.y : b.x)); };
    auto end = [&](const Box& b) { return int(std::lround(Side() ? b.Bottom() : b.Right())); };
    int previous = 0;
    for (int i = 0; i < int(items_.size());) {
        const Part part = items_[i].part;
        const bool callFits = part == Part::kCall && end(items_[i + 1].box) - start(items_[i].box) <= pages_.Room();
        const int count = callFits ? 2 : part == Part::kSong && song_.key > 0 ? 1 + song_cell::kKeys : 1;
        const int begin = start(items_[i].box), stop = end(items_[i + count - 1].box);
        int width = stop - begin;
        if (splitSong_ && part == Part::kSong) width = int(song_.wide);
        if (splitSong_ && part == Part::kSongKey) width = int(std::lround(Scale(kTrayCell)));
        auto slot = pages_.Add(i, width, begin - previous);
        if (part == Part::kDesktop) slot.at = pages_.Button() + pages_.Room() - slot.length;
        items_[i].shortened = width > slot.length;
        for (int j = i; j < i + count; ++j) {
            Box& b = items_[j].box;
            const float pos = float(slot.at + start(b) - begin);
            const float size = float(count == 1 ? slot.length : end(b) - start(b));
            b = Side() ? Box{0, pos, high, size} : Box{pos, 0, size, high};
        }
        previous = stop;
        i += count;
    }
}

void Pill::PublishPage() {
    const int first = pages_.First(page_), end = pages_.End(page_);
    visible_.clear();
    if (pages_.Last()) {
        // Automation and the editing outlines share the same row, including the two navigation signs.
        const float button = float(pages_.Button());
        const float w = float(place_.right - place_.left), h = float(place_.bottom - place_.top);
        if (button)
            visible_.push_back(
                {Part::kSign, -1, Side() ? Box{0, 0, w, button} : Box{0, 0, button, h}, Say(kPrevious), page_ > 0});
        visible_.insert(visible_.end(), items_.begin() + first, items_.begin() + end);
        if (button)
            visible_.push_back({Part::kSign, -2, Side() ? Box{0, h - button, w, button} : Box{w - button, 0, button, h},
                                Say(kNext), page_ < pages_.Last()});
    }
    const RECT monitor = pages_.Last() ? Whole(monitor_) : RECT{};
    std::vector<TrayIcon> current;
    bool checked = false;
    for (int n = 0; n < int(items_.size()); ++n) {
        const auto& item = items_[n];
        if (item.part != Part::kTray) continue;
        auto& icon = shown_.tray[item.index];
        if (n >= first && n < end) {
            icon.place = OnScreen(item);
        } else {
            // All pills received the same snapshot. Another monitor may already have replaced this anchor.
            if (IsRectEmpty(&icon.place) || !PtInRect(&monitor, {icon.place.left, icon.place.top})) continue;
            if (!checked) {
                current = front::Icons();
                checked = true;
            }
            if (std::none_of(current.begin(), current.end(), [&](const auto& live) {
                    return live.registration == icon.registration && EqualRect(&live.place, &icon.place);
                }))
                continue;
            icon.place = {};
        }
        front::SetPlace(icon, icon.place);
    }
    if (tray_.Window()) tray_.Refresh();
}

void Pill::GoTo(int page, int focus) {
    const bool change = page_ != page;
    focused_ = focus;
    if (change) {
        PauseHover();
        CancelOpeningMenu();
        page_ = page;
        PublishPage();
        SongMoves();
    }
    Draw();
    if (change) {
        access::Changed(Window());
        edit::Changed(*this);
    }
    if (Focused() >= 0) access::Focused(Window(), Focused());
}

void Pill::FocusItem(int item) {
    if (item >= 0 && item < int(items_.size())) GoTo(pages_.PageOf(item), item);
}

void Pill::Turn(int step) {
    const int page = std::clamp(page_ + step, 0, pages_.Last());
    if (page == page_) return;
    GoTo(page, focused_ < 0 ? -1 : step > 0 ? pages_.First(page) : pages_.End(page) - 1);
}

int Pill::TurnAt(POINT at) const {
    if (!sheet_->Contains(at)) return 0;
    if (!pages_.HasButtons()) return 0;
    const POINT source = sheet_->Source();
    at.x += source.x;
    at.y += source.y;
    const int width = place_.right - place_.left, height = place_.bottom - place_.top;
    if (at.x < 0 || at.y < 0 || at.x >= width || at.y >= height) return 0;
    return pages_.TurnAt(Side() ? at.y : at.x);
}

bool Pill::CanDragTurn(int step) const {
    const int page = page_ + step;
    if (!step || page < 0 || page > pages_.Last() || editing_ != edit::View::kEnd || !there_) return false;
    if (fileOver_) return true;
    // Do not offer a page on which TrackApp could only clamp the drop to a hidden slot.
    const auto* source = AppAt(press_.from);
    const auto* neighbour = AppAt(step > 0 ? pages_.First(page) : pages_.End(page) - 1);
    return press_.dragging && source && neighbour && source->pinned == neighbour->pinned &&
           !running::IsRunning(source->app) && !running::IsRunning(neighbour->app);
}

void Pill::DragAt(const POINT* at) {
    int step = at ? TurnAt(*at) : 0;
    if (!CanDragTurn(step)) step = 0;
    if (step == dragTurn_) return;
    dragTurn_ = step;
    if (step)
        SetTimer(Window(), kTurnTimer, kTurnMs, nullptr);
    else
        KillTimer(Window(), kTurnTimer);
}

void Pill::DrawTurns(Canvas& c) {
    if (!pages_.HasButtons()) return;
    for (const Item* item : {&visible_.front(), &visible_.back()}) {
        const bool previous = item == &visible_.front();
        const auto glyph = Side() ? (previous ? L"\uE70E" : L"\uE70D") : (previous ? L"\uE76B" : L"\uE76C");
        const Box& b = item->box;
        if (item->enabled && (dragTurn_ ? dragTurn_ : overTurn_) == (previous ? -1 : 1)) {
            const float side = std::min({Scale(kTrayCell - 4), b.w, b.h});
            c.Fill({b.x + (b.w - side) / 2, b.y + (b.h - side) / 2, side, side}, Scale(8), bloom::Flat(look_.plane1));
        }
        const float size = std::min({Scale(14), b.w, b.h});
        c.Glyph(glyph, b, size, item->enabled ? look_.text : look_.quiet);
    }
}

RECT Pill::OnScreen(const Item& item) const {
    const Box& b = item.box;
    // ItemAt and the editor both use half-open intervals: the first included and excluded pixels round up.
    return {place_.left + LONG(std::ceil(b.x)), place_.top + LONG(std::ceil(b.y)),
            place_.left + LONG(std::ceil(b.Right())), place_.top + LONG(std::ceil(b.Bottom()))};
}

void Pill::Place() {
    if (!picture_) return;
    PictureHead& head = picture_->Head();
    if (head.width != place_.right - place_.left || head.height != place_.bottom - place_.top) return;
    // The guard takes over with a complete, reachable bar even if this process exits halfway through a slide.
    head.place = place_;
    RECT paper = place_;
    const POINT away = Away();
    OffsetRect(&paper, away.x, away.y);
    if (!sheet_->Paint(picture_->Paper().Dc(), paper, Whole(monitor_), Radius(), BarOpacity()))
        head.shown = IsWindowVisible(Window());
}

}  // namespace own
