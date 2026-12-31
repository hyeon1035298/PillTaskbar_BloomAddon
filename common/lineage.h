// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <memory>
#include <new>
#include <string>

namespace own::lineage {

// The unnamed event is never signalled. Windows preserves its handle number across inheritance;
// knowing that number does not create another reference to the same kernel object.
inline constexpr wchar_t kHint[] = L" --bar-event=";

// Pass only the supplied handle and leave it non-inheritable between launches.
inline HANDLE Inherit(HANDLE handle,
                      const std::wstring& path,
                      const std::wstring& arguments,
                      PCWSTR dir = nullptr,
                      DWORD* createError = nullptr) {
    if (!handle) return nullptr;
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    if (!bytes) return nullptr;
    std::unique_ptr<BYTE[]> storage(new (std::nothrow) BYTE[bytes]);
    if (!storage) return nullptr;
    auto line = L"\"" + path + L"\" " + arguments;
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.get());
    if (!InitializeProcThreadAttributeList(start.lpAttributeList, 1, 0, &bytes)) return nullptr;
    PROCESS_INFORMATION child{};
    if (UpdateProcThreadAttribute(start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &handle, sizeof(handle),
                                  nullptr, nullptr) &&
        SetHandleInformation(handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) {
        const BOOL started =
            CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, TRUE,
                           EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, dir, &start.StartupInfo, &child);
        if (createError) *createError = started ? ERROR_SUCCESS : GetLastError();
        if (started) CloseHandle(child.hThread);
        SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0);
    }
    DeleteProcThreadAttributeList(start.lpAttributeList);
    return child.hProcess;
}

// Only bars and guards inherit the host's proof. A guard forwards the original arguments,
// whereas the bar rebuilds them.
inline HANDLE Start(HANDLE event, const std::wstring& path, const std::wstring& arguments, PCWSTR dir = nullptr) {
    const auto hint = kHint + std::to_wstring(UINT_PTR(event));
    return Inherit(event, path, arguments.ends_with(hint) ? arguments : arguments + hint, dir);
}

}  // namespace own::lineage
