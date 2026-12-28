// SPDX-License-Identifier: GPL-3.0-only
#include "usage.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <map>

#include "../../host/json.h"
#include "file.h"

namespace own::usage {

namespace {

using host::json::Value;

constexpr size_t kMostAccounts = 8;
constexpr int kEveryMins = 10;
constexpr int64_t kGiveUpSeconds = 24 * 3600;
constexpr double kWarn = 80, kDanger = 90;

int64_t Now() {
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    return (int64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 10000000 - 11644473600;
}

double Number(const Value& v) {
    return v.type == Value::Type::Double ? v.d : double(v.AsInt());
}

// The limit chosen for the account, else the week's of all models, else the longest that is no model's own.
const Value* LimitOf(const Value& account) {
    const std::wstring chosen = account.Get(L"bar").AsString();
    const Value* best = nullptr;
    for (const Value& l : account.Get(L"limits").items)
        if (!chosen.empty() && l.Get(L"key").AsString() == chosen) return &l;
    for (const Value& l : account.Get(L"limits").items) {
        const std::wstring key = l.Get(L"key").AsString();
        if (key == L"week") return &l;
        const bool models = key.starts_with(L"week-") || key.starts_with(L"session-");
        if (!models && (!best || l.Get(L"mins").AsInt() >= best->Get(L"mins").AsInt())) best = &l;
    }
    return best;
}

}  // namespace

std::vector<Meter> Read(const std::wstring& file, bool flip, const std::vector<std::wstring>& hidden) {
    std::vector<Meter> meters;
    Value root;
    if (!host::json::Parse(ReadFileText(file), root) || root.Get(L"v").AsInt() != 1) return meters;
    const bool online = root.Get(L"online").AsBool(true), left = (root.Get(L"show").AsString() == L"left") != flip;
    const int64_t now = Now();
    std::map<std::wstring, int> seen;
    for (const Value& a : root.Get(L"accounts").items) {
        if (meters.size() == kMostAccounts) break;
        const std::wstring kind = a.Get(L"kind").AsString(), name = a.Get(L"name").AsString(),
                           label = a.Get(L"label").AsString();
        const int n = ++seen[kind];
        if (std::find(hidden.begin(), hidden.end(), a.Get(L"id").AsString()) != hidden.end()) continue;
        const std::wstring base = name.empty() ? kind : name;
        Meter m;
        m.title = !label.empty() ? label : base + (n > 1 ? L" " + std::to_wstring(n) : L"");
        m.letter = kind == L"chatgpt" ? L"G" : std::wstring(1, kind.empty() ? L'?' : wchar_t(towupper(kind[0])));
        m.icon = a.Get(L"icon").AsString();
        const int64_t fetched = a.Get(L"fetchedAt").AsInt(),
                      every = std::max<int64_t>(a.Get(L"everyMins").AsInt(kEveryMins), 1);
        const int64_t age = fetched > 0 ? std::max<int64_t>(0, now - fetched) : kGiveUpSeconds + 1;
        const bool fresh = online && !a.Get(L"signedOut").AsBool() && age <= 2 * every * 60 + 120;
        m.old = !fresh;
        m.figure = L"\u2013";
        if (const Value* l = LimitOf(a); l && age <= kGiveUpSeconds) {
            const int64_t resets = l->Get(L"resetsAt").AsInt();
            double used = std::clamp(Number(l->Get(L"used")), 0.0, 100.0);
            const bool again = resets > 0 && resets <= now;
            if (again) used = 0;
            m.number = !again || fresh;
            const int whole = int(std::lround(used)), shown = left ? std::max(0, 100 - whole) : whole;
            m.figure = m.number ? std::to_wstring(shown) : L"?";
            m.share = m.number ? shown / 100.0 : 0;
            m.danger = m.number && used >= kDanger;
            m.warn = m.number && !m.danger && used >= kWarn;
        }
        meters.push_back(std::move(m));
    }
    return meters;
}

}  // namespace own::usage
