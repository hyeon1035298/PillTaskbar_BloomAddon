// SPDX-License-Identifier: GPL-3.0-only
// All measurements are along one edge, in physical pixels.
#pragma once

#include <algorithm>
#include <vector>

namespace own::overflow {

struct EdgeSpace {
    int inset, room;
};

constexpr EdgeSpace Space(int length, int margin) {
    const int inset = std::min(margin, std::max(0, (length - 3) / 2));
    return {inset, std::max(1, length - 2 * inset)};
}

struct Span {
    int at, length;
};

// A page is a contiguous run of logical slots. Only the geometry wraps; neighbours for dragging and
// keyboard moves must stay the same even where two apps land on different pages.
class Pages {
public:
    constexpr void Reset(int count, int length, int button) {
        count_ = count;
        length_ = length;
        // The controls stay put, including on a short final page. Always leave at least one pixel of content.
        button_ = count > 1 && length >= 3 ? std::min(button, std::max(1, length / 4)) : 0;
        used_ = 0;
        breaks_.clear();
    }

    constexpr int Room() const { return length_ - 2 * button_; }
    constexpr int Button() const { return button_; }
    constexpr int Last() const { return int(breaks_.size()); }
    constexpr bool HasButtons() const { return Last() && button_; }
    constexpr int First(int page) const { return page ? breaks_[page - 1] : 0; }
    constexpr int End(int page) const { return page < Last() ? breaks_[page] : count_; }
    constexpr int PageOf(int item) const {
        return int(std::upper_bound(breaks_.begin(), breaks_.end(), item) - breaks_.begin());
    }
    constexpr int TurnAt(int pos) const {
        if (!Last() || pos < 0 || pos >= length_) return 0;
        return pos < button_ ? -1 : pos >= length_ - button_ ? 1 : 0;
    }
    constexpr int VisibleIndex(int page, int item) const {
        if (item < First(page) || item >= End(page)) return -1;
        return item - First(page) + int(HasButtons());
    }
    constexpr int Slot(int page, int visible) const {
        if (visible < 0) return -1;
        const int first = First(page);
        const int offset = visible - int(HasButtons());
        return offset >= 0 && offset < End(page) - first ? first + offset : -1;
    }

    // Add an indivisible group by its first slot. Gaps belong between groups, never at a page edge.
    constexpr Span Add(int first, int length, int gap) {
        length = std::clamp(length, 1, Room());
        if (used_ && gap + length > Room() - used_) {
            breaks_.push_back(first);
            used_ = 0;
        }
        if (used_) used_ += gap;
        used_ += length;
        return {button_ + used_ - length, length};
    }

private:
    int count_ = 0, length_ = 1, button_ = 0, used_ = 0;
    std::vector<int> breaks_;
};

}  // namespace own::overflow
