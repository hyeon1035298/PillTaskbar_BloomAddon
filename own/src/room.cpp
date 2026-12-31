// SPDX-License-Identifier: GPL-3.0-only
#include "room.h"

#include <shellapi.h>

#include "../../host/util.h"
#include "names.h"
#include "windows_bar.h"

namespace own {

constexpr unsigned kRetries = 2;

void Room::Retry() {
    given_ = {};
    // After a short burst rely on the next shell notification or the normal clock wake.
    if (retries_ < kRetries) {
        ++retries_;
        windows_bar::Changed();
    }
}

void Room::Take(UINT edge, RECT monitor, int thick) {
    const HWND owner = windows_bar::Main();
    if (owner_ != owner) {
        owner_ = nullptr;
        removalPending_ = false;
    }
    if (!owner || IsRectEmpty(&monitor) || thick <= 0) return;
    RECT want = monitor;
    switch (edge) {
        case ABE_LEFT:
            want.right = want.left + thick;
            break;
        case ABE_TOP:
            want.bottom = want.top + thick;
            break;
        case ABE_RIGHT:
            want.left = want.right - thick;
            break;
        default:
            want.top = want.bottom - thick;
            break;
    }
    if (owner_ && !removalPending_ && edge == edge_ && EqualRect(&want, &asked_) && !IsRectEmpty(&given_)) return;
    APPBARDATA data{sizeof(data), window_, kMsgRoom, edge, want, 0};
    if (removalPending_) {
        owner_ = nullptr;
        removalPending_ = false;
        retries_ = 0;
    }
    if (!owner_ && !SHAppBarMessage(ABM_NEW, &data)) {
        // The shell may still have this window registered after an unanswered removal.
        if (!SHAppBarMessage(ABM_REMOVE, &data) || !SHAppBarMessage(ABM_NEW, &data)) return Retry();
    }
    owner_ = owner;
    edge_ = edge;
    thick_ = thick;
    asked_ = want;
    given_ = {};
    Settle();
}

void Room::Settle() {
    if (!owner_ || removalPending_ || settling_ || owner_ != windows_bar::Main()) return;
    settling_ = true;
    APPBARDATA data{sizeof(data), window_, kMsgRoom, edge_, asked_, 0};
    // Another program's strip may lie at the same edge: Windows moves this one beside it, as thick as before.
    if (!SHAppBarMessage(ABM_QUERYPOS, &data)) {
        settling_ = false;
        return Retry();
    }
    switch (edge_) {
        case ABE_LEFT:
            data.rc.right = data.rc.left + thick_;
            break;
        case ABE_TOP:
            data.rc.bottom = data.rc.top + thick_;
            break;
        case ABE_RIGHT:
            data.rc.left = data.rc.right - thick_;
            break;
        default:
            data.rc.top = data.rc.bottom - thick_;
            break;
    }
    // Asking for the same place again would tell every strip that something changed, this one too.
    if (!EqualRect(&data.rc, &given_)) {
        const RECT requested = data.rc;
        if (SHAppBarMessage(ABM_SETPOS, &data)) {
            given_ = requested;
            retries_ = 0;
        } else {
            Retry();
        }
    }
    settling_ = false;
}

bool Room::Leave() {
    if (owner_ && owner_ == windows_bar::Main()) {
        APPBARDATA data{sizeof(data), window_};
        // A missing reply says nothing about the health of the pill or the other monitors.
        settling_ = true;
        const auto removed = SHAppBarMessage(ABM_REMOVE, &data);
        settling_ = false;
        if (!removed) {
            if (!removalPending_) retries_ = 0;
            removalPending_ = true;
            if (retries_ < kRetries) {
                Retry();
                return false;
            }
            host::Log(
                L"Appbar removal not confirmed after %u attempts; the strip may stay reserved until Explorer restarts.",
                kRetries + 1);
        }
    }
    removalPending_ = false;
    retries_ = 0;
    owner_ = nullptr;
    return true;
}

}  // namespace own
