// SPDX-License-Identifier: GPL-3.0-only
#include "folder_mail.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cstddef>
#include <string_view>

#include "../../common/file_publish.h"
#include "../../host/json.h"
#include "../../host/util.h"
#include "app_identity.h"

namespace own::folder_mail {
namespace {
using host::Handle;
using host::JoinPath;
using host::json::Value;
using Type = Value::Type;
constexpr DWORD kRedirected = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE;
constexpr DWORD kMaxBytes = 4 << 20;
constexpr size_t kMaxLinks = 512;
constexpr int kFileTries = 10;
constexpr DWORD kFileRetryMs = 20;
constexpr uint64_t kWait = 5 * host::kTicksPerSecond;  // TaskbarCommands.AnswerWait

bool Text(const std::wstring& s) {
    return !s.empty() && s.size() <= 4096 && std::none_of(s.begin(), s.end(), [](wchar_t c) { return c < 32; }) &&
           WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
}

bool Leaf(const std::wstring& name) {
    return Text(name) && name.size() <= 255 && !name.ends_with(L'.') && !name.ends_with(L' ') &&
           name.find_first_of(L"\\/:*?\"<>|") == name.npos;
}

std::wstring Native(std::wstring path) {
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (path.ends_with(L'\\')) path.pop_back();
    return path;
}

// Check each component before descending and keep its name fixed until the operation ends.
// Only the mailbox's own directories may be created.
struct Directory {
    std::vector<Handle> held;

    bool Enter(const std::wstring& path, bool create) {
        if (create && !CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
        Handle dir(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!dir || !GetFileInformationByHandle(dir.get(), &info) ||
            (info.dwFileAttributes & (kRedirected | FILE_ATTRIBUTE_DIRECTORY)) != FILE_ATTRIBUTE_DIRECTORY)
            return false;
        held.push_back(std::move(dir));
        return true;
    }

    bool Open(const std::wstring& path, bool file = false) {
        if (!identity::DrivePath(path) || path.size() >= MAX_PATH ||
            GetDriveTypeW(path.substr(0, 3).c_str()) != DRIVE_FIXED)
            return false;
        for (size_t start = 3; start < path.size();) {
            const auto end = path.find(L'\\', start);
            if (!Leaf(path.substr(start, end - start))) return false;
            if (file && end == path.npos) {
                const DWORD flags = GetFileAttributesW(path.c_str());
                return flags != INVALID_FILE_ATTRIBUTES && !(flags & (kRedirected | FILE_ATTRIBUTE_DIRECTORY));
            }
            if (!Enter(path.substr(0, end), false)) return false;
            if (end == path.npos) return true;
            start = end + 1;
        }
        return false;
    }
};

struct Mailbox {
    Directory lock;
    std::wstring root, inbox, outbox;

