// SPDX-License-Identifier: GPL-3.0-only
#include "pins.h"

#include <algorithm>
#include "../../host/json.h"
#include "../../host/util.h"
#include "file_update.h"

namespace own::pins {

namespace {

constexpr wchar_t kFile[] = L"standalone-pins.json";
constexpr size_t kMaxField = 4096, kMaxPins = 512;
constexpr size_t kMaxBytes = 4 * 1024 * 1024;
constexpr int kVersion = 1;
using host::json::Value;

void NormalizePath(std::wstring& value) {
    if (value.size() > 2 && value[1] == L':' && (value[2] == L'/' || value[2] == L'\\'))
        std::replace(value.begin(), value.end(), L'/', L'\\');
}

bool LocalFile(const std::wstring& path) {
    return path.size() > 3 && path[1] == L':' && path[2] == L'\\' &&
           ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
           path.find(L':', 2) == path.npos;
}

// The shared parser keeps the last value for a repeated key. Count the original members too,
// so even two "pins" arrays cannot be mistaken for a clean, editable list.
size_t MemberCount(const std::string& bytes) {
    size_t count = 0;
    bool quoted = false;
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (quoted && bytes[i] == '\\')
            ++i;
        else if (bytes[i] == '"')
            quoted = !quoted;
        else if (!quoted && bytes[i] == ':')
            ++count;
    }
    return count;
}

bool Encodable(const std::wstring& value) {
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), int(value.size()), nullptr, 0, nullptr,
                               nullptr) != 0;
}

}  // namespace

bool ValidId(const std::wstring& id) {
    return !id.empty() && id.size() <= kMaxField && !id.starts_with(L"--") && id.back() != L'\\' &&
           id.find_first_of(L"\"|") == id.npos &&
           std::none_of(id.begin(), id.end(), [](wchar_t c) { return c < L' '; });
}

bool Program(const std::wstring& path) {
    if (!LocalFile(path) || !ValidId(path) || path.size() < 5) return false;
    const wchar_t* extension = path.c_str() + path.size() - 4;
    return !_wcsicmp(extension, L".exe") || !_wcsicmp(extension, L".lnk");
}

bool PathId(const std::wstring& id) {
    return LocalFile(id) || (id.starts_with(L'{') && id.find(L"}\\") != id.npos);
}

size_t Order::Find(const std::wstring& id) const {
    for (size_t i = 0; i < items.size(); ++i)
        if (Same(items[i].id, id)) return i;
    return items.size();
}

void Order::Seed(const std::vector<std::wstring>& ids) {
    std::vector<Entry> old = std::move(items);
    items.clear();
    for (auto id : ids) {
        NormalizePath(id);
        if (ValidId(id) && Find(id) == items.size()) items.push_back({id, Program(id) ? id : L""});
    }
    const size_t running = pinned;
    pinned = items.size();
    for (size_t i = running; i < old.size(); ++i)
        if (Find(old[i].id) == items.size()) items.push_back(std::move(old[i]));
    custom = false;
}

bool Order::Change(Action action, const std::wstring& id, const std::wstring& to) {
    const size_t from = Find(id);
    if (from == items.size()) return false;
    size_t dest = from;
    switch (action) {
        case Action::kMove:
            dest = Find(to);
            if (dest == from || dest == items.size() || !Move{from, dest}.WithinGroup(pinned)) return false;
            if (from < pinned) custom = true;
            break;
        case Action::kPin:
            if (from < pinned || pinned >= kMaxPins || !ValidId(id)) return false;
            dest = pinned++;
            custom = true;
            break;
        case Action::kUnpin:
            if (from >= pinned) return false;
            dest = --pinned;
            custom = true;
            break;
        case Action::kRestore:
            return false;  // Seed only after the replacement order was read.
    }
    Move{from, dest}.Apply(items.begin());
    return true;
}

Order Store::Read(const std::wstring& directory) {
    original_.clear();
    bool present = false;
    if (!directory.empty() && !file_update::Snapshot(host::JoinPath(directory, kFile), original_, present, kMaxBytes)) {
        source_ = Source::kUnavailable;
        return {};
    }
    if (!present) {
        source_ = Source::kMissing;
        return {};
    }
    source_ = Source::kDamaged;
    Value root;
    if (original_.empty() ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, original_.data(), int(original_.size()), nullptr, 0) ||
        !host::json::Parse(original_, root) || root.Get(L"version").type != Value::Type::Int ||
        root.Get(L"version").i != kVersion)
        return {};
    const auto& windows = root.Get(L"windows");
    const size_t members = MemberCount(original_);
    if (windows.type == Value::Type::Bool && windows.b && members == 2) {
        source_ = Source::kWindows;
        return {};
    }
    const Value& pins = root.Get(L"pins");
    if (pins.type != Value::Type::Array || pins.items.size() > kMaxPins) return {};
    Order order;
    bool clean = root.fields.size() == 2;
    size_t expected = root.fields.size();
    for (const auto& value : pins.items) {
        auto id = value.Get(L"id").AsString(), path = value.Get(L"path").AsString();
        NormalizePath(id);
        NormalizePath(path);
        if (!ValidId(id) || !Encodable(id) || order.Find(id) != order.items.size()) {
            clean = false;
            continue;
        }
        if (!Program(path) || !Encodable(path)) path.clear();
        // A missing fallback is fine. A field we would silently discard on save is not.
        expected += path.empty() ? 1 : 2;
        order.items.push_back({std::move(id), std::move(path)});
    }
    clean &= members == expected;
    order.pinned = order.items.size();
    order.custom = clean || order.pinned != 0;
    if (clean) source_ = Source::kCustom;
    return order;
}

bool Store::Save(const std::wstring& directory, const Order& order) {
    if (!Editable() || directory.empty() || order.pinned > kMaxPins || order.pinned > order.items.size()) return false;
    Value root = Value::Obj();
    root.Set(L"version", Value::Int(kVersion));
    if (order.custom) {
        Value list = Value::Arr();
        for (size_t i = 0; i < order.pinned; ++i) {
            const Entry& pin = order.items[i];
            if (!ValidId(pin.id) || !Encodable(pin.id) || order.Find(pin.id) != i) return false;
            Value item = Value::Obj();
            item.Set(L"id", Value::Str(pin.id));
            if (Program(pin.path)) {
                if (!Encodable(pin.path)) return false;
                item.Set(L"path", Value::Str(pin.path));
            }
            list.Push(std::move(item));
        }
        root.Set(L"pins", std::move(list));
    } else {
        root.Set(L"windows", Value::Bool(true));
    }
    std::string bytes = host::json::Write(root);
    if (bytes.size() > kMaxBytes || !host::CreateDirs(directory)) return false;
    // Compare the file, not the displayed order: running apps can teach it new paths between edits.
    bloom::StagedFile stage(host::JoinPath(directory, kFile));
    if (!stage || !file_update::Publish(stage, bytes, original_, source_ != Source::kMissing)) {
        source_ = Source::kUnavailable;
        return false;
    }
    original_ = std::move(bytes);
    source_ = order.custom ? Source::kCustom : Source::kWindows;
    return true;
}

}  // namespace own::pins
