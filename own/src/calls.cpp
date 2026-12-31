// SPDX-License-Identifier: GPL-3.0-only
#include "calls.h"

#include <shellapi.h>

#include <atomic>
#include <mutex>
#include <optional>
#include <utility>

#include "app_sound.h"
#include "discord_call.h"
#include "media.h"

namespace own::calls {
namespace {
namespace dc = bloom::call;
using bloom::sound::Voice;

struct Request {
    uint64_t start;
    bool off;
};
struct Worker {
    HWND host;
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::atomic<bool> stop = false;
    std::mutex lock;
    State state;
    std::optional<Request> request;

    ~Worker() { CloseHandle(wake); }
    void Publish(State next) {
        std::lock_guard guard(lock);
        if (stop || state == next) return;
        state = std::move(next);
        PostMessageW(host, kChanged, 0, 0);
    }
};
std::shared_ptr<Worker> g_worker;
HANDLE g_thread;

// The microphone outlives any number of page processes. Only undo changes this bar made.
struct Muted {
    Voice ours;
    void Restore() {
        if (ours) ours.Mute(false);
        ours = {};
    }
    ~Muted() { Restore(); }
};

void Watch(Worker& worker, HKEY key, HANDLE change) {
    dc::Follower follower;
    std::optional<dc::Call> call;
    State state;
    Muted muted;
    bool arm = true;
    constexpr DWORD kEndingMs = 500, kRecentMs = 1500, kRestMs = 60000;
    constexpr uint64_t kRecent = 10 * 10'000'000ull;
    while (!worker.stop) {
        if (arm && RegNotifyChangeKeyValue(key, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, change,
                                           TRUE) != ERROR_SUCCESS)
            break;
        std::optional<Request> request;
        {
            std::lock_guard guard(worker.lock);
            request = std::exchange(worker.request, std::nullopt);
        }
        const auto live = dc::Running(dc::ReadMicUses(), dc::Runs);
        const uint64_t now = uint64_t(media::Now());
        // Switching clients is not switching microphones. A queued press belongs to the old client.
        if (live && call && live->program != call->program) follower = {};
        const auto next = follower.Next(live, now);
        if (call != next) {
            request.reset();
            muted.Restore();
            state = {};
            call = next;
            if (call) {
                state.start = call->start;
                HICON icon = nullptr;
                if (ExtractIconExW(call->program.c_str(), 0, &icon, nullptr, 1) == 1 && icon)
                    state.icon.reset(icon, DestroyIcon);
            }
        }
        if (live && call && !worker.stop) {
            state.use = live->start;
            auto input = Voice::Of(bloom::sound::Way::kIn, [&](DWORD pid) { return dc::IsOf(pid, call->program); });
            state.speaks = bool(input);
            if (input && request && request->start == state.start && !worker.stop) {
                if (!request->off) {
                    input.Mute(false);
                    muted.Restore();
                } else if (!input.Muted()) {
                    input.SilenceInto(muted.ours);
                }
            }
            state.muted = input.Muted();
        } else {
            state.speaks = false;
        }
        worker.Publish(state);
        const DWORD delay = !call                       ? INFINITE
                            : follower.Ending()         ? kEndingMs
                            : now < state.use + kRecent ? kRecentMs
                                                        : kRestMs;
        HANDLE all[]{worker.wake, change};
        const DWORD result = WaitForMultipleObjects(2, all, FALSE, delay);
        if (result == WAIT_FAILED) break;
        arm = result == WAIT_OBJECT_0 + 1;
    }
}

DWORD WINAPI Work(void* data) {
    std::unique_ptr<std::shared_ptr<Worker>> hold(static_cast<std::shared_ptr<Worker>*>(data));
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 0;
    HKEY key = nullptr;
    HANDLE change = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (change && RegOpenKeyExW(HKEY_CURRENT_USER, dc::kMicrophoneKey, 0, KEY_NOTIFY, &key) == ERROR_SUCCESS) {
        try {
            Watch(**hold, key, change);
        } catch (...) {
        }
        (**hold).Publish({});
        RegCloseKey(key);
    }
    if (change) CloseHandle(change);
    CoUninitialize();
    return 0;
}
}  // namespace

void Start(HWND host) {
    if (g_worker) return;
    auto worker = std::make_shared<Worker>();
    if (!worker->wake) return;
    worker->host = host;
    auto* data = new std::shared_ptr<Worker>(worker);
    g_thread = CreateThread(nullptr, 0, Work, data, 0, nullptr);
    if (!g_thread) {
        delete data;
        return;
    }
    g_worker = std::move(worker);
}

void Stop(bool wait) {
    if (!g_worker) return;
    g_worker->stop = true;
    SetEvent(g_worker->wake);
    if (wait) WaitForSingleObject(g_thread, 3000);
    CloseHandle(std::exchange(g_thread, nullptr));
    g_worker.reset();
}

State Current() {
    if (!g_worker) return {};
    std::lock_guard guard(g_worker->lock);
    return g_worker->state;
}

void Mute(uint64_t start, bool off) {
    if (!g_worker || !start) return;
    std::lock_guard guard(g_worker->lock);
    if (g_worker->state.start != start || !g_worker->state.speaks) return;
    g_worker->request = Request{start, off};
    SetEvent(g_worker->wake);
}
}  // namespace own::calls
