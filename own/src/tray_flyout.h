// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "access.h"
#include "front.h"
#include "sheet.h"
#include "tooltip.h"

namespace own {
class Canvas;
class Pill;

// What stays the same about a notification icon while its picture, text and place change.
std::wstring TrayIdentity(const TrayIcon& icon);

class TrayFlyout : public access::Toolbar {
public:
    explicit TrayFlyout(Pill& pill);
    ~TrayFlyout() override;
    const wchar_t* Name() const override;
    HWND Window() const override { return sheet_ ? sheet_->Window() : nullptr; }
    POINT Source() const override { return {}; }
    const std::vector<Item>& Items() const override { return items_; }
    int Focused() const override { return focus_ < 0 ? -1 : focus_ - first_; }
    void Invoke(int item) override;
    std::wstring Identity(int item) const override;
    bool Focus(int item) override;

    void Toggle(bool keyboard);
    void SettingsChanged();
    void Refresh();
    // `toBar`: the keyboard goes back to the bar. `hold`: it closes for another program, and the icon a press went to
    // keeps its address for that program's window.
    void Close(bool redraw = true, bool toBar = false, bool hold = false);

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l);
    LRESULT On(UINT message, WPARAM w, LPARAM l);
    void Retire(bool hold = false);
    void Sent(const TrayIcon& icon, bool menu = false);  // a press or a key goes to it, `menu`: for its menu
    bool PressedOutside();
    bool WentOn();
    void Layout();
    void Draw();
    void Turn(int step);
    void Key(WPARAM key);
    void FocusIcon(int icon);  // an index in icons_, on any page
    void WaitForFocus();
    void Describe(int item);
    int Hit(POINT at) const;
    RECT Place(const Item& item) const;

    Pill& pill_;
    std::unique_ptr<Sheet> sheet_;
    Tooltip tip_;
    std::unique_ptr<Canvas> canvas_;
    std::vector<TrayIcon> icons_;
    std::vector<Item> items_;
    RECT bounds_{}, monitor_{};
    int columns_ = 1, capacity_ = 1, first_ = 0, focus_ = -1, over_ = -1, wheel_ = 0;
    std::array<std::wstring, 3> pressed_;  // the item each mouse button went down on, empty for none
    uint64_t sent_ = 0;                    // the registration of the icon the last press or key went to, 0 for none
    DWORD menu_ = 0;                       // the program of that icon if it was asked for the icon's menu, else 0
    std::optional<HWND> beside_;  // its window that came to the front with the menu, null for one that nobody sees
    bool down_ = false, past_ = false;  // at the last look: a mouse button was down, another window was in front
    bool keyboard_ = false, back_ = false;
};

}  // namespace own
