// SPDX-License-Identifier: GPL-3.0-only
//
// The static C++ runtime's terminate handler names the type of an uncaught exception
// through __cxa_demangle, and that one call links the whole Itanium demangler (some
// 130 KB). Nothing here demangles a name, so this definition takes its place: it
// reports "not a valid mangled name" (-2), and the handler prints the mangled name
// as it is. Throwing, catching and unwinding do not go through it.

#include <cstddef>

extern "C" char* __cxa_demangle(const char*, char*, size_t*, int* status) {
    if (status) *status = -2;
    return nullptr;
}
