// SPDX-License-Identifier: GPL-3.0-only
// The names and numbers the parts of the own taskbar share.
#pragma once

#include <windows.h>

namespace own {

// The class Windows' DLLs look for in an app that adds a tray icon, reserves a screen edge or sets a progress bar.
inline constexpr wchar_t kTrayClass[] = L"Shell_TrayWnd";
// Windows' taskbar on the monitors besides the first.
inline constexpr wchar_t kSecondTrayClass[] = L"Shell_SecondaryTrayWnd";
// On that window: the one that takes progress, overlay icons and thumbnail buttons.
inline constexpr wchar_t kBandProp[] = L"TaskbandHWND";
// Marks this program's window of the class above, so that it is never taken for Windows' own.
inline constexpr wchar_t kOursProp[] = L"PillTaskbar.Own";

inline constexpr wchar_t kPillClass[] = L"PillTaskbar.Own.Pill";
// Low word: pixels from the monitor edge to the resting pill's inner edge. High word: vertical.
inline constexpr wchar_t kPillDepth[] = L"PillTaskbar.Own.PillDepth";
inline constexpr wchar_t kEdgeClass[] = L"PillTaskbar.Own.Edge";
inline constexpr wchar_t kIslandClass[] = L"PillTaskbar.Own.Island";
inline constexpr wchar_t kPreviewClass[] = L"PillTaskbar.Own.Preview";
inline constexpr wchar_t kTrayFlyoutClass[] = L"PillTaskbar.Own.TrayFlyout";
inline constexpr wchar_t kPageClass[] = L"PillTaskbar.Own.Page";         // of a page; its title is what it is about
inline constexpr wchar_t kHostClass[] = L"PillTaskbar.Own.Host";         // its title is the owner PID, if any
inline constexpr wchar_t kBarReadyProp[] = L"PillTaskbar.Own.BarReady";  // the PID of the bar that took over
inline constexpr wchar_t kGuardClass[] = L"PillTaskbar.Own.Guard";       // its title is the process it watches over
inline constexpr wchar_t kReadyClass[] = L"PillTaskbar.Own.Ready";       // the guard's copy of a pill
inline constexpr wchar_t kPillProgram[] = L"PillBar.exe";
inline constexpr wchar_t kGuardProgram[] = L"PillGuard.exe";
inline constexpr wchar_t kPagesProgram[] = L"PillPages.exe";
inline constexpr DWORD kPageCommandChars = 32768;  // one CreateProcess command line, including the terminator
inline constexpr DWORD kPageCommandBytes = kPageCommandChars * sizeof(wchar_t);
inline constexpr wchar_t kDesktop[] = L"Default";  // the desktop the user works on

enum ExitCode : UINT {
    kStopped = 0,
    kFailed = 1,
    kRefused = 2,
    kHandedOver = 100,  // a newer instance shows the pill already
    kStuck = 101,       // the guard ended an instance that stopped answering
};

// To the host window of the running instance.
inline constexpr UINT kMsgRefresh = WM_APP + 1;     // something about the windows changed
inline constexpr UINT kMsgIcons = WM_APP + 2;       // a tray icon changed
inline constexpr UINT kMsgBadge = WM_APP + 3;       // progress, overlay icon or a tab taken out
inline constexpr UINT kMsgWindowsBar = WM_APP + 4;  // Windows' taskbar came (1) or went (0)
inline constexpr UINT kMsgHandOver = WM_APP + 5;    // from a newer instance: it is ready, hand over and leave
inline constexpr UINT kMsgStop = WM_APP + 6;        // give Windows its taskbar back and leave
inline constexpr UINT kMsgHang = WM_APP + 7;        // drills only: stop answering
inline constexpr UINT kMsgFetched = WM_APP + 8;     // names and pictures of apps are there
inline constexpr UINT kMsgFocus = WM_APP + 9;       // Win+T: the keyboard goes to the pill
inline constexpr UINT kMsgFrame =
    WM_APP + 10;  // to a pill that slides: the next frame; the answer is whether it goes on

// To the guard's window.
inline constexpr UINT kMsgPicture = WM_APP + 30;  // pill number w was drawn anew, in the picture with turn l
inline constexpr UINT kMsgLeaving = WM_APP + 31;  // the pill's process ends in order, with exit code w
inline constexpr UINT kMsgShown = WM_APP + 32;    // a new instance shows its pill: the guard's copy may go

// To a pill's window.
inline constexpr UINT kMsgRoom = WM_APP + 40;    // from Windows, about the strip kept free for it (ABN_...)
inline constexpr UINT kMsgIsland = WM_APP + 41;  // from its island, what became of the pointer:
enum IslandNews : WPARAM { kIslandLeft, kIslandOver, kIslandPressed };

// Read-only queries. lParam is always zero. The add-on host answers the first and last;
// the bar's kHostClass (not a pill or a popup) answers the middle one.
inline constexpr UINT kMsgCurrentBar = WM_APP + 84;  // 0 -> ready bar PID
inline constexpr UINT kMsgUsageChild = WM_APP + 85;  // page PID -> 1 if launched here and alive
inline constexpr UINT kMsgBarBloom = WM_APP + 86;    // current bar PID -> connected Bloom PID

inline constexpr ULONG_PTR kCopyIcons = 0x4F574E31;  // WM_COPYDATA between two instances: the tray icons

inline constexpr DWORD kStuckMs = 4000;        // a thread busy for longer than this counts as stuck
inline constexpr DWORD kForwardMs = 1000;      // how long Windows' taskbar gets to answer what is passed on to it
inline constexpr DWORD kLayoutGraceMs = 6000;  // a dock can publish the new monitor handles several seconds apart

}  // namespace own
