// SPDX-License-Identifier: GPL-3.0-only
#include "picture.h"

namespace own {

namespace {
constexpr DWORD kPixels = 256;  // where they begin; CreateDIBSection wants a multiple of 4
static_assert(sizeof(PictureHead) <= kPixels);

std::wstring Name(DWORD process, int number, int turn) {
    return L"Local\\PillTaskbar.Own." + std::to_wstring(process) + L".Picture." + std::to_wstring(number) + L"." +
           std::to_wstring(turn);
}
}  // namespace

std::unique_ptr<Picture> Picture::Make(int number, int turn, int width, int height) {
    std::unique_ptr<Picture> p(new Picture);
    p->section_ =
        CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, kPixels + DWORD(width) * height * 4,
                           Name(GetCurrentProcessId(), number, turn).c_str());
    p->head_ = static_cast<PictureHead*>(MapViewOfFile(p->section_, FILE_MAP_WRITE, 0, 0, kPixels));
    if (!p->head_) return nullptr;
    p->head_->width = width;
    p->head_->height = height;
    p->canvas_ = std::make_unique<Canvas>(width, height, p->section_, kPixels);
    return p;
}

std::unique_ptr<Picture> Picture::Open(DWORD process, int number, int turn) {
    std::unique_ptr<Picture> p(new Picture);
    p->section_ = OpenFileMappingW(FILE_MAP_WRITE, FALSE, Name(process, number, turn).c_str());
    p->head_ =
        p->section_ ? static_cast<PictureHead*>(MapViewOfFile(p->section_, FILE_MAP_WRITE, 0, 0, kPixels)) : nullptr;
    if (!p->head_) return nullptr;
    p->canvas_ = std::make_unique<Canvas>(p->head_->width, p->head_->height, p->section_, kPixels);
    return p;
}

Picture::~Picture() {
    canvas_.reset();
    if (head_) UnmapViewOfFile(head_);
    if (section_) CloseHandle(section_);
}

}  // namespace own
