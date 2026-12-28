// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>
#include <winrt/base.h>

namespace bloom {

// A class still holds its window procedure even after the last window
// closes. Only unregistering our own atom releases the DLL reference.
class WindowClass {
    ATOM atom_ = 0;
    HINSTANCE module_ = nullptr;

public:
    WindowClass() = default;
    WindowClass(const WindowClass&) = delete;
    WindowClass& operator=(const WindowClass&) = delete;

    bool Register(const WNDCLASSEXW& wc) {
        if (atom_) return true;
        atom_ = RegisterClassExW(&wc);
        if (!atom_) return false;
        module_ = wc.hInstance;
        ++winrt::get_module_lock();
        return true;
    }

    bool Owns(HWND window) const {
        return atom_ && window && GetClassLongPtrW(window, GCW_ATOM) == atom_ &&
               HINSTANCE(GetClassLongPtrW(window, GCLP_HMODULE)) == module_;
    }

    bool Stop() {
        if (!atom_) return true;
        if (!UnregisterClassW(MAKEINTATOM(atom_), module_) && GetLastError() != ERROR_CLASS_DOES_NOT_EXIST)
            return false;
        atom_ = 0;
        --winrt::get_module_lock();
        return true;
    }
};

}  // namespace bloom
