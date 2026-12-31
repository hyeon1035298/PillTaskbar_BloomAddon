// SPDX-License-Identifier: GPL-3.0-only
#include "windows_bar.h"

#include <shellapi.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <utility>

#include "deadman.h"
#include "names.h"
#include "tray_state.h"

namespace own::windows_bar {

namespace {

using tray::Claim;
using tray::kKeeper;
using tray::kStateMs;
using tray::kUserState;
using tray::kVeil;
using tray::Progress;
using tray::State;
using tray::Token;
using tray::Unveil;

constexpr UINT kRetryMs = 80;
constexpr int kAttempts = 3;

std::mutex g_lock;
HWND g_host;
std::vector<Position> g_covered;
std::function<bool()> g_guarded;
// UI thread only. A shell can acknowledge SETSTATE but keep its fixed edge.
// Use its existing reservation until that shell or its preference changes.
thread_local HWND g_fixedEdge;

bool Guarded() {
    std::lock_guard hold(g_lock);
    return g_guarded && g_guarded();
}

// Not MonitorFromWindow first: a hidden taskbar's window lies mostly on the monitor beyond its edge, if there is one.
HMONITOR MonitorOf(HWND bar) {
    if (auto monitor = HMONITOR(GetPropW(bar, L"TaskbarMonitor"))) {
        MONITORINFO info{sizeof(info)};
        return GetMonitorInfoW(monitor, &info) ? monitor : nullptr;
    }
    const HMONITOR nearest = MonitorFromWindow(bar, MONITOR_DEFAULTTONULL);
    // Desktops without TaskbarMonitor can have a second screen immediately across the reveal line.
    HMONITOR previous = nullptr;
    {
        std::lock_guard hold(g_lock);
        for (const Position& p : g_covered)
            if (p.bar == bar) previous = p.monitor;
    }
    const bool first = bar == Main();
    const HMONITOR primary = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (first) previous = primary;
    if (previous && previous == nearest) return nearest;
    RECT r;
    if (!GetWindowRect(bar, &r) || IsRectEmpty(&r)) return nearest;
    const bool side = r.bottom - r.top > r.right - r.left;
    auto spans = [&](HMONITOR screen) {
        MONITORINFO info{sizeof(info)};
        RECT seen;
        if (!screen || !GetMonitorInfoW(screen, &info) || !IntersectRect(&seen, &r, &info.rcMonitor)) return false;
        const RECT& m = info.rcMonitor;
        return side ? r.top == m.top && r.bottom == m.bottom : r.left == m.left && r.right == m.right;
    };
    // While Windows slides the tray across a shared edge the larger intersection changes
    // halfway through. Keep its display for the entire slide, not just the final reveal line.
    if (previous && (first || previous != primary) && spans(previous)) return previous;
    if (!first && nearest == primary) {
        // On a cold start a secondary tray can already be hidden over the primary screen.
        // Neither the primary nor a display touched only at a corner can own that tray.
        const LONG x = r.left + (r.right - r.left) / 2, y = r.top + (r.bottom - r.top) / 2;
        for (POINT end :
             {side ? POINT{r.left, y} : POINT{x, r.top}, side ? POINT{r.right - 1, y} : POINT{x, r.bottom - 1}}) {
            HMONITOR screen = MonitorFromPoint(end, MONITOR_DEFAULTTONULL);
            if (screen != primary && spans(screen)) return screen;
        }
    }
    return nearest;
}

bool Locate(HWND bar, Position& position) {
    const HMONITOR monitor = MonitorOf(bar);
    MONITORINFO info{sizeof(info)};
    RECT r;
    if (!monitor || !GetMonitorInfoW(monitor, &info) || !GetWindowRect(bar, &r) || IsRectEmpty(&r)) return false;
    const RECT& m = info.rcMonitor;
    const bool side = r.bottom - r.top > r.right - r.left;
    position = {bar, monitor,
                side ? (r.left + r.right < m.left + m.right ? Edge::kLeft : Edge::kRight)
                     : (r.top + r.bottom < m.top + m.bottom ? Edge::kTop : Edge::kBottom)};
    return true;
}

// SetWindowRgn waits for the taskbar's thread, which answers nobody while it slides its window, so the region is there
// when the slide has ended and not before.
bool Veil(HWND bar) {
    const HANDLE token = Token(GetCurrentProcessId());
    if (!Guarded() || GetPropW(Main(), kKeeper) != token) return false;
    const HANDLE previous = GetPropW(bar, kVeil);
    tray::region::Region original;
    if (!original.handle) return false;
    const int kind = GetWindowRgn(bar, original.handle);
    if (kind == NULLREGION) {
        // Never claim an empty region from Windows. An existing veil carries its own snapshot across transfers.
        if (previous && previous != token && !SetPropW(bar, kVeil, token)) return false;
        return true;
    }
    if (previous && (!tray::region::RestoreWorkArea(bar) || !tray::ForgetVeil(bar, previous))) return false;
    tray::region::Region nothing;
    if (!nothing.handle || !SetPropW(bar, kVeil, token)) return false;
    if (kind != ERROR && !tray::region::Save(bar, original.handle)) {
        // The shell's own shape is safer than a veil no other process could undo.
        return tray::ForgetVeil(bar, token);
    }
    Progress();
    RECT box;
    const bool unchanged = kind == ERROR ? GetWindowRgnBox(bar, &box) == ERROR
                                         : GetWindowRgn(bar, nothing.handle) > NULLREGION &&
                                               EqualRgn(original.handle, nothing.handle) &&
                                               SetRectRgn(nothing.handle, 0, 0, 0, 0);
    if (unchanged && GetPropW(bar, kVeil) == token && nothing.Apply(bar)) return true;
    tray::ForgetVeil(bar, token);
    return false;
}

// A crash replacement has no old host to transfer an already veiled secondary window.
void TransferVeils(HANDLE from, HANDLE to) {
    if (!from || from == to) return;
    for (HWND b : Find())
        if (GetPropW(b, kVeil) == from) SetPropW(b, kVeil, to);
}

bool AcceptFixed(HWND bar, DWORD& fixedBy) {
    // Only the veil is ours. The window property can outlive both processes and would otherwise
    // make a later external switch to auto-hide look like a change we need to undo.
    if (GetPropW(bar, kUserState) && !RemovePropW(bar, kUserState)) return false;
    fixedBy = 0;
    g_fixedEdge = bar;
    return true;
}

}  // namespace

bool HoldState() {
    return tray::HoldState();
}

void Protect(Deadman* ui, std::function<bool()> guarded) {
    tray::g_ui = ui;
    std::lock_guard hold(g_lock);
    g_guarded = std::move(guarded);
}

bool Is(HWND window) {
    return tray::Is(window);
}

std::vector<HWND> Find() {
    return tray::Find();
}

HWND Main() {
    return tray::Main();
}

std::vector<Position> Positions() {
    bool complete;
    return Positions(complete);
}

std::vector<Position> Positions(bool& complete) {
    complete = false;
    std::vector<Position> positions;
    DWORD explorer = 0;
    const HWND first = Main();
    if (!first || !GetWindowThreadProcessId(first, &explorer)) return positions;
    complete = true;
    for (HWND bar : Find()) {
        DWORD pid = 0;
        Position at;
        if (!GetWindowThreadProcessId(bar, &pid) || pid != explorer) continue;
        if (bar != first && !IsWindowVisible(bar)) continue;
        if (!Locate(bar, at) ||
            std::any_of(positions.begin(), positions.end(), [&](auto& p) { return p.monitor == at.monitor; })) {
            complete = false;
            continue;
        }
        positions.push_back(at);
    }
    if (positions.empty() || positions.front().bar != first) complete = false;
    return positions;
}

Edge EdgeOn(HMONITOR monitor) {
    for (const auto& position : Positions())
        if (position.monitor == monitor) return position.edge;
    return Edge::kBottom;
}

bool Out(HWND bar) {
    RECT r, seen;
    MONITORINFO info{sizeof(info)};
    if (!IsWindowVisible(bar) || !GetWindowRect(bar, &r)) return false;
    if (!GetMonitorInfoW(MonitorOf(bar), &info)) return false;
    if (!IntersectRect(&seen, &r, &info.rcMonitor)) return false;
    // The line that stays at the edge is two pixels, a small part of any taskbar's height.
    return std::min(seen.right - seen.left, seen.bottom - seen.top) * 4 > std::min(r.right - r.left, r.bottom - r.top);
}

bool Veiled(HWND bar) {
    return tray::Veiled(bar);
}

bool Cover(HWND host, const std::vector<Position>& positions) {
    {
        std::lock_guard hold(g_lock);
        g_host = host;
        g_covered = positions;
    }
    if (!host) return true;
    bool ok = true;
    for (HWND bar : Find()) {
        Progress();
        if (!Guarded()) return false;
        Claim claim;
        if (!claim.fixedBy) {
            ok = false;
            continue;
        }
        Position at;
        const bool covered = Locate(bar, at) && std::find(positions.begin(), positions.end(), at) != positions.end();
        if (covered && Out(bar)) {
            if ((!Veil(bar) || (g_fixedEdge && !Veiled(bar))) && Out(bar)) ok = false;
        } else
            ok &= Unveil(bar, GetCurrentProcessId());
    }
    return ok;
}

void Changed(bool display) {
    std::lock_guard hold(g_lock);
    if (g_host) PostMessageW(g_host, display ? WM_DISPLAYCHANGE : kMsgRoom, 0, 0);
}

void UserSetAutoHide(HWND bar, bool hide) {
    Claim claim(3 * kStateMs + kRetryMs);
    if (!claim.fixedBy || !bar || bar != Main()) return;
    const DWORD pid = GetCurrentProcessId();
    const HANDLE keeper = GetPropW(bar, kKeeper);
    if (keeper ? keeper != Token(pid) : *claim.fixedBy != pid) return;
    const auto kept = UINT_PTR(GetPropW(bar, kUserState));
    // A fixed fallback has no temporary bit to reconcile. Let PutAway read the actual setting.
    if (!kept && !*claim.fixedBy) return Changed();
    const auto desired = ((kept ? kept - 1 : 0) & ~UINT_PTR(ABS_AUTOHIDE)) | (hide ? ABS_AUTOHIDE : 0);
    if (SetPropW(bar, kUserState, HANDLE(desired + 1))) {
        *claim.fixedBy = hide ? 0 : pid;
        Changed();
    }
}

void Keep(HWND bar) {
    // A move may be the result of the UI's own state change. Never block the forwarding thread on it.
    Claim claim(0);
    if (!claim.fixedBy) return Changed();
    Position at;
    const bool found = Locate(bar, at);
    bool covered;
    {
        std::lock_guard hold(g_lock);
        if (!g_host) return;
        covered = found && std::find(g_covered.begin(), g_covered.end(), at) != g_covered.end();
    }
    if (covered && Out(bar)) {
        if (!Veiled(bar)) Changed();
        Veil(bar);
    } else {
        if (!covered) Changed();
        Unveil(bar, GetCurrentProcessId());
    }
}

bool PutAway(HWND bar) {
    const DWORD pid = GetCurrentProcessId();
    const HANDLE token = Token(pid);
    for (int i = 0; i < kAttempts; ++i) {
        Progress();
        if (!Guarded()) return false;
        if (i) Sleep(kRetryMs);
        Claim claim;
        if (!claim.fixedBy) continue;
        DWORD now = 0;
        if (!State(bar, ABM_GETSTATE, now)) continue;
        if (!Guarded()) return false;
        // An observed transition back to visible is a user change, not our temporary auto-hide.
        const auto kept = UINT_PTR(GetPropW(bar, kUserState));
        const bool fixed = !(now & ABS_AUTOHIDE) || (kept ? !((kept - 1) & ABS_AUTOHIDE) : *claim.fixedBy != 0);
        const DWORD desired = fixed ? now & ~DWORD(ABS_AUTOHIDE) : now;
        const HANDLE previous = GetPropW(bar, kKeeper);
        if (previous != token && !SetPropW(bar, kKeeper, token)) return false;
        TransferVeils(previous ? previous : Token(*claim.fixedBy), token);
        // A bar that takes over from one on a fixed edge finds it as that one left it: this process keeps the
        // shell and its veil, and no state waits to be given back. Asking such a shell to hide once more makes
        // it reserve its strip again under every maximized window.
        const bool inherited = !kept && !*claim.fixedBy && GetPropW(bar, kVeil) == token && Veiled(bar);
        if ((g_fixedEdge == bar || inherited) && previous == token && !(now & ABS_AUTOHIDE) && Out(bar))
            return AcceptFixed(bar, *claim.fixedBy);
        if ((!kept || !(now & ABS_AUTOHIDE)) && !SetPropW(bar, kUserState, HANDLE(UINT_PTR(desired) + 1))) return false;
        g_fixedEdge = nullptr;
        *claim.fixedBy = fixed ? pid : 0;
        if (!Guarded()) return false;
        if (tray::SetHide(bar, now, true)) return true;
        // A timeout, disappearing HWND or stale monitor is never proof that the bar is fixed.
        // Only accept a responsive, still-visible shell. Cover must then verify the saved veil
        // before the replacement can report ready, and the guard restores it as usual.
        if (i + 1 == kAttempts && Guarded() && State(bar, ABM_GETSTATE, now) && !(now & ABS_AUTOHIDE) &&
            GetPropW(bar, kKeeper) == token && Out(bar))
            return AcceptFixed(bar, *claim.fixedBy);
    }
    return false;
}

bool Overlay(HMONITOR monitor, Edge edge, bool hides) {
    const HWND main = Main();
    if (!main) return true;
    HWND bar = nullptr;
    {
        std::lock_guard hold(g_lock);
        for (const auto& p : g_covered)
            if (p.monitor == monitor) bar = p.bar;
    }
    if (!bar || (!g_fixedEdge && !GetPropW(bar, tray::region::kWorkEdge))) return true;
    Claim claim;
    const HANDLE token = Token(GetCurrentProcessId());
    if (!claim.fixedBy || !Guarded() || Main() != main || GetPropW(main, kKeeper) != token ||
        GetPropW(bar, kVeil) != token)
        return true;
    Position at;
    if (!Locate(bar, at) || at.monitor != monitor) return true;
    if (!hides || g_fixedEdge != main || at.edge != edge) {
        return tray::region::RestoreWorkArea(bar);
    }
    using tray::region::WorkEdge;
    WorkEdge area;
    const auto layout = area.Read(bar);
    if (layout == WorkEdge::Layout::kUnavailable) return true;
    const HANDLE mark = GetPropW(bar, tray::region::kWorkEdge);
    const bool borrowed = layout == WorkEdge::Layout::kFullEdge && area.Matches(bar, mark);
    if (mark && !borrowed) tray::region::ForgetWorkArea(bar);
    if (layout != WorkEdge::Layout::kFullEdge || area.monitor != monitor || area.edge != edge) return true;
    // On wake Explorer can reserve its strip again without replacing the HWND. The marker
    // records who must restore it, not whether it is still free. Respect any other inset.
    const LONG boundary = area.info.rcWork.*area.side;
    if (boundary != area.fixed) {
        if (borrowed && boundary != area.info.rcMonitor.*area.side) tray::region::ForgetWorkArea(bar);
        return true;
    }
    // A display change often arrives in two parts. Recheck an early second reservation
    // after the quiet period. Do not keep trading writes with a shell that fights back.
    constexpr ULONGLONG kRenewQuietMs = 200, kBurstMs = 1000;
    struct Renewal {
        ULONGLONG last;
        bool retried;
    };
    static thread_local std::map<HWND, Renewal> renewals;
    const ULONGLONG now = GetTickCount64();
    std::erase_if(renewals, [now](const auto& item) { return now - item.second.last >= kBurstMs; });
    auto& [lastRenewal, retried] = renewals[bar];
    const bool burst = lastRenewal != 0;
    if (burst && now - lastRenewal < kRenewQuietMs) {
        std::lock_guard hold(g_lock);
        if (!retried && g_host) PostMessageW(g_host, kMsgRoom, WPARAM(kRenewQuietMs - (now - lastRenewal)), 0);
        return true;
    }
    DWORD flags = 0;
    if (!State(main, ABM_GETSTATE, flags) || (flags & ABS_AUTOHIDE) || !Guarded() || GetPropW(main, kKeeper) != token ||
        GetPropW(bar, kVeil) != token || !Veiled(bar) || !IsWindowVisible(bar))
        return true;
    // Save before the write: a crash at any instruction must leave the guard enough to undo it.
    if (!borrowed &&
        (!SetPropW(bar, tray::region::kWorkMonitor, monitor) || !SetPropW(bar, tray::region::kWorkEdge, area.Mark()))) {
        tray::region::ForgetWorkArea(bar);
        return true;
    }
    // Never claim a later change by another application after a refused write. A successful
    // write with no readback still needs the guard, which rechecks the boundary before restoring.
    // Rate-limit even if immediate rejection clears the recovery marker.
    retried = burst;
    lastRenewal = GetTickCount64();
    if (area.Set(bar, area.info.rcMonitor.*area.side) == WorkEdge::Write::kRefused) tray::region::ForgetWorkArea(bar);
    return true;
}

int FixedRoom(HMONITOR monitor, Edge edge) {
    if (!g_fixedEdge || g_fixedEdge != Main()) return 0;
    HWND bar = nullptr;
    {
        std::lock_guard hold(g_lock);
        for (const auto& p : g_covered)
            if (p.monitor == monitor && p.edge == edge) bar = p.bar;
    }
    MONITORINFO info{sizeof(info)};
    RECT r, seen;
    if (!bar || !GetMonitorInfoW(monitor, &info) || !GetWindowRect(bar, &r) ||
        !IntersectRect(&seen, &r, &info.rcMonitor))
        return 0;
    const LONG reserved = edge == Edge::kTop     ? info.rcWork.top - info.rcMonitor.top
                          : edge == Edge::kLeft  ? info.rcWork.left - info.rcMonitor.left
                          : edge == Edge::kRight ? info.rcMonitor.right - info.rcWork.right
                                                 : info.rcMonitor.bottom - info.rcWork.bottom;
    return int(std::max(0L, std::min({reserved, seen.right - seen.left, seen.bottom - seen.top})));
}

bool Transfer(HWND next) {
    DWORD pid = 0;
    wchar_t name[64];
    if (!GetWindowThreadProcessId(next, &pid) || pid == GetCurrentProcessId() ||
        !GetClassNameW(next, name, ARRAYSIZE(name)) || wcscmp(name, kHostClass))
        return false;
    Claim claim;
    if (!claim.fixedBy) return false;
    const HANDLE ours = Token(GetCurrentProcessId());
    HWND bar = Main();
    if (bar && GetPropW(bar, kKeeper) == ours && !SetPropW(bar, kKeeper, Token(pid))) return false;
    if (*claim.fixedBy == GetCurrentProcessId()) *claim.fixedBy = pid;
    TransferVeils(ours, Token(pid));
    return true;
}

bool BringBack(DWORD pill) {
    for (int i = 0; i < kAttempts; ++i) {
        if (i) Sleep(kRetryMs);
        if (tray::Restore(pill)) return true;
    }
    return false;
}

bool UserHides() {
    Claim claim;
    HWND bar = Main();
    if (!bar) return false;
    const auto kept = UINT_PTR(GetPropW(bar, kUserState));
    if (!kept && claim.fixedBy && *claim.fixedBy) return false;
    DWORD now = 0;
    return kept ? (kept - 1) & ABS_AUTOHIDE : State(bar, ABM_GETSTATE, now) && (now & ABS_AUTOHIDE);
}

}  // namespace own::windows_bar
