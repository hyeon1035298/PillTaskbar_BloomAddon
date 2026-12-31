// SPDX-License-Identifier: GPL-3.0-only
// What is seen of a pill that hides: small islands at its edge with what the settings put on them (island_line.h), one
// that has a place of its own along the edge and one in each corner. A press on one, or the pointer over it, brings the
// pill out. The measures are the add-on's.
#pragma once

#include <windows.h>

#include <array>
#include <memory>

#include "canvas.h"
#include "edit_layout.h"
#include "load.h"
#include "options.h"

namespace own {

struct Shown;

class Island {
public:
    // `pill` hears of the pointer by kMsgIsland.
    Island(HWND pill, Edge edge, const Options& options, HMONITOR monitor);
    ~Island();
    Island(const Island&) = delete;

    // `monitor`: in pixels. One with nothing to show is not there. `shown` is read again while the islands are seen.
    void Draw(const Shown& shown, const RECT& monitor, UINT dpi);
    void TickClock();
    void Seen(bool seen);
    void Morph(const RECT& pill, float radius, uint32_t tint, float progress);
    bool Contains(POINT screen) const;
    bool Under(POINT screen) const { return !Crossing(screen) && Contains(screen); }
    bool There() const;  // whether any has something to show
    bool Dragging() const { return dragging_; }
    void Configure(Edge edge, const Options& options);
    void Button(UINT message, WPARAM keys, POINT screen, HWND source = nullptr);  // null: the edge strip
    void Edit(bool held);
    void Parts(edit::Layout& layout) const;

private:
    static constexpr int kSlots = 3;  // as in Slot
    struct Body {
        HWND window = nullptr;           // null: the settings put nothing on it
        std::unique_ptr<Canvas> canvas;  // null: there is nothing to show now
        std::vector<edit::Section> sections;
        POINT at{};
        bool over = false;
        bool Contains(POINT screen) const;
    };

    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l);
    void Paint(const Body& body, float opacity = 1);
    void UpdateClock();
    void Hover(bool over);
    void Tick();
    float Fade() const;
    bool Crossing(POINT at) const;
    void Again();
    bool Side() const { return edge_ == Edge::kLeft || edge_ == Edge::kRight; }
    int Along(POINT point) const { return Side() ? point.y : point.x; }
    int Origin() const { return Side() ? monitor_.top : monitor_.left; }
    int Offset() const;
    void MoveMiddle();
    void Drag(POINT point);
    void FinishDrag(bool keep);
    void Save(int at);
    void Flush(bool retry);

    HWND pill_;
    Edge edge_;
    Options options_;
    std::wstring id_, name_;
    int place_ = 500;  // displayed thousandths; a drag keeps its own pixel offset until release
    int room_ = 0, first_ = 0, last_ = 0;
    int grab_ = 0, offset_ = 0, physical_ = 0;
    bool dragging_ = false, suppressUp_ = false, retry_ = false;
    std::array<Body, kSlots> bodies_;
    HWND overlay_ = nullptr, hoverWindow_ = nullptr;
    std::unique_ptr<Canvas> content_, frame_;
    double hoverAt_ = 0;
    float hoverFrom_ = 0;
    bool hovered_ = false, morphing_ = false;
    HWND clock_ = nullptr;  // the body whose timer asks for the memory and the processor
    load::Figures load_;    // as drawn
    const Shown* shown_ = nullptr;
    RECT monitor_{};
    UINT dpi_ = 96;
    bool seen_ = false;
    bool clockDirty_ = false;
    bool editing_ = false;
};

}  // namespace own
