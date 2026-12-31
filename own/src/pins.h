// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <algorithm>
#include <string>
#include <vector>

namespace own::pins {

struct Entry {
    std::wstring id, path;  // AUMID (or Windows' path ID) and a fallback executable or shortcut
    bool operator==(const Entry&) const = default;
};

enum class Action { kMove, kPin, kUnpin, kRestore };

// The drag preview reads from the old order. Only button-up commits the same rotation.
struct Move {
    size_t from, to;

    constexpr size_t Source(size_t slot) const {
        if (slot == to) return from;
        if (slot >= from && slot < to) return slot + 1;
        if (slot <= from && slot > to) return slot - 1;
        return slot;
    }

    constexpr bool WithinGroup(size_t pinned) const { return (from < pinned) == (to < pinned); }

    template <class Iterator>
    constexpr void Apply(Iterator first) const {
        if (from < to)
            std::rotate(first + from, first + from + 1, first + to + 1);
        else if (from > to)
            std::rotate(first + to, first + from, first + from + 1);
    }
};

struct Less {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

inline bool Same(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool ValidId(const std::wstring& id);
bool Program(const std::wstring& path);
bool PathId(const std::wstring& id);

inline bool IsShortcut(const std::wstring& path) {
    return Program(path) && !_wcsicmp(path.c_str() + path.size() - 4, L".lnk");
}

// A pin stays on every monitor; the tail is the session's running apps, never written to disk.
struct Order {
    std::vector<Entry> items;
    size_t pinned = 0;
    bool custom = false;

    size_t Find(const std::wstring& id) const;
    void Seed(const std::vector<std::wstring>& ids);
    bool Change(Action action, const std::wstring& id, const std::wstring& to = {});
};

enum class Source { kMissing, kWindows, kCustom, kUnavailable, kDamaged };

// Keep the permission to replace the file separate from the displayed (possibly recovered) order.
class Store {
public:
    Order Read(const std::wstring& directory);
    bool Save(const std::wstring& directory, const Order& order);
    Source Status() const { return source_; }
    bool Editable() const { return source_ != Source::kUnavailable && source_ != Source::kDamaged; }

private:
    Source source_ = Source::kUnavailable;
    std::string original_;
};

}  // namespace own::pins
