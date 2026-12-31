// SPDX-License-Identifier: GPL-3.0-only
#include "tooltip.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "pill.h"
#include "words.h"

namespace own {
namespace {

// Same type and padding as bloom::SetTip.
constexpr float kSize = 12.5f;
constexpr int kPadX = 10, kTop = 5, kBottom = 6, kGap = 6, kMaxWidth = 420, kLine = 19;
constexpr size_t kMaxText = 4096;  // Bound measurement of an external title or usage file on the shell thread.

LRESULT CALLBACK TipProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, message, w, l);
}

uint32_t SystemInk(int index) {
    const COLORREF c = GetSysColor(index);
    return 0xFF000000u | GetRValue(c) << 16 | GetGValue(c) << 8 | GetBValue(c);
}

// Keep hard line breaks in a usage report. Long unbroken titles may wrap between characters, not within a surrogate.
std::wstring_view NextLine(std::wstring_view& rest, float size, int width, bool last) {
    const auto end = rest.find_first_of(L"\r\n");
    auto row = rest.substr(0, end);
    if (last || TextWidth(row, size, FW_NORMAL) <= width) {
        rest.remove_prefix(row.size());
        if (rest.starts_with(L'\r')) rest.remove_prefix(1);
        if (rest.starts_with(L'\n')) rest.remove_prefix(1);
        return row;
    }
    size_t fit = 0, high = row.size();
    while (fit < high) {
        const auto n = (fit + high + 1) / 2;
        if (TextWidth(row.substr(0, n), size, FW_NORMAL) <= width)
            fit = n;
        else
            high = n - 1;
    }
    if (fit && IS_HIGH_SURROGATE(row[fit - 1])) --fit;
    const auto space = row.rfind(L' ', fit);
    if (space != row.npos && space > 0) fit = space + 1;
    if (!fit) fit = std::min<size_t>(row.size(), IS_HIGH_SURROGATE(row.front()) ? 2 : 1);
    rest.remove_prefix(fit);
    return row.substr(0, fit);
}

}  // namespace

void Tooltip::Hide() {
    if (tracking_) {
        TRACKMOUSEEVENT cancel{sizeof(cancel), TME_HOVER | TME_CANCEL, std::exchange(tracking_, nullptr), 0};
        TrackMouseEvent(&cancel);
    }
    if (timer_) KillTimer(std::exchange(timer_, nullptr), kTimer);
    sheet_.reset();
    text_.clear();
}

void Tooltip::Watch(HWND window) {
    Hide();
    TRACKMOUSEEVENT track{sizeof(track), TME_HOVER, window, HOVER_DEFAULT};
    if (TrackMouseEvent(&track)) tracking_ = window;
}

bool Tooltip::Hover(WPARAM keys) {
    return std::exchange(tracking_, nullptr) && !(keys & kButtons);
}

void Tooltip::Wait(HWND window, UINT ms) {
    Hide();
    due_ = GetTickCount64() + ms;
    if (SetTimer(window, kTimer, ms, nullptr)) timer_ = window;
}

bool Tooltip::Due() {
    // KillTimer does not withdraw a message already posted for the previous selection.
    if (!timer_ || GetTickCount64() < due_) return false;
    KillTimer(std::exchange(timer_, nullptr), kTimer);
    return true;
}

void Tooltip::Restyle(const Options& options, const bloom::Look& look) {
    if (!sheet_) return;
    sheet_->SetGlass(look, options.glass, options.blur);
    text_.clear();
}

void Tooltip::Show(const Pill& pill, RECT surface, RECT cell, const std::wstring& text) {
    Show(pill.Monitor(), pill.Dpi(), pill.At(), pill.options_, pill.look_, surface, cell, text);
}

void Tooltip::Show(HMONITOR monitor,
                   UINT dpi,
                   Edge edge,
                   const Options& options,
                   const bloom::Look& look,
                   RECT surface,
                   RECT cell,
                   const std::wstring& text) {
    if (text.empty()) return Hide();
    auto label = std::wstring_view(text).substr(0, kMaxText);
    if (IS_HIGH_SURROGATE(label.back())) label.remove_suffix(1);
    if (sheet_ && text_ == label) return;
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return Hide();
    const auto px = [&](int dips) { return MulDiv(dips, dpi, 96); };
    const auto scale = [&](float dips) { return dips * dpi / 96; };
    RECT room = info.rcMonitor;
    // Stay outside the entire grid, not just the hovered row, so no neighbouring icon is covered.
    switch (edge) {
        case Edge::kTop:
            room.top = surface.bottom + px(kGap);
            break;
        case Edge::kBottom:
            room.bottom = surface.top - px(kGap);
            break;
        case Edge::kLeft:
            room.left = surface.right + px(kGap);
            break;
        case Edge::kRight:
            room.right = surface.left - px(kGap);
            break;
    }
    const int pad = px(kPadX), line = px(kLine);
    const int width = std::min(px(kMaxWidth), int(room.right - room.left) - 2 * pad);
    const int count = (room.bottom - room.top - px(kTop + kBottom)) / line;
    if (width <= 0 || count <= 0) return Hide();
    const float size = scale(kSize);
    std::vector<std::wstring_view> lines;
    int wide = 0;
    std::wstring_view rest = label;
    while (!rest.empty() && int(lines.size()) < count) {
        const auto row = NextLine(rest, size, width, int(lines.size()) + 1 == count);
        lines.push_back(row);
        wide = std::max(wide, std::min(width, int(std::ceil(TextWidth(row, size, FW_NORMAL)))));
    }
    if (!wide) return Hide();
    const int w = wide + 2 * pad, h = int(lines.size()) * line + px(kTop + kBottom);
    const LONG x = std::clamp((cell.left + cell.right - w) / 2, room.left, room.right - w);
    const LONG y = std::clamp((cell.top + cell.bottom - h) / 2, room.top, room.bottom - h);
    HIGHCONTRASTW contrast{sizeof(contrast)};
    const bool high = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                      (contrast.dwFlags & HCF_HIGHCONTRASTON);
    const auto ink = high ? SystemInk(COLOR_INFOTEXT) : look.text;
    const float radius = std::min({scale(bloom::Corner(look, look.size.iconButton)), w / 2.f, h / 2.f});
    const Box box{0, 0, float(w), float(h)};
    Canvas c(w, h);
    c.Clear();
    if (!sheet_) {
        sheet_ =
            std::make_unique<Sheet>(L"PillTaskbar.Own.Tooltip", TipProc, nullptr, look, options.glass, options.blur);
        const HWND window = sheet_->Window();
        // HTTRANSPARENT alone only passes input to other windows on our UI thread.
        if (!window ||
            !SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) | WS_EX_TRANSPARENT))
            return Hide();
    }
    c.Fill(box, radius, high ? bloom::Flat(SystemInk(COLOR_INFOBK)) : sheet_->HasGlass() ? look.panel : look.solid);
    c.Ring(box, radius, scale(1), high ? ink : look.tipLine);
    float middle = px(kTop) + line / 2.f;
    for (const auto row : lines) {
        if (!row.empty()) Words(c, row, float(pad), float(wide), middle, size, FW_NORMAL, ink);
        middle += line;
    }
    if (!sheet_->Paint(c.Dc(), {x, y, x + w, y + h}, info.rcMonitor, radius)) return Hide();
    text_ = label;
    sheet_->Seen(true);
}

}  // namespace own
