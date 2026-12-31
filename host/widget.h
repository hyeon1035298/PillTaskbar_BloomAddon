// SPDX-License-Identifier: GPL-3.0-only
//
// The add-on as a program of its own: BloomWidget.exe beside the host, with its icon in
// the notification area. Only with --widget. Nothing goes into explorer and no symbols are
// needed, and nothing takes its place when it cannot run. The host starts it, waits until
// it says it is ready, and asks it to close. It never ends it by force: the program may be
// in the middle of its work, and it leaves by itself once its host is gone.

#pragma once

#include <windows.h>

#include <optional>
#include <string>

#include "addon_protocol.h"
#include "inject.h"
#include "state.h"
#include "util.h"

namespace host {

constexpr wchar_t kWidgetProgram[] = L"BloomWidget.exe";
// Its hidden top-level window, which takes WM_CLOSE, and the property that window has
// while the program's engine and icon are up.
constexpr wchar_t kWidgetClass[] = L"Bloom.Addon.Widget." ADDON_ID;
constexpr wchar_t kWidgetReadyProp[] = L"Bloom.Widget.Ready";
// host-state reason, with phase running, while it is ready.
constexpr wchar_t kWidgetReason[] = L"widget";

// How long it gets to become ready, and how often it is asked meanwhile.
constexpr DWORD kWidgetStartMs = 60000;
constexpr DWORD kWidgetPollMs = 100;
// One that was ready for this long starts with a clean count when it ends.
constexpr ULONGLONG kWidgetSettledMs = 60000;
// How long one that an earlier host left behind gets to go.
constexpr DWORD kOldWidgetMs = 10000;

struct WidgetProcess {
    Handle process;  // held while it is watched, so its id cannot go to another process
    DWORD pid = 0;
};

bool HasWidget(const std::wstring& exeDir);
// owner: the process it leaves with.
std::wstring WidgetArguments(std::wstring dataDir, DWORD owner);
// The host exit code for a CreateProcess error.
int WidgetStartCode(DWORD error);
// The pause before it is started again after `failures` failed runs in a row before this
// one; nothing once it is given up on.
std::optional<DWORD> WidgetRetryMs(size_t failures);
// Whether image is this add-on's program: beside this host or in one of the run copies,
// which all lie in the data folder.
bool IsWidgetImage(const std::wstring& image, const std::wstring& dataDir, const std::wstring& exeDir);
// Whether the running host (hostPid, the owner of the host window) shows the widget and so
// can take a --serve --widget over. An older host answers yes to a command line it cannot
// read, so it has to be known before it is asked.
bool ServesWidget(const HostState& state, DWORD hostPid);

bool StartWidget(const std::wstring& exeDir, const std::wstring& dataDir, WidgetProcess& out, DWORD& error);
bool WidgetReady(DWORD pid);
// Asks it to close and waits for its process to end, until deadline (GetTickCount64).
bool CloseWidget(const WidgetProcess& widget, ULONGLONG deadline, const WaitFn& wait);
// Closes every one of this add-on's that still runs. Only for a process that holds the
// host mutex or found no host: any that runs then has lost its own. False when one stays.
bool CloseLeftWidgets(const std::wstring& dataDir, const std::wstring& exeDir, ULONGLONG deadline, const WaitFn& wait);

}  // namespace host
