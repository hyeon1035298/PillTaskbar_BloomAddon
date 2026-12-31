// SPDX-License-Identifier: GPL-3.0-only
#include "edit_layout.h"

#include <algorithm>
#include <cmath>
#include <string_view>

#include "../../host/json.h"

namespace own::edit {

namespace {

using host::json::Value;

int Number(Edge edge) {
    switch (edge) {
        case Edge::kTop:
            return 1;
        case Edge::kLeft:
            return 3;
        case Edge::kRight:
            return 4;
        default:
            return 2;
    }
}

RECT Clip(RECT r, RECT limit) {
    return {std::max(r.left, limit.left), std::max(r.top, limit.top), std::min(r.right, limit.right),
            std::min(r.bottom, limit.bottom)};
}

bool Present(RECT r) {
    return r.right > r.left && r.bottom > r.top;
}

Value Box(RECT r) {
    Value a = Value::Arr();
    for (LONG v : {r.left, r.top, r.right, r.bottom}) a.Push(Value::Int(v));
    return a;
}

}  // namespace

void Layout::Body(const wchar_t* id, RECT bounds) {
    body_ = Clip(bounds, monitor_);
    if (Present(body_)) pieces_.push_back({id, body_, {}});
}

void Layout::Part(const wchar_t* id, RECT bounds, const std::wstring& name, LONGLONG arrival) {
    const RECT r = Clip(bounds, body_);
    if (!Present(r)) return;
    // One usage widget across accounts, and one song across its cover, title and transport controls.
    const std::wstring_view key(id);
    if (!pieces_.empty() && (key == L"usage" || key == L"media" || key == L"start") && pieces_.back().id == key) {
        RECT& last = pieces_.back().rect;
        last = {std::min(last.left, r.left), std::min(last.top, r.top), std::max(last.right, r.right),
                std::max(last.bottom, r.bottom)};
        return;
    }
    pieces_.push_back({id, r, name, arrival});
}

void Layout::Island(const wchar_t* id, RECT bounds, const std::vector<Section>& sections) {
    Body(id, bounds);
    const bool side = edge_ == Edge::kLeft || edge_ == Edge::kRight;
    for (auto s : sections) {
        const LONG from = LONG(std::floor(s.from)), to = LONG(std::ceil(s.to));
        Part(s.id, side ? RECT{bounds.left, bounds.top + from, bounds.right, bounds.top + to}
                        : RECT{bounds.left + from, bounds.top, bounds.left + to, bounds.bottom});
    }
}

std::string Layout::Text() const {
    Value layout = Value::Obj();
    layout.Set(L"mode", Value::Int(int(view_)));
    if (page_) layout.Set(L"page", Value::Int(page_));
    layout.Set(L"edge", Value::Int(Number(edge_)));
    layout.Set(L"dpi", Value::Int(dpi_));
    layout.Set(L"taskbar", Box(strip_));
    layout.Set(L"there", Value::Bool(!pieces_.empty()));
    Value parts = Value::Arr();
    for (const auto& p : pieces_) {
        Value part = Value::Obj();
        part.Set(L"id", Value::Str(p.id));
        if (!p.name.empty()) part.Set(L"name", Value::Str(p.name));
        if (p.arrival) part.Set(L"arrival", Value::Int(p.arrival));
        part.Set(L"rect", Box(p.rect));
        parts.Push(std::move(part));
    }
    layout.Set(L"parts", std::move(parts));
    std::string text = host::json::Write(layout);
    if (text.size() <= kMapBytes - kHeaderBytes) return text;
    // Never publish a truncated document or leave the last targets clickable.
    layout.Set(L"there", Value::Bool(false));
    layout.Set(L"parts", Value::Arr());
    return host::json::Write(layout);
}

}  // namespace own::edit
