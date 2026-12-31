// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <functional>

namespace own {

// An OLE target on one of our own windows. It only reports where files are hovering, and
// never asks for file names, reads a stream, takes a drop or changes the drag source.
class FileHover {
public:
    using Visit = std::function<void(const POINT*)>;  // screen pixels; null on leaving or releasing

    FileHover() = default;
    ~FileHover();
    FileHover(const FileHover&) = delete;
    void Watch(HWND window, Visit visit);
    void Stop();

private:
    class Target;
    HWND window_ = nullptr;
    Target* target_ = nullptr;
};

}  // namespace own
