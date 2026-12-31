// SPDX-License-Identifier: GPL-3.0-only
// The taskbar thread as an add-on inside Explorer uses it: work posted to it from any thread, and the last run on it
// before the add-on's DLL goes.
//
//   std::atomic<bool> g_unloading;
//   [[clang::no_destroy]] bloom::TaskbarThread g_thread{g_unloading};
//   Start, on the taskbar thread:      if (!g_thread.Take()) return;
//   from any thread:                   g_thread.Post([] { Refresh(); });
//   Wh_ModBeforeUninit:                g_unloading = true;
//                                      g_thread.Finish(PrimaryTaskbar(), RunOn, Stop);
//   Wh_ModUninit:                      g_thread.Drain(3000);
//
// A callable still queued, or a handler still on something of XAML's, runs or destroys the DLL's code when its turn
// comes. When either is left after the waits here, the DLL is held in memory for good (HoldForGood): a leak, and an
// Explorer that goes on running.
//
// For mods: Wh_Log comes from windhawk_api.h, which the build includes first.
#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>

#include "addon_stop.h"
#include "win_event_hooks.h"

namespace bloom {

// Keeps the DLL this is built into mapped until the process ends.
inline void HoldForGood() {
    stopFlags |= kStopFailed;
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<PCWSTR>(&HoldForGood), &self))
        Wh_Log(L"the DLL could not be held: %u", GetLastError());
}

class TaskbarThread {
public:
    // `unloading` is the add-on's own flag: posted work that comes to run once it is set does nothing.
    explicit TaskbarThread(const std::atomic<bool>& unloading) : unloading_(unloading) {}

    // On the taskbar thread, as the add-on starts there. False when that thread has no dispatcher queue.
    bool Take() {
        auto queue = winrt::Windows::System::DispatcherQueue::GetForCurrentThread();
        if (!queue) return false;
        std::lock_guard guard(lock_);
        queue_ = std::move(queue);
        id_ = GetCurrentThreadId();
        return true;
    }

    // Null before Take and after Finish.
    winrt::Windows::System::DispatcherQueue Queue() const {
        std::lock_guard guard(lock_);
        return queue_;
    }

    // Runs `work` on the taskbar thread later, from any thread. False when it was not queued.
    bool Post(std::function<void()> work) {
        if (unloading_) return false;
        return Enqueue(winrt::Windows::System::DispatcherQueuePriority::Normal, [this, work = std::move(work)] {
            if (!unloading_) work();
        });
    }

    // Wh_ModBeforeUninit, with `unloading` set: runs `stop`, which takes down what the add-on has on the thread, and
    // waits for it. `runOn(window, work)` is the add-on's own way there, by a message to the taskbar. While Explorer
    // makes its taskbar anew there may be none, or none that takes the message; the thread and its queue are there all
    // the same, so `stop` then goes through the queue. False when the thread did not come to it: the DLL is then held.
    // The last run on the thread: Step is for one before it.
    template <typename RunOn>
    bool Finish(HWND taskbar, RunOn&& runOn, void (*stop)()) {
        bool ran = Step(taskbar, runOn, stop);
        Forget();
        return ran;
    }

    // A tray widget has no permanent window subclass. Use the same bounded stop as
    // when the taskbar window is being replaced, even if the old window is still there.
    bool Finish(void (*stop)()) {
        bool ran = !Queue() || StopByQueue(stop);
        Forget();
        return ran;
    }

    // As Finish, for an add-on that stops in more than one step: the thread stays known for the next.
    template <typename RunOn>
    bool Step(HWND taskbar, RunOn&& runOn, void (*stop)()) {
        DWORD id;
        {
            std::lock_guard guard(lock_);
            id = id_;
        }
        if (!id) return true;  // never started there
        bool ran = false, stopped = false;
        if (taskbar && GetWindowThreadProcessId(taskbar, nullptr) == id)
            runOn(taskbar, [&] {
                ran = true;
                try {
                    stop();
                    stopped = true;
                } catch (...) {
                    Wh_Log(L"taskbar work failed: %08X", winrt::to_hresult());
                    HoldForGood();
                }
            });
        return ran ? stopped : StopByQueue(stop);
    }

    // Wh_ModUninit: waits up to `ms` until every callable posted has run and is destroyed. False when some were left:
    // the DLL is then held.
    bool Drain(DWORD ms) {
        for (ULONGLONG until = GetTickCount64() + ms; posted_ > 0;) {
            if (GetTickCount64() >= until) {
                Wh_Log(L"%d posted calls left at unload", posted_.load());
                HoldForGood();
                return false;
            }
            Sleep(10);
        }
        return true;
    }

private:
    static constexpr DWORD kStopMs = 3000;

    void Forget() {
        std::lock_guard guard(lock_);
        queue_ = nullptr;
        id_ = 0;
    }

    // Counts a callable from before it is queued until after what it holds is destroyed: that runs the DLL's code too.
    struct Counted {
        std::atomic<int>& count;
        explicit Counted(std::atomic<int>& c) : count(c) { count++; }
        ~Counted() { count--; }
    };
    struct Call {
        std::shared_ptr<Counted> counted;  // destroyed last, after `work`
        std::function<void()> work;
        void operator()() const {
            try {
                work();
            } catch (...) {
                Wh_Log(L"posted work failed: %08X", winrt::to_hresult());
            }
        }
    };

    bool Enqueue(winrt::Windows::System::DispatcherQueuePriority priority, std::function<void()> work) {
        auto queue = Queue();
        if (!queue) return false;
        try {
            return queue.TryEnqueue(priority, Call{std::make_shared<Counted>(posted_), std::move(work)});
        } catch (...) {
            return false;
        }
    }

    bool StopByQueue(void (*stop)()) {
        struct Run {
            HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            std::atomic<bool> taken = false;  // by the thread, or by the wait below that gave up on it
            bool stopped = false;             // read only after done is signalled
            ~Run() {
                if (done) CloseHandle(done);
            }
        };
        auto run = std::make_shared<Run>();
        bool queued = run->done && Enqueue(winrt::Windows::System::DispatcherQueuePriority::High, [run, stop] {
                          if (run->taken.exchange(true)) return;
                          try {
                              stop();
                              run->stopped = true;
                          } catch (...) {
                              Wh_Log(L"taskbar work failed: %08X", winrt::to_hresult());
                              HoldForGood();  // a timer or window procedure may still belong to this DLL
                          }
                          events::Finish();
                          SetEvent(run->done);
                      });
        if (queued && WaitForSingleObject(run->done, kStopMs) == WAIT_OBJECT_0) return run->stopped;
        // One that has begun gets the same time once more.
        if (queued && run->taken.exchange(true) && WaitForSingleObject(run->done, kStopMs) == WAIT_OBJECT_0)
            return run->stopped;
        Wh_Log(L"the taskbar thread did not stop the add-on (%s)", queued ? L"busy" : L"not queued");
        HoldForGood();
        return false;
    }

    const std::atomic<bool>& unloading_;
    mutable std::mutex lock_;
    winrt::Windows::System::DispatcherQueue queue_{nullptr};  // under lock_
    DWORD id_ = 0;                                            // under lock_
    std::atomic<int> posted_ = 0;
};

}  // namespace bloom
