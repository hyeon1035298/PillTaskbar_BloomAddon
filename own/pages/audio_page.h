// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../src/calls.h"

namespace pages {

// The strip owns the opening press while the worker fetches the first snapshot. Do not
// show a late answer after light dismiss, monitor removal or a hand-off to another page.
class AudioPage {
public:
    bool Start(const std::wstring& page, const std::wstring& what, HWND bar, HWND strip) {
        if (page != L"song" && page != L"call") return false;
        if (!core::g_thread.Queue()) return false;
        if (page == L"call") {
            if (!settings::g.calls.discord || !ticket_.Read(what)) return false;
            call::g_barStart = ticket_.start;
            call::g_barMic = [bar, strip, key = ticket_.key](bool off) {
                PostMessageW(bar, own::calls::kMic, WPARAM(strip), LPARAM(key | uint64_t(off)));
            };
            call::Start();
        } else {
            if (!settings::g.media.enabled) return false;
            media::g_windowOnly = true;
            media::Start();
        }
        constexpr ULONGLONG kAnswerMs = 4000;
        until_ = GetTickCount64() + kAnswerMs;
        return true;
    }

    bool Wait(HWND strip, const winrt::Windows::UI::Xaml::FrameworkElement& anchor, bool& closing) {
        if (!until_) return false;
        // Activation can briefly leave the desktop without a foreground window.
        if (HWND front = GetForegroundWindow(); front && !folders::OnThisThread(front)) closing = true;
        if (ticket_.key && call::g_shown.call &&
            (call::g_shown.call->start != ticket_.use || (shown_ && call::g_shown.call->program != program_)))
            closing = true;
        if (shown_) return false;
        if (!closing && GetTickCount64() < until_) {
            if (ticket_.key ? !call::g_shown.call : !media::g_now.visible) return true;
            shown_ = true;
            if (ticket_.key) {
                program_ = call::g_shown.call->program;
                core::Guard(L"Call window", [&] { call::ToggleAt(strip, anchor); });
            } else {
                core::Guard(L"Song window", [&] { song_window::Toggle(strip, anchor); });
            }
            if (folders::g_popup && folders::g_popup->flyout) return false;
        }
        until_ = 0;
        own::popups::Publish(strip, nullptr);
        return false;
    }

private:
    own::calls::Ticket ticket_;
    std::wstring program_;
    ULONGLONG until_ = 0;
    bool shown_ = false;
};

}  // namespace pages