    bool Open(const std::wstring& data, bool create = true) {
        const auto base = Native(data);
        root = JoinPath(base, L"standalone");
        inbox = JoinPath(root, L"inbox");
        outbox = JoinPath(root, L"outbox");
        return lock.Open(base) && lock.Enter(root, create) && lock.Enter(inbox, create) && lock.Enter(outbox, create);
    }
};

void Discard(HANDLE file) {
    FILE_DISPOSITION_INFO remove{TRUE};
    SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove));
}

bool Missing(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND;
}

// Keep the request handle through publication and revalidate the mailbox before each attempt.
template <class Valid>
bool Write(const std::wstring& path,
           const Value& value,
           bool replace,
           Valid valid,
           BY_HANDLE_FILE_INFORMATION* identity = nullptr) {
    const auto token = Revision();
    if (token.empty()) return false;
    bloom::StagedFile stage(path, JoinPath(host::DirName(path), token + L".tmp"));
    if (!stage) return false;
    const auto bytes = host::json::Write(value);
    if (bytes.size() > kMaxBytes || !stage.Write(bytes, identity)) return false;
    for (int retry = 0; retry < kFileTries && valid(); ++retry) {
        const auto flags = GetFileAttributesW(path.c_str());
        if (flags != INVALID_FILE_ATTRIBUTES && (!replace || (flags & (kRedirected | FILE_ATTRIBUTE_DIRECTORY)))) break;
        if (stage.Rename(replace)) return true;
        const auto error = GetLastError();
        if (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION && error != ERROR_ACCESS_DENIED) break;
        Sleep(kFileRetryMs);
    }
    return false;
}

void Optional(Value& object, const wchar_t* key, const std::wstring& text) {
    if (!text.empty()) object.Set(key, Value::Str(text));
}

Value Apps(const std::vector<App>& apps) {
    Value array = Value::Arr();
    for (const auto& app : apps) {
        auto item = Value::Obj();
        item.Set(L"name", Value::Str(app.name));
        Optional(item, L"file", app.file);
        Optional(item, L"path", app.path);
        Optional(item, L"appId", app.appId);
        Optional(item, L"program", app.program);
        array.Push(std::move(item));
    }
    return array;
}

Value Snapshot(const State& state) {
    Value root = Value::Obj();
    root.Set(L"v", Value::Int(1));
    root.Set(L"pid", Value::Int(GetCurrentProcessId()));
    root.Set(L"revision", Value::Str(state.revision));
    root.Set(L"writtenAt", Value::Str(host::IsoTime(host::NowTicks(), true)));
    auto& folders = root.Set(L"folders", Value::Obj());
    folders.Set(L"enabled", Value::Bool(state.enabled));
    folders.Set(L"path", Value::Str(state.root));
    auto& pinned = root.Set(L"pinned", Value::Arr());
    for (const auto& pin : state.pinned) {
        auto item = Value::Obj();
        item.Set(L"kind", Value::Str(pin.kind));
        Optional(item, L"name", pin.name);
        Optional(item, L"path", pin.path);
        Optional(item, L"appId", pin.appId);
        pinned.Push(std::move(item));
    }
    auto& items = root.Set(L"items", Value::Obj());
    for (const auto& folder : state.folders) {
        auto& item = items.Set(folder.name, Value::Obj());
        if (folder.readOnly) item.Set(L"readOnly", Value::Bool(true));
        auto& icon = item.Set(L"icon", Value::Obj());
        icon.Set(L"kind", Value::Str(folder.kind.empty() ? L"auto" : folder.kind));
        Optional(icon, L"path", folder.path);
        Optional(icon, L"dark", folder.dark);
        Optional(icon, L"light", folder.light);
        if (folder.kind == L"file") icon.Set(L"index", Value::Int(folder.index));
        item.Set(L"apps", Apps(folder.apps));
    }
    auto& running = root.Set(L"running", Value::Obj());
    running.Set(L"enabled", Value::Bool(state.running));
    running.Set(L"name", Value::Str(state.runningName));
    running.Set(L"apps", Apps(state.loose));
    return root;
}

bool LocalFile(const std::wstring& path) {
    return Text(path) && !path.ends_with(L'/') && !path.ends_with(L'\\') && Directory{}.Open(Native(path), true);
}

bool AppPath(const std::wstring& path) {
    constexpr std::wstring_view prefix = L"shell:AppsFolder\\";
    if (!host::StartsWithNoCase(path, prefix.data())) return LocalFile(path);
    // This is a pin token, not a file. The editor still matches it against the published pin.
    const auto id = path.substr(prefix.size());
    return Text(id) && !id.starts_with(L"--") && id != L"." && id != L".." &&
           id.find_first_of(L"\\/:*?\"<>|") == id.npos;
}

bool List(const Value& array, std::vector<std::wstring>& out, bool (*valid)(const std::wstring&)) {
    if (array.type != Type::Array || array.items.empty() || array.items.size() > kMaxLinks) return false;
    for (const auto& item : array.items) {
        if (item.type != Type::String || !valid(item.s)) return false;
        out.push_back(item.s);
    }
    return true;
}

bool Arguments(const Value& args, Command& cmd) {
    if (args.type != Type::Object) return false;
    const auto size = args.fields.size();
    cmd.name = args.Get(L"name").AsString();
    if (cmd.verb == L"create") return size == 2 && Leaf(cmd.name) && List(args.Get(L"apps"), cmd.apps, AppPath);
    cmd.folder = args.Get(L"folder").AsString();
    if (!Leaf(cmd.folder)) return false;
    if (cmd.verb == L"rename") return size == 2 && Leaf(cmd.name);
    if (cmd.verb == L"delete" || cmd.verb == L"dissolve") return size == 1;
    if (cmd.verb == L"add") {
        cmd.app = args.Get(L"app").AsString();
        return size == 2 && AppPath(cmd.app);
    }
    if (cmd.verb == L"takeOut") {
        cmd.item = args.Get(L"item").AsString();
        return size == 2 && Leaf(cmd.item);
    }
    if (cmd.verb == L"order") return size == 2 && List(args.Get(L"names"), cmd.names, Leaf);
    if (cmd.verb != L"icon") return false;
    cmd.kind = args.Get(L"kind").AsString();
    if (cmd.kind == L"auto") return size == 2;
    if (cmd.kind == L"themed") {
        cmd.dark = args.Get(L"dark").AsString();
        cmd.light = args.Get(L"light").AsString();
        return size == 4 && LocalFile(cmd.dark) && LocalFile(cmd.light);
    }
    if (cmd.kind != L"file") return false;
    cmd.path = args.Get(L"path").AsString();
    const auto& index = args.Get(L"index");
    if (index.type != Type::Int || index.i < INT_MIN || index.i > INT_MAX) return false;
    cmd.index = int(index.i);
    return size == 4 && LocalFile(cmd.path);
}

uint64_t Now() {
    FILETIME value;
    GetSystemTimePreciseAsFileTime(&value);
    return host::ToTicks(value);
}

// TaskbarCommands.NextId: yyyyMMdd'T'HHmmssfff followed by a counter of at least four digits.
// A copied request must not acquire a new lifetime just because its file is new.
uint64_t Sent(const std::wstring& id) {
    if (id.size() < 23 || id.size() > 29 || id[8] != L'T' || id[18] != L'-') return 0;
    for (size_t i = 0; i < id.size(); ++i)
        if (i != 8 && i != 18 && (id[i] < L'0' || id[i] > L'9')) return 0;
    auto number = [&](size_t at, int count = 2) {
        WORD n = 0;
        while (count--) n = WORD(n * 10 + id[at++] - L'0');
        return n;
    };
    SYSTEMTIME time{number(0, 4), number(4), 0, number(6), number(9), number(11), number(13), number(15, 3)};
    FILETIME ft;
    return SystemTimeToFileTime(&time, &ft) ? host::ToTicks(ft) : 0;
}

Handle ReadJson(const std::wstring& path, Value& value, BY_HANDLE_FILE_INFORMATION& info, DWORD access) {
    Handle file;
    for (int tries = 0; tries < kFileTries; ++tries) {
        file.Reset(CreateFileW(path.c_str(), GENERIC_READ | access, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        // Its writer gives a file its name before letting go of it, and that name is all that wakes a reader.
        if (file || GetLastError() != ERROR_SHARING_VIOLATION) break;
        Sleep(kFileRetryMs);
    }
    if (!file || !GetFileInformationByHandle(file.get(), &info) || (info.dwFileAttributes & kRedirected) ||
        info.nNumberOfLinks != 1 || info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > kMaxBytes)
        return {};
    std::string bytes(info.nFileSizeLow, '\0');
    DWORD got = 0;
    if (!ReadFile(file.get(), bytes.data(), DWORD(bytes.size()), &got, nullptr) || got != bytes.size() ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(got), nullptr, 0) ||
        !host::json::Parse(bytes, value))
        return {};
    return file;
}

Handle Original(const std::wstring& path, const BY_HANDLE_FILE_INFORMATION& info, DWORD access) {
    Handle again(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | access, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION other{};
    if (!again || !GetFileInformationByHandle(again.get(), &other) || (other.dwFileAttributes & kRedirected) ||
        other.nNumberOfLinks != 1 || other.dwVolumeSerialNumber != info.dwVolumeSerialNumber ||
        other.nFileIndexHigh != info.nFileIndexHigh || other.nFileIndexLow != info.nFileIndexLow)
        return {};
    return again;
}

struct Request {
    Handle file;
    BY_HANDLE_FILE_INFORMATION info{};
    std::wstring path, answer;
    Command cmd;
    uint64_t until = 0;

    bool Read(const Mailbox& box, const std::wstring& id, Value& request) {
        path = JoinPath(box.inbox, id + L".json");
        answer = JoinPath(box.outbox, id + L".json");
        file = ReadJson(path, request, info, DELETE);
        if (!file) return false;
        const auto& pid = request.Get(L"pid");
        if (pid.type != Type::Int || pid.i != GetCurrentProcessId() || request.Get(L"id").AsString() != id)
            return false;
        cmd.id = id;
        cmd.revision = request.Get(L"revision").AsString();
        cmd.verb = request.Get(L"cmd").AsString();
        return true;
    }

    // Hold the original open against writes, but allow Bloom to cancel by removing it.
    // A different file under the same name is neither this edit nor ours to remove.
    bool SameFile() const { return bool(Original(path, info, 0)); }

    bool Live() const { return Now() < until && SameFile() && Missing(answer); }

    void Consume() const {
        if (SameFile()) Discard(file.get());
    }

    bool Finish(const wchar_t* error, const std::wstring& revision = {}) const {
        auto result = Value::Obj();
        result.Set(L"id", Value::Str(cmd.id));
        result.Set(L"ok", Value::Bool(!error));
        result.Set(L"at", Value::Str(host::IsoTime(host::NowTicks(), true)));
        if (error)
            result.Set(L"error", Value::Str(error));
        else
            result.Set(L"revision", Value::Str(revision));
        const bool sent = Live() && Write(answer, result, false, [&] { return Live(); });
        Consume();
        return sent;
    }
};

enum class Result { kSaved, kConflict, kFailed };

Result SendEdit(const Target& target, const wchar_t* verb, Value args, const Target::Current& current) {
    Mailbox box;
    GUID nonce{};
    if (!current || !box.Open(target.data, false) || FAILED(CoCreateGuid(&nonce))) return Result::kFailed;
    if (FindFolder(target.data, target.pid, target.path) != target) return Result::kConflict;
    SYSTEMTIME t{};
    GetSystemTime(&t);
    const auto id = host::Format(L"%04u%02u%02uT%02u%02u%02u%03u-%010lu", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                                 t.wSecond, t.wMilliseconds, nonce.Data1);
    const auto path = JoinPath(box.inbox, id + L".json"), answer = JoinPath(box.outbox, id + L".json");
    args.Set(L"folder", Value::Str(target.name));
    auto request = Value::Obj();
    request.Set(L"id", Value::Str(id));
    request.Set(L"pid", Value::Int(target.pid));
    request.Set(L"revision", Value::Str(target.revision));
    request.Set(L"cmd", Value::Str(verb));
    request.Set(L"args", std::move(args));
    BY_HANDLE_FILE_INFORMATION sent{};
    if (!Missing(answer) || !Write(path, request, false, current, &sent)) return Result::kFailed;
    const auto until = GetTickCount64() + kWait / host::kTicksPerMs;
    do {
        Value reply;
        BY_HANDLE_FILE_INFORMATION info{};
        if (auto file = ReadJson(answer, reply, info, DELETE)) {
            if (reply.Get(L"id").AsString() != id) break;
            Discard(file.get());
            const auto revision = reply.Get(L"revision").AsString();
            if (reply.Get(L"error").s == L"conflict") return Result::kConflict;
            return reply.Get(L"ok").b && Text(revision) && revision != target.revision ? Result::kSaved
                                                                                       : Result::kFailed;
        }
        Sleep(50);
    } while (GetTickCount64() < until);
    if (auto file = Original(path, sent, DELETE)) Discard(file.get());
    return Result::kFailed;
}

std::vector<std::wstring> Ids(const std::wstring& inbox) {
    WIN32_FIND_DATAW item{};
    HANDLE search = FindFirstFileW(JoinPath(inbox, L"*.json").c_str(), &item);
    if (search == INVALID_HANDLE_VALUE) return {};
    std::vector<std::wstring> ids;
    do {
        if (item.dwFileAttributes & (kRedirected | FILE_ATTRIBUTE_DIRECTORY)) continue;
        std::wstring file = item.cFileName;
        if (!file.ends_with(L".json")) continue;
        file.resize(file.size() - 5);
        if (Sent(file)) ids.push_back(std::move(file));
    } while (FindNextFileW(search, &item));
    FindClose(search);
    std::sort(ids.begin(), ids.end());
    return ids;
}

}  // namespace

std::optional<Target> FindFolder(const std::wstring& data, uint32_t pid, const std::wstring& path) {
    Mailbox box;
    Value state;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!pid || !Text(path) || !box.Open(data, false) || !ReadJson(JoinPath(box.root, L"state.json"), state, info, 0) ||
        state.Get(L"v").i != 1 || state.Get(L"pid").i != pid || !state.Get(L"folders").Get(L"enabled").b)
        return {};
    Target target{.data = data, .path = path, .revision = state.Get(L"revision").AsString(), .pid = pid};
    if (!Text(target.revision)) return {};
    for (const auto& pin : state.Get(L"pinned").items) {
        if (pin.Get(L"kind").s != L"folder" || !pins::Same(pin.Get(L"path").s, path)) continue;
        if (!target.name.empty()) return {};
        target.name = pin.Get(L"name").AsString();
        if (!Leaf(target.name) || !pins::Same(target.name, host::FileName(path))) return {};
    }
    const auto& item = state.Get(L"items").Get(target.name);
    const auto& locked = item.Get(L"readOnly");
    if (target.name.empty() || item.Get(L"apps").items.empty() || (!locked.IsNull() && locked.AsBool(true))) return {};
    const auto& icon = item.Get(L"icon");
    target.kind = icon.Get(L"kind").s;
    if (target.kind == L"themed") {
        target.dark = icon.Get(L"dark").s;
        target.light = icon.Get(L"light").s;
    } else if (target.kind == L"file" && LocalFile(icon.Get(L"path").s)) {
        target.icon = icon.Get(L"path").s;
        target.index = int(icon.Get(L"index").i);
    }
    return target;
}

std::optional<Target> Target::Refresh() const {
    auto latest = FindFolder(data, pid, path);
    if (!latest) return {};
    auto expected = *this;
    expected.revision = latest->revision;
    if (expected != *latest) return {};
    return latest;
}

bool Target::Rename(const std::wstring& text, const Current& current) const {
    if (!Leaf(text) || text == name || text.size() > 120 || text.front() == L'.') return false;
    auto args = Value::Obj();
    args.Set(L"name", Value::Str(text));
    const auto result = SendEdit(*this, L"rename", args, current);
    if (result != Result::kConflict) return result == Result::kSaved;
    // The revision covers every pin. Retry once only if the folder itself is unchanged.
    const auto latest = Refresh();
    return latest && latest->revision != revision &&
           SendEdit(*latest, L"rename", std::move(args), current) == Result::kSaved;
}

bool Target::ChangeIcon(const std::wstring& file, int number, const Current& current) const {
    if (!LocalFile(file)) return false;
    auto args = Value::Obj();
    args.Set(L"kind", Value::Str(L"file"));
    args.Set(L"path", Value::Str(file));
    args.Set(L"index", Value::Int(number));
    return SendEdit(*this, L"icon", std::move(args), current) == Result::kSaved;
}

struct Exchange::Pending {
    Mailbox box;
    Request request;

