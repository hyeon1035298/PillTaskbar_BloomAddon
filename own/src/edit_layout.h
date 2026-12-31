// SPDX-License-Identifier: GPL-3.0-only
// The layout consumed by TaskbarLayout.Read. Only the strip spans the whole monitor; the pointer belongs to the
// editor over a visible body and nowhere else. All coordinates are physical screen pixels.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "edge.h"

namespace own {

struct Item;
struct Shown;
struct AppWindow;

namespace edit {

enum class View { kEnd = 0, kBar = 1, kIsland = 2 };
inline constexpr size_t kMapBytes = 64 << 10, kHeaderBytes = 8;

struct Section {
    const wchar_t* id;
    float from, to;  // along the island's canvas, after fitting the line
};

class Layout {
public:
    Layout(View view, Edge edge, UINT dpi, RECT monitor, RECT strip)
        : view_(view), edge_(edge), dpi_(dpi), monitor_(monitor), strip_(strip) {}

    // A part can never extend past its own body, even when an overfull bar spans another screen.
    void Body(const wchar_t* id, RECT bounds);
    void Part(const wchar_t* id, RECT bounds, const std::wstring& name = {}, LONGLONG arrival = 0);
    void Bar(RECT bounds,
             const std::vector<Item>& items,
             const Shown& shown,
             int page = 0,
             bool (*live)(const AppWindow&) = nullptr);
    void Island(const wchar_t* id, RECT bounds, const std::vector<Section>& sections);
    std::string Text() const;

private:
    struct Piece {
        const wchar_t* id;
        RECT rect;
        std::wstring name;
        LONGLONG arrival = 0;
    };
    View view_;
    Edge edge_;
    UINT dpi_;
    int page_ = 0;
    RECT monitor_, strip_, body_{};
    std::vector<Piece> pieces_;
};

}  // namespace edit
}  // namespace own
