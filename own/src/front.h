// SPDX-License-Identifier: GPL-3.0-only
// The window apps find when they look for the taskbar. Windows' DLLs inside an app send it tray icons (WM_COPYDATA from
// Shell_NotifyIcon), reserved screen edges (from SHAppBarMessage) and progress, overlay icons and thumbnail buttons
// (from ITaskbarList). It reads what the pill shows and passes everything on to Windows' own taskbar, whose answer the
// app gets, so that taskbar is complete at any moment and takes over by itself when this window is gone: FindWindow
// then finds it again.
//
// The window has a thread of its own, so that no app waits for the pill's drawing.
#pragma once

#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace own {

enum class Widget { kOther, kBrightness, kCoffee, kMemory };

struct TrayIcon {
    HWND owner = nullptr;
    UINT id = 0;
    GUID guid{};        // of an icon that is told apart by it, else zeros
    UINT callback = 0;  // the message its owner gets for clicks
    UINT version = 0;   // NIM_SETVERSION's
    // The notification thread can replace a picture while a bar or open grid still paints the previous one.
    std::shared_ptr<std::remove_pointer_t<HICON>> icon;
    std::wstring tip;
    bool hidden = false;
    RECT place{};  // where the pill shows it, on the screen
    Widget widget = Widget::kOther;
    bool learned = false, hasVersion = false;  // a MODIFY may beat the hand-over from the previous instance
    UINT fields = 0;
    uint64_t registration = 0;  // local to the bar; even DELETE/ADD with the same GUID starts a new press target
};

// A button an app has under its window's preview.
struct ThumbButton {
    UINT id = 0, flags = 0;  // THUMBBUTTONFLAGS
    std::shared_ptr<std::remove_pointer_t<HICON>> icon;
    std::wstring tip;
    std::optional<UINT> bitmap;  // index in the window's current image list, even if not yet supplied
    uint64_t registration = 0;
    bool operator==(const ThumbButton&) const = default;
};

struct Thumbnail {
    std::wstring tip;
    RECT clip{};  // in the source window's client area; empty means the whole window
};

struct Badge {
    // A copy of its own. The front can replace it while a pill still paints the one before.
    std::shared_ptr<std::remove_pointer_t<HICON>> overlay;
    std::wstring overlayText;
    uint64_t overlayTurn = 0;  // grows with every icon that comes, from whichever window
    UINT progressState = 0;    // TBPFLAG, one of them
    int progress = 0;          // 0 to 100
    bool measured = false;     // whether the app gave that number for what runs now
    std::vector<ThumbButton> buttons;
    bool noTab = false;  // taken out with ITaskbarList::DeleteTab
    DWORD process = 0;   // reject a recycled handle even if its shell notification was missed
    Thumbnail thumbnail;
};

namespace front {

// Only a ready front returns a thread handle. Watch it alongside the owner; Stop takes the handle back.
HANDLE Start(HWND host, HANDLE owner);
void Stop(HANDLE thread);

// Asks the apps to add their icons again, as a new explorer does.
void AskForIcons();
void Adopt(const COPYDATASTRUCT& icons);  // from the instance before
void SendIcons(HWND to);

// Snapshots keep their own pictures alive across updates on the front thread.
std::vector<TrayIcon> Icons();
std::map<HWND, Badge> Badges();
void Forget(HWND window);  // it is gone
void Hide(HWND window);    // so is its button, and the progress and the overlay icon with it

bool SetPlace(const TrayIcon& icon, RECT place);
// A mouse message on an icon, as its owner's version expects it.
void Click(const TrayIcon& icon, UINT message, POINT at);
bool Wheel(const TrayIcon& icon, int delta, POINT at);
void KeySelect(const TrayIcon& icon, POINT at);
// A press on a button under the preview of `window`.
bool Press(HWND window, const ThumbButton& button);

}  // namespace front
}  // namespace own