    bool Matches(const std::wstring& data, const Command& cmd) const {
        return JoinPath(Native(data), L"standalone") == box.root && cmd == request.cmd;
    }
};

Exchange::Exchange() = default;
Exchange::~Exchange() = default;

std::wstring Revision() {
    GUID id{};
    wchar_t text[40];
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, text, ARRAYSIZE(text))) return {};
    return text;
}

std::wstring Inbox(const std::wstring& data) {
    Mailbox box;
    return box.Open(data) ? box.inbox : std::wstring{};
}

bool Exchange::Publish(const std::wstring& data, const State& value) {
    Mailbox box;
    if (!Text(value.revision) || !box.Open(data) ||
        !Write(JoinPath(box.root, L"state.json"), Snapshot(value), true, [] { return true; }))
        return false;
    publishedRoot = box.root;
    publishedRevision = value.revision;
    return true;
}

std::optional<Command> Exchange::Next(const std::wstring& data, const std::wstring& revision) {
    held = false;
    if (pending) {
        if (pending->request.Live()) return {};
        pending->request.Consume();
        pending.reset();
    }
    Mailbox box;
    if (revision.empty() || !box.Open(data) || publishedRoot != box.root || publishedRevision != revision) return {};
    const auto now = Now();
    std::erase_if(taken, [&](const auto& entry) { return entry.second <= now; });
    for (const auto& id : Ids(box.inbox)) {
        Value request;
        Request job;
        if (!job.Read(box, id, request)) {
            const bool opened = job.info.nNumberOfLinks != 0;
            held = held || (!opened && Now() - Sent(id) < kWait);
            continue;
        }
        const auto sent = Sent(id), written = host::ToTicks(job.info.ftLastWriteTime);
        const auto read = Now();
        job.until = std::min(sent, written) + kWait;
        if (sent > read || written > read || read >= job.until || !taken.emplace(id, sent + kWait).second ||
            !Missing(job.answer)) {
            job.Consume();
            continue;
        }
        if (job.cmd.revision != revision) {
            job.Finish(L"conflict");
            continue;
        }
        if (request.fields.size() != 5 || !Arguments(request.Get(L"args"), job.cmd)) {
            job.Finish(L"badArgs");
            continue;
        }
        if (!job.Live()) {
            job.Consume();
            continue;
        }
        pending = std::make_unique<Pending>(std::move(box), std::move(job));
        return pending->request.cmd;
    }
    return {};
}

bool Exchange::Current(const std::wstring& data, const Command& cmd) const {
    return pending && pending->Matches(data, cmd) && pending->box.root == publishedRoot &&
           cmd.revision == publishedRevision && pending->request.Live();
}

bool Exchange::Reply(const std::wstring& data, const Command& cmd, bool ok, const std::wstring& revision) {
    if (!pending || !pending->Matches(data, cmd)) return false;
    const bool published =
        pending->box.root == publishedRoot && revision == publishedRevision && revision != cmd.revision;
    const bool sent = pending->request.Finish(!ok ? L"failed" : published ? nullptr : L"conflict", revision);
    pending.reset();
    return sent && (!ok || published);
}

}  // namespace own::folder_mail
