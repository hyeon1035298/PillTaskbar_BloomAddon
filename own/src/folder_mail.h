// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace own::folder_mail {

struct Command {
    std::wstring id, revision, verb, folder, name, item, app, kind, path, dark, light;
    int index = 0;
    std::vector<std::wstring> apps, names;
    bool operator==(const Command&) const = default;
};

struct App {
    std::wstring name, path, appId, file, program;
};

struct Pin {
    std::wstring kind, name, path, appId;
};

struct Folder {
    std::wstring name, kind, path, dark, light;
    int index = 0;
    std::vector<App> apps;
    bool readOnly = false;
};

struct State {
    std::wstring revision, root;
    bool enabled = false, running = false;
    std::wstring runningName;
    std::vector<App> loose;
    std::vector<Pin> pinned;
    std::vector<Folder> folders;
};

std::wstring Revision();
std::wstring Inbox(const std::wstring& data);

// An edit always names one published revision. The client has no operation on the source folder.
struct Target {
    std::wstring data, path, name, revision, icon, kind, dark, light;
    uint32_t pid = 0;
    int index = 0;
    bool operator==(const Target&) const = default;

    using Current = std::function<bool()>;
    std::optional<Target> Refresh() const;
    bool Rename(const std::wstring& text, const Current& current) const;
    bool ChangeIcon(const std::wstring& file, int number, const Current& current) const;
};

std::optional<Target> FindFolder(const std::wstring& data, uint32_t pid, const std::wstring& path);

// One serial worker owns the exchange. No handles or requests survive into a
// replacement worker, even if the previous worker is still finishing a file read.
class Exchange {
public:
    Exchange();
    ~Exchange();
    bool Publish(const std::wstring& data, const State& value);
    std::optional<Command> Next(const std::wstring& data, const std::wstring& revision);
    // The last Next could not open a request that is still in time. Nothing tells when its writer lets go of it.
    bool Held() const { return held; }
    // Check the caller's file before saving and publish the new state before replying.
    bool Current(const std::wstring& data, const Command& cmd) const;
    bool Reply(const std::wstring& data, const Command& cmd, bool ok, const std::wstring& revision);

private:
    struct Pending;
    std::unique_ptr<Pending> pending;
    std::map<std::wstring, uint64_t> taken;
    std::wstring publishedRoot, publishedRevision;
    bool held = false;
};

}  // namespace own::folder_mail
