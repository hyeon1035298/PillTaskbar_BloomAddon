// SPDX-License-Identifier: GPL-3.0-only
// The strip of a monitor that windows keep free for the pill, asked for with SHAppBarMessage as any program can. It is
// on the pill's edge, whichever edge Windows' own taskbar has, and Windows gives it back when the window is gone.
#pragma once

#include <windows.h>

namespace own {

class Room {
public:
    explicit Room(HWND window) : window_(window) {}
    ~Room() { Leave(); }
    Room(const Room&) = delete;

    void Take(UINT edge, RECT monitor, int thick);  // ABE_LEFT and so on
    void Settle();                                  // other strips have changed
    bool Leave();

private:
    void Retry();
    HWND window_;
    HWND owner_ = nullptr;  // ABM_NEW belongs to this particular Windows taskbar
    bool removalPending_ = false;
    bool settling_ = false;
    unsigned retries_ = 0;
    UINT edge_ = 0;
    int thick_ = 0;
    RECT asked_{}, given_{};
};

}  // namespace own
