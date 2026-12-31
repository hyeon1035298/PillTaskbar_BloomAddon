// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <utility>

namespace own::pins {

// Taskband is a wake-up only. Membership and order still come from the isolated pin reader.
class WindowsWatch {
public:
    WindowsWatch() = default;
    WindowsWatch(const WindowsWatch&) = delete;
    ~WindowsWatch() { Close(); }

    HANDLE Start(HWND bar, bool live) {
        active_ = true;
        live_ = live;
        shell_ = Identify(bar);
        Subscribe();
        return changed_;
    }

    void Stop() {
        active_ = false;
        shell_ = {};
        Close();
    }

    bool Active() const { return active_; }
    bool Present() const { return shell_.process != 0; }
    HANDLE Signal() const { return changed_; }

    // The bar also broadcasts TaskbarCreated itself to collect icons. Only a new tray or
    // owner means a new shell. Recheck a missing key on the existing clock wake.
    bool Changed(HWND bar, bool reconnect) {
        if (!active_) return false;
        const auto now = Identify(bar);
        const bool replaced = now != shell_;
        const bool written = changed_ && WaitForSingleObject(changed_, 0) == WAIT_OBJECT_0;
        if (!replaced && !written && !(reconnect && live_ && !changed_)) return false;
        shell_ = now;
        Subscribe();
        return replaced || written || changed_;
    }

private:
    struct Shell {
        HWND window;
        DWORD process;
        bool operator==(const Shell&) const = default;
    };
    static Shell Identify(HWND window) {
        DWORD process = 0;
        if (!window || !GetWindowThreadProcessId(window, &process)) return {};
        return {window, process};
    }

    void Close() {
        if (key_) RegCloseKey(std::exchange(key_, nullptr));
        if (changed_) CloseHandle(std::exchange(changed_, nullptr));
    }

    void Subscribe() {
        // Notifications are one-shot. Reopen in case Explorer replaced the key itself.
        Close();
        constexpr auto path = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Taskband";
        HKEY key = nullptr;
        if (!live_ || RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_NOTIFY, &key) != ERROR_SUCCESS) return;
        key_ = key;
        // Manual reset: a commit can see the signal even before the wait loop dispatches it.
        changed_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!changed_ || RegNotifyChangeKeyValue(key_, FALSE, REG_NOTIFY_CHANGE_LAST_SET, changed_, TRUE)) Close();
    }

    Shell shell_{};
    bool active_ = false, live_ = false;
    HKEY key_ = nullptr;
    HANDLE changed_ = nullptr;
};

}  // namespace own::pins
