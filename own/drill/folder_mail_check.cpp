// SPDX-License-Identifier: GPL-3.0-only
// Link folder_mail.cpp and host/{json,util}.cpp with -municode -lole32.
// Only the unique subdirectory created under the supplied scratch directory is used.
#include "../src/folder_mail.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>

#include "../../host/json.h"
#include "../../host/util.h"

namespace {
using namespace own::folder_mail;
using host::JoinPath;
using host::json::Value;
int count = 0;

void Check(bool ok, int line) {
    if (!ok) {
        std::printf("failed at line %d, last error %lu\n", line, GetLastError());
        std::exit(1);
    }
    ++count;
}
#define CHECK(test) Check(bool(test), __LINE__)

Value Read(const std::wstring& path) {
    std::string bytes;
    Value value;
    CHECK(host::ReadFileBytes(path, bytes) && host::json::Parse(bytes, value));
    return value;
}

std::wstring Id(int sequence, int age = 0) {
    const uint64_t ticks = host::NowTicks() - age * host::kTicksPerSecond;
    FILETIME ft{DWORD(ticks), DWORD(ticks >> 32)};
    SYSTEMTIME t{};
    FileTimeToSystemTime(&ft, &t);
    return host::Format(L"%04u%02u%02uT%02u%02u%02u%03u-%04d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                        t.wMilliseconds, sequence);
}

void Run(const std::wstring& data) {
    Exchange mail;
    const auto inbox = Inbox(data), root = JoinPath(data, L"standalone");
    CHECK(inbox == JoinPath(root, L"inbox"));
    CHECK(Inbox(L"\\\\invalid\\share").empty() && Inbox(JoinPath(data, L"..")).empty());
    const auto note = JoinPath(data, L"Note.lnk"), picture = JoinPath(data, L"Picture.ico");
    const std::wstring token = L"shell:AppsFolder\\Drill_123!App";
    CHECK(host::WriteFileAtomic(note, "fixture") && host::WriteFileAtomic(picture, "icon"));
    State state{Revision(), data, true, true, L"Running"};
    const auto first = state.revision;
    state.pinned = {{L"app", L"Note", token, L"Drill_123!App"}, {L"folder", L"Work"}, {L"running"}};
    state.folders = {{L"Work", L"themed", {}, picture, picture, 0, {{L"Note", note, L"Drill.Note", L"Note.lnk"}}}};
    state.loose = {{L"Loose", {}, L"Drill.Loose", {}, note}};
    CHECK(!first.empty() && mail.Publish(data, state));
    const auto snapshot = JoinPath(root, L"state.json");
    auto obj = Read(snapshot);
    CHECK(obj.Get(L"pid").AsInt() == GetCurrentProcessId() && obj.Get(L"revision").s == first);
    CHECK(obj.Get(L"folders").Get(L"enabled").b && obj.Get(L"folders").Get(L"path").s == data);
    const auto& pinned = obj.Get(L"pinned").items;
    CHECK(pinned.size() == 3 && pinned[0].Get(L"path").s == token && pinned[2].Get(L"kind").s == L"running");
    const auto& folder = obj.Get(L"items").Get(L"Work");
    CHECK(folder.Get(L"icon").Get(L"dark").s == picture && folder.Get(L"icon").Get(L"light").s == picture);
    CHECK(folder.Get(L"apps").items.size() == 1 && folder.Get(L"apps").items[0].Get(L"file").s == L"Note.lnk");
    const auto& running = obj.Get(L"running");
    CHECK(running.Get(L"enabled").b && running.Get(L"apps").items.size() == 1 &&
          running.Get(L"apps").items[0].Get(L"appId").s == L"Drill.Loose" &&
          running.Get(L"apps").items[0].Get(L"program").s == note);

    auto input = [&](const std::wstring& id) { return JoinPath(inbox, id + L".json"); };
    auto output = [&](const std::wstring& id) { return JoinPath(root, L"outbox\\" + id + L".json"); };
    auto put = [&](const std::wstring& id, const std::string& command, DWORD pid = GetCurrentProcessId()) {
        auto text = R"({"id":")" + host::Narrow(id) + R"(","cmd":)" + command + R"(,"pid":)" + std::to_string(pid) +
                    R"(,"revision":")" + host::Narrow(state.revision) + R"("})";
        CHECK(host::WriteFileAtomic(input(id), text));
    };
    auto next = [&] { return mail.Next(data, state.revision); };
    const std::string dissolve = R"("dissolve","args":{"folder":"Work"})";
    auto other = Id(1), old = Id(2, 6), rename = Id(3), stale = Id(4);
    put(other, dissolve, GetCurrentProcessId() + 1);
    put(old, dissolve);
    put(stale, dissolve);
    put(rename, R"("rename","args":{"folder":"Work","name":"\uAC00\uB098"})");
    auto cmd = next();
    CHECK(cmd && cmd->id == rename && cmd->verb == L"rename" && cmd->name == L"\uac00\ub098");
    CHECK(mail.Current(data, *cmd) && !next());
    CHECK(host::FileExists(input(other)) && !host::FileExists(input(old)) && !host::FileExists(output(old)));
    state.revision = Revision();
    CHECK(state.revision != first && mail.Publish(data, state) && !mail.Current(data, *cmd));
    CHECK(mail.Reply(data, *cmd, true, state.revision) && !host::FileExists(input(rename)));
    auto answer = Read(output(rename));
    CHECK(answer.Get(L"ok").b && answer.Get(L"revision").s == Read(snapshot).Get(L"revision").s);
    CHECK(!next() && Read(output(stale)).Get(L"error").s == L"conflict");
    CHECK(!host::FileExists(input(stale)) && !mail.Reply(data, *cmd, true, state.revision));

    auto cancel = Id(5);
    put(cancel, dissolve);
    cmd = next();
    CHECK(cmd && mail.Current(data, *cmd));
    CHECK(DeleteFileW(input(cancel).c_str()));
    CHECK(!mail.Current(data, *cmd) && !mail.Reply(data, *cmd, false, state.revision) &&
          !host::FileExists(output(cancel)));
    put(cancel, dissolve);
    CHECK(!next() && !host::FileExists(input(cancel)));
    auto changed = Id(6);
    put(changed, dissolve);
    cmd = next();
    CHECK(cmd && MoveFileW(input(changed).c_str(), JoinPath(data, L"withdrawn").c_str()));
    put(changed, dissolve, GetCurrentProcessId() + 1);
    CHECK(!mail.Current(data, *cmd) && !mail.Reply(data, *cmd, false, state.revision));
    CHECK(host::FileExists(input(changed)) && !host::FileExists(output(changed)));

    auto expired = Id(7);
    put(expired, dissolve);
    host::Handle file(
        CreateFileW(input(expired).c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    FILETIME early{1, 0};
    CHECK(file && SetFileTime(file.get(), nullptr, nullptr, &early));
    file.Reset();
    CHECK(!next() && !host::FileExists(input(expired)) && !host::FileExists(output(expired)));
    auto invalid = Id(8);
    put(invalid, R"("add","args":{"folder":"Work","app":"\\\\invalid\\example.lnk"})");
    CHECK(!next() && Read(output(invalid)).Get(L"error").s == L"badArgs");
    auto mixed = Id(9);
    put(mixed, R"("order","args":{"folder":"Work","names":["Note.lnk",false]})");
    CHECK(!next() && Read(output(mixed)).Get(L"error").s == L"badArgs");

    const auto shortcut = host::json::Write(Value::Str(note)), icon = host::json::Write(Value::Str(picture));
    put(Id(10), R"("create","args":{"name":"Work","apps":[)" + shortcut + R"(,"shell:AppsFolder\\Drill_123!App"]})");
    cmd = next();
    CHECK(cmd && cmd->apps.size() == 2 && cmd->apps[0] == note && cmd->apps[1] == token);
    CHECK(mail.Reply(data, *cmd, false, state.revision));
    CHECK(!Read(output(cmd->id)).Get(L"ok").b && Read(output(cmd->id)).Get(L"error").s == L"failed");
    put(cmd->id, dissolve);
    CHECK(DeleteFileW(output(cmd->id).c_str()) && !next() && !host::FileExists(input(cmd->id)));
    put(Id(11), R"("icon","args":{"folder":"Work","kind":"file","path":)" + icon + R"(,"index":-3})");
    cmd = next();
    CHECK(cmd && cmd->kind == L"file" && cmd->index == -3 && cmd->path == picture);
    CHECK(!mail.Reply(data, *cmd, true, state.revision) && !Read(output(cmd->id)).Get(L"ok").b);
    put(Id(12), R"("icon","args":{"folder":"Work","kind":"themed","dark":)" + icon + R"(,"light":)" + icon + "}");
    cmd = next();
    CHECK(cmd && cmd->kind == L"themed" && cmd->dark == picture && cmd->light == picture);
    CHECK(mail.Reply(data, *cmd, false, state.revision));
    put(Id(10000), R"("order","args":{"folder":"Work","names":["B.lnk","A.lnk"]})");
    cmd = next();
    CHECK(cmd && cmd->names.size() == 2 && cmd->names[0] == L"B.lnk" && cmd->names[1] == L"A.lnk");
    CHECK(mail.Reply(data, *cmd, false, state.revision));

    const auto alias = JoinPath(data, L"alias");
    if (CreateSymbolicLinkW(alias.c_str(), root.c_str(),
                            SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        CHECK(Inbox(alias).empty() && !mail.Publish(alias, state));
        CHECK(Inbox(JoinPath(alias, L"inbox")).empty());
        const auto linked = input(Id(14));
        CHECK(CreateSymbolicLinkW(linked.c_str(), note.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE));
        CHECK(!next() && host::FileExists(linked) && host::FileExists(note));
        std::puts("reparse: passed");
    } else {
        std::printf("reparse: skipped (%lu)\n", GetLastError());
    }
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    wchar_t base[MAX_PATH];
    const auto length = GetFullPathNameW(argv[1], ARRAYSIZE(base), base, nullptr);
    if (!length || length >= ARRAYSIZE(base) || base[1] != L':') return 2;
    const auto data = host::JoinPath(base, L"mail-" + own::folder_mail::Revision());
    if (!CreateDirectoryW(data.c_str(), nullptr)) return 2;
    Run(data);
    std::printf("folder mail: %d checks passed\n", count);
    return 0;
}
