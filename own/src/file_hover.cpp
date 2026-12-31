// SPDX-License-Identifier: GPL-3.0-only
#include "file_hover.h"

#include <ole2.h>

#include <utility>

namespace own {

class FileHover::Target final : public IDropTarget {
public:
    explicit Target(Visit visit) : visit_(std::move(visit)) {}
    void Detach() { visit_ = {}; }

    STDMETHODIMP QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id != IID_IUnknown && id != IID_IDropTarget) return E_NOINTERFACE;
        *out = static_cast<IDropTarget*>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs_); }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG remaining = InterlockedDecrement(&refs_);
        if (!remaining) delete this;
        return remaining;
    }
    STDMETHODIMP DragEnter(IDataObject* data, DWORD keys, POINTL pt, DWORD* effect) override {
        FORMATETC files{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        files_ = data && data->QueryGetData(&files) == S_OK;
        return DragOver(keys, pt, effect);
    }
    STDMETHODIMP DragOver(DWORD, POINTL pt, DWORD* effect) override {
        if (effect) *effect = DROPEFFECT_NONE;
        POINT at{pt.x, pt.y};
        if (files_ && visit_) visit_(&at);
        return S_OK;
    }
    STDMETHODIMP DragLeave() override {
        if (std::exchange(files_, false) && visit_) visit_(nullptr);
        return S_OK;
    }
    STDMETHODIMP Drop(IDataObject*, DWORD, POINTL, DWORD* effect) override {
        if (effect) *effect = DROPEFFECT_NONE;
        return DragLeave();
    }

private:
    LONG refs_ = 1;
    bool files_ = false;
    Visit visit_;
};

FileHover::~FileHover() {
    Stop();
}

void FileHover::Watch(HWND window, Visit visit) {
    if (window == window_) return;
    Stop();
    if (!window || FAILED(OleInitialize(nullptr))) return;
    target_ = new Target(std::move(visit));
    if (SUCCEEDED(RegisterDragDrop(window, target_)))
        window_ = window;
    else
        Stop();
}

void FileHover::Stop() {
    if (!target_) return;
    target_->Detach();
    if (window_) RevokeDragDrop(std::exchange(window_, nullptr));
    std::exchange(target_, nullptr)->Release();
    OleUninitialize();
}

}  // namespace own
