// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#include "canvas.h"
#include "wall_clock.h"

namespace own::clock_face {

// A direction mark must not hide the punctuation between two digits in a side clock.
inline std::vector<std::wstring> Lines(std::wstring text) {
    std::erase_if(text, [](wchar_t c) { return c == L'\u200E' || c == L'\u200F'; });
    std::vector<std::wstring> lines(1);
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t ch = text[i];
        const bool join = i && i + 1 < text.size() && iswpunct(ch) && iswdigit(text[i - 1]) && iswdigit(text[i + 1]);
        if (ch == L':' || join || wall_clock::Space(ch)) {
            if (!lines.back().empty()) lines.emplace_back();
        } else {
            lines.back() += ch;
        }
    }
    if (lines.back().empty()) lines.pop_back();
    for (auto& line : lines)
        if (line.size() == 1 && iswdigit(line[0])) line.insert(0, 1, L'0');
    return lines;
}

inline float Width(const std::wstring& time, const wall_clock::Samples& room, float size, const wchar_t* face) {
    const auto measure = [&](const auto& s) { return TextWidth(s, size, FW_NORMAL, face); };
    if (room.morning.empty()) return measure(time);
    return std::max(measure(room.morning), measure(room.evening));
}

inline constexpr auto kFace = L"Segoe UI";
inline constexpr float kTime = 15, kTimeWithDay = 14, kDay = 12, kSideTime = 13, kSideDay = 9.5f;
inline constexpr float kPadding = 20, kPitch = 16, kDayPitch = 14;

inline float Length(const std::wstring& time,
                    const std::wstring& day,
                    const wall_clock::Samples& room,
                    bool side,
                    float scale) {
    if (side) {
        const size_t rows = room.morning.empty() ? Lines(time).size()
                                                 : std::max(Lines(room.morning).size(), Lines(room.evening).size());
        return (kPitch * float(std::max(size_t(2), rows)) + (day.empty() ? 0 : kDayPitch)) * scale;
    }
    const float width = Width(time, room, (day.empty() ? kTime : kTimeWithDay) * scale, kFace);
    const auto date = [&](const std::wstring& text) { return TextWidth(text, kDay * scale, FW_NORMAL, kFace); };
    return (day.empty() ? width : std::max({width, date(day), date(room.date)})) + kPadding * scale;
}

// Keep the background with its glass, rim and hover state. A tick replaces only the clock's ink, without
// repainting icons or moving anything. Both papers are 32-bit DIBs; source-copy preserves the alpha channel.
class Background {
public:
    void Keep(Canvas& paper, Box box) {
        const int x = int(std::floor(box.x)), y = int(std::floor(box.y));
        const int w = int(std::ceil(box.Right())) - x, h = int(std::ceil(box.Bottom())) - y;
        if (!saved_ || saved_->Width() != w || saved_->Height() != h) saved_ = std::make_unique<Canvas>(w, h);
        if (!BitBlt(saved_->Dc(), 0, 0, w, h, paper.Dc(), x, y, SRCCOPY)) saved_.reset();
    }

    bool Restore(Canvas& paper, Box box) const {
        if (!saved_) return false;
        const int x = int(std::floor(box.x)), y = int(std::floor(box.y));
        return BitBlt(paper.Dc(), x, y, saved_->Width(), saved_->Height(), saved_->Dc(), 0, 0, SRCCOPY);
    }

private:
    std::unique_ptr<Canvas> saved_;
};

class Tray {
public:
    void Draw(Canvas& c,
              Box box,
              UINT dpi,
              bool side,
              const std::wstring& time,
              const std::wstring& day,
              bool seconds,
              const bloom::Look& look) {
        const bool two = !day.empty();
        const float scale = float(dpi) / 96;
        const float cx = box.x + box.w / 2, cy = box.y + box.h / 2;
        const float dayRoom = side && two ? std::min(box.h / 3, kDayPitch * scale) : 0;
        if (dpi_ != dpi || width_ != box.w || height_ != box.h || time_ != time || day_ != day) {
            const bool dateChanged = dpi_ != dpi || width_ != box.w || height_ != box.h || day_ != day;
            dpi_ = dpi;
            width_ = box.w;
            height_ = box.h;
            time_ = time;
            day_ = day;
            const float room = std::max(1.f, box.w - 2 * scale);
            const auto line = [&](const std::wstring& text, float dips, float high) {
                const float size = std::min(dips * scale, high);
                const float width = TextWidth(text, size, FW_NORMAL, kFace);
                return Letters(text, size, FW_NORMAL, kFace, width > room ? room / width : 1);
            };
            if (side) {
                auto parts = Lines(time);
                const float pitch = (box.h - dayRoom) / float(std::max(size_t(1), parts.size()));
                second_ = parts.size();
                int fields = 0;
                for (size_t i = 0; i < parts.size(); ++i)
                    if (parts[i].find_first_of(L"0123456789") != std::wstring::npos && ++fields == 3) second_ = i;
                if (seconds && second_ < parts.size()) {
                    // The seconds sit under the short time, including a trailing day-period marker.
                    std::rotate(parts.begin() + second_, parts.begin() + second_ + 1, parts.end());
                    second_ = parts.size() - 1;
                }
                const bool resized = dateChanged || parts.size() != parts_.size();
                rows_.resize(parts.size());
                for (size_t i = 0; i < parts.size(); ++i)
                    if (resized || parts_[i] != parts[i]) rows_[i] = line(parts[i], kSideTime, pitch);
                parts_ = std::move(parts);
            } else {
                rows_.clear();
                rows_.push_back(line(time, two ? kTimeWithDay : kTime, box.h / (two ? 2.f : 1.f)));
            }
            if (two && dateChanged) lower_ = line(day, side ? kSideDay : kDay, side ? dayRoom : box.h / 2);
        }
        // Centre the visible numerals, not the font's line box with its unused descenders.
        const auto draw = [&](const Lettering& line, float y, uint32_t colour) {
            c.Shade(line, int(std::lround(cx - line.ink.SeenMidX())), int(std::lround(y - line.ink.HardMidY())),
                    colour);
        };
        if (rows_.empty()) return;
        if (side) {
            const float pitch = (box.h - dayRoom) / float(rows_.size());
            for (size_t i = 0; i < rows_.size(); ++i)
                draw(rows_[i], box.y + (float(i) + .5f) * pitch, seconds && i == second_ ? look.dim : look.text);
            if (two) draw(lower_, box.Bottom() - dayRoom / 2, look.dim);
            return;
        }
        const auto& upper = rows_.front();
        if (!two) return draw(upper, cy, look.text);
        const float top = upper.ink.bottom.hard - upper.ink.top.hard;
        const float bottom = lower_.ink.bottom.hard - lower_.ink.top.hard;
        const float gap = std::clamp(box.h - top - bottom - 2 * scale, 0.f, 5 * scale);
        draw(upper, cy - (bottom + gap) / 2, look.text);
        draw(lower_, cy + (top + gap) / 2, look.dim);
    }

private:
    UINT dpi_ = 0;
    float width_ = 0, height_ = 0;
    std::wstring time_, day_;
    size_t second_ = 0;
    std::vector<std::wstring> parts_;
    std::vector<Lettering> rows_;
    Lettering lower_;
};

}  // namespace own::clock_face
