// SPDX-License-Identifier: GPL-3.0-only
#include "room.h"

#include <shellapi.h>

#include "names.h"

namespace own {

void Room::Take(UINT edge, RECT monitor, int thick) {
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
    if (there_ && edge == edge_ && EqualRect(&want, &asked_)) return;
    APPBARDATA data{sizeof(data), window_, kMsgRoom, edge, want, 0};
    if (!there_ && !SHAppBarMessage(ABM_NEW, &data)) return;
    there_ = true;
    edge_ = edge;
    thick_ = thick;
    asked_ = want;
    given_ = {};
    Settle();
}

void Room::Settle() {
    if (!there_) return;
    APPBARDATA data{sizeof(data), window_, kMsgRoom, edge_, asked_, 0};
    // Another program's strip may lie at the same edge: Windows moves this one beside it, as thick as before.
    SHAppBarMessage(ABM_QUERYPOS, &data);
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
    if (EqualRect(&data.rc, &given_)) return;
    given_ = data.rc;
    SHAppBarMessage(ABM_SETPOS, &data);
}

void Room::Again() {
    there_ = false;
}

void Room::Leave() {
    if (!there_) return;
    there_ = false;
    APPBARDATA data{sizeof(data), window_};
    SHAppBarMessage(ABM_REMOVE, &data);
}

}  // namespace own
