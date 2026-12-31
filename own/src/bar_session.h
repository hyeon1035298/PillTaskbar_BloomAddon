// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "bar.h"

#include <map>
#include <memory>
#include <set>

#include "deadman.h"
#include "folder_bridge.h"
#include "names.h"
#include "pin_watch.h"
#include "reveal_front.h"
#include "wall_clock.h"
#include "windows_bar.h"

namespace own::bar_session {

enum Timer : UINT_PTR {
    kGather = 1,
    kMinute = 2,
    kSettings = 3,
    kAskForIcons = 4,
    kArrange = 5,
    kFolderRefresh = 6,
    kRoom = 7
};
enum class PinRead { kReady, kPending, kIncomplete };
inline constexpr UINT kGatherMs = 15;  // changes that come together are drawn once
inline constexpr UINT_PTR kRetryPins = 0x50494E;
inline constexpr UINT kPinRetryMs = 250, kMaxPinRetryMs = 8000, kMaxWindowsRetryMs = 60000;
inline constexpr UINT kArrangeMs = 80;     // group a slide, a work-area change and the AppBar callbacks it causes
inline constexpr UINT kSettingsMs = 10;    // group a file replacement without waiting for a slider to stop
inline constexpr UINT kReadAgainMs = 32;   // give a program that holds the file time to finish
inline constexpr UINT kRoomQuietMs = 150;  // let a drag finish before Windows refits maximized windows
inline constexpr unsigned kReadRetries = 6;
inline constexpr UINT kIconRefreshMs = 200;  // avoid a shell icon extraction for every slider position
inline constexpr UINT kAwayMs = 400;         // Windows' taskbar has gone in by then
inline constexpr UINT kRetryLayoutMs = 250;
inline constexpr DWORD kFirstSignsMs = 500;
inline constexpr UINT_PTR kSecond = 0x434C4B;

// What the pill's thread waits for besides messages.
enum Signal : size_t {
    kOwnerEnded,
    kFrontEnded,
    kGuardEnded,
    kSettingsWritten,
    kBloomWritten,
    kUsageWritten,
    kPinsWritten,
    kSignals
};

struct Fetched {
    std::vector<App> apps;
    unsigned order;  // zero for pictures; otherwise the generation of a Windows order request
    fetch::Source source;
    uint64_t serial;
    std::vector<std::wstring> missed;
};

HANDLE WatchDirectory(const std::wstring& path);
HANDLE WatchBloom();
std::wstring PinDirectory(const Start& start);

class Bar {
public:
    explicit Bar(const Start& start) : start_(start) {}
    ~Bar();
    int Run();

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l);
    LRESULT On(UINT message, WPARAM w, LPARAM l);
    bool Monitors(const std::vector<windows_bar::Position>& positions, bool force);
    void Arrange(bool force = false, UINT delay = kArrangeMs);
    void RetryLayout(bool usable = false);
    bool Stopping() const;
    void Gather();
    void Refresh();
    void CheckCoverage();
    void FolderState(Shown& view, bool editable);
    bool CommitFolders(unsigned generation, folder_book::Change&& change, const folder_book::Gesture* drag);
    void FollowFront(bool tick = false);
    Shown OnDisplay(Shown local, HMONITOR monitor) const;
    void Clock();
    void PreparePage(bool retry = false);
    void Learn(const std::vector<std::wstring>& ids, int dips);
    void ReadUsage();
    void WatchUsage();
    void ConfigureFolders();
    void Signalled(size_t which);
    void QueueSettings(UINT wait = kSettingsMs);
    void SettingsMayDiffer();
    void ApplySettings(const Options& before, bool languageChanged);
    void CancelRoomChange();
    void Take(Fetched& fetched);
    void PutWindowsAway(bool force = false);
    void Leave(int code);
    void LoadPins(bool retry = false);
    void StopFollowing();
    bool CheckPins(HWND bar, bool reconnect = false);
    void LearnPins(bool missingOnly = false);
    void ReloadIcons();
    void RetryPins(UINT limit = kMaxPinRetryMs);
    bool CanStartLocal() const;
    void Change(pins::Action action, const std::wstring& id, const std::wstring& to);
    bool Use(pins::Order next, bool save);
    const pins::Entry* Known(const AppWindow& window, const std::vector<AppWindow>& windows) const;

    Start start_;
    Deadman deadman_{Deadman::kThreads[0]};
    HWND host_ = nullptr;
    HANDLE signals_[kSignals]{};
    std::vector<std::unique_ptr<Pill>> pills_;
    std::map<HMONITOR, HWND> covered_;
    reveal::Foreground foreground_;
    HWND announced_ = nullptr;
    UINT frontDelay_ = 0;
    std::map<std::wstring, App, pins::Less> apps_;
    struct DetailRequest {
        uint64_t serial;
        bool retry;
    };
    uint64_t fetchSerial_ = 0;
    std::map<std::wstring, DetailRequest, pins::Less> detailRequests_;
    pins::Order order_;
    pins::Store pinStore_;
    folder_book::Bridge folders_;
    std::vector<App> unverified_;  // UI Automation sees running buttons too. Never part of the editable order.
    UINT pinRetryMs_ = 0;
    pins::WindowsWatch pinWatch_;
    unsigned pinRequest_ = 0;
    bool verifiedPins_ = false;
    unsigned generation_ = 0;
    PinRead pinRead_ = PinRead::kReady;
    std::wstring pinDirectory_;
    std::set<std::wstring, pins::Less> asked_, retryDetails_;
    bool resizeIcons_ = false;
    std::vector<usage::Meter> meters_;
    usage::Direction usageDirection_{start_.options.usageLeft};
    std::map<std::wstring, App> marks_;
    std::map<std::wstring, unsigned, pins::Less> markFailures_;
    std::vector<system_signs::Sign> signs_;
    wall_clock::Reading clock_;
    media::Song song_;
    UINT taskbarCreated_ = 0;
    std::vector<windows_bar::Position> positions_;
    bool hides_ = false, arrangePending_ = false, forceLayout_ = false;
    ULONGLONG roomDue_ = 0;
    bool gatherPending_ = false;
    ULONGLONG layoutDeadline_ = 0;
    int made_ = 0;  // pills, to number them
    int exit_ = kStopped;
    bool settingsPending_ = false, running_ = false, claimed_ = false, leaving_ = false;
    unsigned readRetries_ = 0;
};

}  // namespace own::bar_session
