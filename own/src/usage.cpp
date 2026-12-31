// SPDX-License-Identifier: GPL-3.0-only
#include "usage.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <map>

#include "../../host/json.h"
#include "bloom_language.h"
#include "file.h"

namespace own::usage {

namespace {

using host::json::Value;

constexpr size_t kMostAccounts = 8, kMostLimits = 4;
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

// The same words as the usage page, without loading XAML into the bar.
std::wstring Text(PCWSTR ko,
                  PCWSTR en,
                  PCWSTR ja,
                  PCWSTR zh,
                  const std::wstring& one = {},
                  const std::wstring& two = {}) {
    std::wstring text = bloom::Say({ko, en, ja, zh});
    if (auto i = text.find(L"{0}"); i != text.npos) text.replace(i, 3, one);
    if (auto i = text.find(L"{1}"); i != text.npos) text.replace(i, 3, two);
    return text;
}

std::wstring Duration(int64_t seconds) {
    const int64_t mins = seconds / 60, days = mins / 1440, hours = mins % 1440 / 60;
    if (days)
        return hours ? Text(L"{0}일 {1}시간", L"{0}d {1}h", L"{0}日{1}時間", L"{0}天{1}小时", std::to_wstring(days),
                            std::to_wstring(hours))
                     : Text(L"{0}일", L"{0}d", L"{0}日", L"{0}天", std::to_wstring(days));
    if (hours)
        return mins % 60 ? Text(L"{0}시간 {1}분", L"{0}h {1}m", L"{0}時間{1}分", L"{0}小时{1}分",
                                std::to_wstring(hours), std::to_wstring(mins % 60))
                         : Text(L"{0}시간", L"{0}h", L"{0}時間", L"{0}小时", std::to_wstring(hours));
    return Text(L"{0}분", L"{0}m", L"{0}分", L"{0}分钟", std::to_wstring(mins));
}

std::wstring WindowName(const Value& limit) {
    if (auto name = limit.Get(L"name").AsString(); !name.empty()) return name;
    const auto mins = limit.Get(L"mins").AsInt();
    if (mins == 300) return Text(L"5시간", L"5-hour", L"5時間", L"5 小时");
    if (mins == 10080) return Text(L"주간", L"Weekly", L"週間", L"每周");
    if (mins <= 0) return Text(L"한도", L"Limit", L"上限", L"限额");
    if (mins % 1440 == 0) return Text(L"{0}일", L"{0}-day", L"{0}日間", L"{0} 天", std::to_wstring(mins / 1440));
    if (mins % 60 == 0) return Text(L"{0}시간", L"{0}-hour", L"{0}時間", L"{0} 小时", std::to_wstring(mins / 60));
    return Text(L"{0}분", L"{0}-minute", L"{0}分間", L"{0} 分钟", std::to_wstring(mins));
}

std::wstring Status(const Value& root, bool signedOut, bool fresh, int64_t age, int64_t now) {
    if (signedOut) return Text(L"로그인 필요", L"Sign in required", L"ログインが必要", L"需要登录");
    if (!root.Get(L"online").AsBool(true))
        return Text(L"Bloom 꺼짐, {0} 전", L"Bloom off, {0} ago", L"Bloom 停止中、{0}前", L"Bloom 未运行，{0}前",
                    Duration(std::max<int64_t>(0, now - root.Get(L"writtenAt").AsInt())));
    if (age > kGiveUpSeconds)
        return Text(L"하루 넘게 갱신 없음", L"Not updated in over a day", L"1日以上更新なし", L"超过一天未更新");
    return fresh ? Text(L"{0} 전 갱신", L"Updated {0} ago", L"{0}前に更新", L"{0}前更新", Duration(age))
                 : Text(L"{0} 전 갱신 (오래됨)", L"Updated {0} ago (outdated)", L"{0}前に更新（古い情報）",
                        L"{0}前更新（较旧）", Duration(age));
}

// Evaluate each window once. The chosen limit wins over the week, then the longest non-model limit.
void Limits(Meter& m, const Value& a, bool left, int64_t now, int64_t age) {
    const auto chosen = a.Get(L"bar").AsString();
    int best = 0;
    int64_t longest = 0;
    size_t count = 0;
    m.figure = L"\u2013";
    std::wstring reading = m.figure;
    for (const auto& l : a.Get(L"limits").items) {
        if (count == kMostLimits) break;
        const auto& value = l.Get(L"used");
        if (value.type != Value::Type::Double && value.type != Value::Type::Int) continue;
        ++count;
        const int64_t resets = l.Get(L"resetsAt").AsInt();
        const bool again = resets > 0 && resets <= now;
        const bool number = age <= kGiveUpSeconds && (!again || !m.old);
        const double used = again ? 0 : std::clamp(Number(value), 0.0, 100.0);
        const int whole = int(std::lround(used)), shown = left ? 100 - whole : whole;
        const std::wstring figure = number ? std::to_wstring(shown) : age > kGiveUpSeconds ? L"\u2013" : L"?";
        std::wstring text = number ? figure + L"\u00A0%" : figure;
        if (number && left) text = Text(L"{0} 남음", L"{0} left", L"残り {0}", L"剩余 {0}", text);
        m.tip += L"\n" + WindowName(l) + L" " + text;
        if (number && resets > now)
            m.tip += L", " +
                     Text(L"{0} 뒤 초기화", L"Resets in {0}", L"{0}後にリセット", L"{0}后重置", Duration(resets - now));
        const auto key = l.Get(L"key").AsString();
        const auto mins = l.Get(L"mins").AsInt();
        const bool model = key.starts_with(L"week-") || key.starts_with(L"session-");
        const int rank = !chosen.empty() && key == chosen ? 3 : key == L"week" ? 2 : model ? 0 : 1;
        if (!rank || rank < best || (rank == best && (rank != 1 || mins < longest))) continue;
        best = rank;
        longest = mins;
        reading = text;
        m.figure = figure;
        m.number = number;
        m.share = number ? shown / 100.0 : 0;
        m.danger = number && used >= kDanger;
        m.warn = number && !m.danger && used >= kWarn;
    }
    m.accessible = m.title + L", " + reading;
}

}  // namespace

std::vector<Meter> Read(const std::wstring& file, Direction& direction, const std::vector<std::wstring>& hidden) {
    std::vector<Meter> meters;
    Value root;
    if (!host::json::Parse(ReadFileText(file), root) || root.Get(L"v").AsInt() != 1) return meters;
    const bool online = root.Get(L"online").AsBool(true), fileLeft = root.Get(L"show").AsString() == L"left";
    if (direction.lastLeft && fileLeft != *direction.lastLeft) direction.flip = false;
    direction.lastLeft = fileLeft;
    const bool left = fileLeft != direction.flip;
    const auto tag = root.Get(L"tag").AsString();
    std::vector<const Value*> accounts;
    for (const auto& a : root.Get(L"accounts").items) {
        if (accounts.size() == kMostAccounts) break;
        if (a.type == Value::Type::Object) accounts.push_back(&a);
    }
    // Even a stale list hiding all present IDs must leave a route back to the details.
    auto shown = [&](const Value* a) {
        auto id = a->Get(L"id").AsString();
        return id.empty() || std::find(hidden.begin(), hidden.end(), id) == hidden.end();
    };
    const bool filter = !hidden.empty() && std::any_of(accounts.begin(), accounts.end(), shown);
    const int64_t now = Now();
    std::map<std::wstring, int> seen;
    for (const auto* account : accounts) {
        if (filter && !shown(account)) continue;
        const auto& a = *account;
        const std::wstring kind = a.Get(L"kind").AsString(), name = a.Get(L"name").AsString(),
                           label = a.Get(L"label").AsString();
        const int n = ++seen[kind];
        const std::wstring base = name.empty() ? kind : name;
        const std::wstring suffix = n > 1 ? std::to_wstring(n) : L"";
        const auto plan = a.Get(L"plan").AsString();
        Meter m;
        m.id = a.Get(L"id").AsString();
        m.title = !label.empty() ? label : base + (n > 1 ? L" " + suffix : L"");
        m.tag = tag == L"name" ? (label.empty() ? name : label) : tag == L"plan" ? plan : L"";
        m.icon = a.Get(L"icon").AsString();
        if (m.icon.empty())
            m.letter = std::wstring(1, base.empty() ? L'?' : wchar_t(towupper(base[0]))) + suffix;
        else
            m.letter = kind == L"chatgpt" ? L"G" : std::wstring(1, kind.empty() ? L'?' : wchar_t(towupper(kind[0])));
        m.tip = m.title + (plan.empty() ? L"" : L", " + plan);
        const int64_t fetched = a.Get(L"fetchedAt").AsInt(),
                      every = std::max<int64_t>(a.Get(L"everyMins").AsInt(kEveryMins), 1);
        const int64_t age = fetched > 0 ? std::max<int64_t>(0, now - fetched) : kGiveUpSeconds + 1;
        const bool signedOut = a.Get(L"signedOut").AsBool();
        const bool fresh = online && !signedOut && age <= 2 * every * 60 + 120;
        m.old = !fresh;
        Limits(m, a, left, now, age);
        const auto status = Status(root, signedOut, fresh, age, now);
        m.tip += L"\n" + status;
        if (m.old) m.accessible += L", " + status;
        meters.push_back(std::move(m));
    }
    return meters;
}

}  // namespace own::usage
