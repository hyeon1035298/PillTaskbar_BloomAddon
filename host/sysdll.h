// SPDX-License-Identifier: GPL-3.0-only
//
// System32 DLLs the host calls only now and then (a download, a signature check, an
// event log query, a PDB): loaded at their first use, not with the process, so a host
// that only waits never maps them. Each user keeps a struct of the functions it calls,
// typed from the SDK's own declarations (decltype(&Function)), and fills it through a
// SystemDll. None of them is on the link line (tools/build-addon.sh, build_host), so a
// call that names one of their functions directly does not link.

#pragma once

#include <windows.h>

namespace host {

class SystemDll {
public:
    explicit constexpr SystemDll(const wchar_t* name) : name_(name) {}

    // From System32 only, whatever the process searches by default. False when the
    // DLL is not there.
    bool Load() {
        if (!mod_) mod_ = LoadLibraryExW(name_, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return mod_ != nullptr;
    }
    bool loaded() const { return mod_ != nullptr; }
    // The export's address, as fn is typed. False when the DLL is not loaded or does
    // not have the name.
    template <typename T>
    bool Get(T& fn, const char* proc) const {
        fn = mod_ ? (T)(void*)GetProcAddress(mod_, proc) : nullptr;
        return fn != nullptr;
    }
    // Every pointer Get gave is dead after this. Only for a DLL nothing is still
    // running in; one left loaded costs nothing at exit.
    void Free() {
        if (mod_) FreeLibrary(mod_);
        mod_ = nullptr;
    }

private:
    const wchar_t* name_;
    HMODULE mod_ = nullptr;
};

}  // namespace host
