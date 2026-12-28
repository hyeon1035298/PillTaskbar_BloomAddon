// SPDX-License-Identifier: GPL-3.0-only
// The pill of one monitor: where things stand on it, how it is drawn, and what a press does. What it shows comes from
// Bar.
#pragma once

#include <windows.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "canvas.h"
#include "fetch.h"
#include "front.h"
#include "island.h"
#include "options.h"
#include "picture.h"
#include "room.h"
#include "sheet.h"
#include "system.h"
#include "usage.h"
#include "windows_list.h"

namespace own {

// One app on the bar with its windows.
struct Button {
    App app;
    std::vector<AppWindow> windows;
    std::vector<Badge> badges;  // one for each window
    HICON icon = nullptr;       // of a window, where the app has no picture
};

struct Shown {
    std::vector<Button> buttons;
    std::vector<usage::Meter> meters;
    std::map<std::wstring, App> marks;  // the meters' marks, by their file
    std::vector<system_signs::Sign> signs;
    std::vector<TrayIcon> tray;
    std::wstring clock, date;  // the full date, for the clock's name
    std::wstring day;          // the short one, under the time
};

enum class Part { kStart, kApp, kUsage, kSign, kTray, kClock };

struct Item {
    Part part;
    int index;  // in the list of Shown it comes from
    Box box;    // in pixels, from the pill's corner
    std::wstring name;
};

class Pill {
public:
    Pill(int number, HMONITOR monitor, Edge edge, const Options& options);
    ~Pill();
    Pill(const Pill&) = delete;

    HMONITOR Monitor() const { return monitor_; }
    Edge At() const { return edge_; }
    HWND Window() const { return sheet_->Window(); }
    const std::vector<Item>& Items() const { return items_; }
    int Focused() const { return focused_; }

    void Show(const Shown& shown);  // draws anew what changed
    void Follow();                  // the monitor changed
    void Stand(bool there);         // out of the way of a full-screen window, or back
    void Reveal(bool out);          // where the pill hides at its edge
    void KeepRoom();                // from now on Windows keeps windows off its strip
    void ExplorerIsNew();           // it knows of no strip kept free
    void Tell();                    // a new guard has no copy yet
    void Invoke(int item);
    void TakeKeyboard();

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l);
    static LRESULT CALLBACK StripProc(HWND window, UINT message, WPARAM w, LPARAM l);
    bool Slide();        // one step; false once the pill is at rest
    POINT Away() const;  // how far the pill is from its place now
    LRESULT On(UINT message, WPARAM w, LPARAM l);
    void Layout();
    void Draw();
    void DrawMark(int side);
    void DrawApp(Canvas& c, const Item& item, bool over);
    void DrawMeter(Canvas& c, const Item& item);
    float MeterLength(const usage::Meter& meter) const;
    void Place();
    void Strips();
    void Seen(bool shown);
    void Press(UINT message, POINT at);
    void Preview(int number);
    void PointerAtEdge();
    void ComeOut();
    int ItemAt(POINT at) const;
    RECT OnScreen(const Item& item) const;
    void Drop() {
        for (HWND strip : strips_) DestroyWindow(strip);
        strips_.clear();
    }
    float Radius() const;
    bool Side() const { return edge_ == Edge::kLeft || edge_ == Edge::kRight; }
    float Scale(float dips) const { return dips * dpi_ / 96; }

    int number_;
    HMONITOR monitor_;
    Edge edge_;
    Options options_;
    bloom::Look look_;
    bloom::Tones tones_;
    std::unique_ptr<Sheet> sheet_;
    std::unique_ptr<Picture> picture_;
    int turn_ = 0;
    std::unique_ptr<Room> room_;  // once KeepRoom was called
    std::unique_ptr<Island> island_;
    std::vector<HWND> strips_;  // the first is where a hidden pill waits for the pointer
    UINT dpi_ = 96;
    RECT place_{};
    Shown shown_;
    std::vector<Item> items_;
    std::vector<uint32_t> mark_;  // on the Start button, premultiplied
    int focused_ = -1, over_ = -1;
    bool there_ = true, tracking_ = false;
    bool out_ = true;   // whether it is to be seen, where it hides
    float hidden_ = 0;  // how much of the way to its edge it has gone, 0 to 1
    float from_ = 0;    // and where the slide that runs now began
    bool sliding_ = false;
    ULONGLONG began_ = 0;  // GetTickCount64 of that
};

}  // namespace own
