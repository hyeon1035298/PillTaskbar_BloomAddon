// SPDX-License-Identifier: GPL-3.0-only
//
// The stand-in: the pill as a program of its own (own/), which the host shows where the
// injected one cannot run. It loads nothing into explorer and needs no symbols. Only
// with --stand-in.

#pragma once

#include <windows.h>

#include <string>

#include "util.h"

namespace host {

// host-state reason, with phase running, while the stand-in is what the user sees.
constexpr wchar_t kStandInReason[] = L"standIn";
// A stand-in that lasted this long is started again when it ends.
constexpr ULONGLONG kStandInSettledMs = 60000;
// How long its own guard gets to bring it back before the host counts it as gone.
constexpr DWORD kStandInBackMs = 5000;
// While symbols are what is missing: how often the injected one is tried again. The same
// as Bloom's own pause after such an end, which never comes while this host stays.
constexpr ULONGLONG kStandInRetryMs = 30 * 60 * 1000;

// Whether this add-on ships the stand-in. Every add-on's host is built from this source, and
// only the one that brings the program may start or end it.
bool HasStandIn();

// Whether the stand-in takes over from an injected pill that ended with this exit code.
// runtimeLeft: a runtime stayed in explorer, so its pill may still be there.
bool StandsIn(bool asked, int code, bool runtimeLeft);
bool StandInStartsAgain(ULONGLONG lastedMs);
// 0: this end stays as it is until the next host.
ULONGLONG StandInRetryMs(int code);
std::wstring StandInArguments(std::wstring bloomLocal);

bool StartStandIn(const std::wstring& exeDir, const std::wstring& bloomLocal);
// The process of the running one, empty when there is none.
Handle OpenStandIn();
// Gives Windows its taskbar back. Returns at once when none runs or it is another add-on's.
void StopStandIn();

}  // namespace host
