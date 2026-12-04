// SPDX-License-Identifier: GPL-3.0-only
//
// Wh_Disasm for an add-on whose mod never calls it (no ADDON_DISASM="1" in its
// addon.conf): built in place of disasm.cpp, so the runtime keeps the export and does
// without Zydis. It fails, as disasm.cpp does for bytes it cannot decode; the build
// refuses a mod that imports it (tools/build-addon.sh, check_mod_imports).

#include "internal.h"

extern "C" BOOL PillRt_Disasm(void*, WH_DISASM_RESULT*) {
    return FALSE;
}
