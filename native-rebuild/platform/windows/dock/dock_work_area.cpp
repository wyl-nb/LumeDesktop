#include "platform/windows/dock/dock_work_area.h"
#include <shellapi.h>
#include <algorithm>

namespace lume::platform::windows {
namespace {
UINT ShellEdge(dock::Edge edge) {
    switch (edge) {
    case dock::Edge::Left: return ABE_LEFT;
    case dock::Edge::Top: return ABE_TOP;
    case dock::Edge::Right: return ABE_RIGHT;
    default: return ABE_BOTTOM;
    }
}
void SetDepth(RECT& rect, UINT edge, LONG depth) {
    switch (edge) {
    case ABE_LEFT: rect.right = rect.left + depth; break;
    case ABE_TOP: rect.bottom = rect.top + depth; break;
    case ABE_RIGHT: rect.left = rect.right - depth; break;
    default: rect.top = rect.bottom - depth; break;
    }
}
bool IncludesReservation(const RECT& work, UINT edge, const RECT& bar) {
    switch (edge) {
    case ABE_LEFT: return work.left >= bar.right;
    case ABE_TOP: return work.top >= bar.bottom;
    case ABE_RIGHT: return work.right <= bar.left;
    default: return work.bottom <= bar.top;
    }
}
}  // namespace

UINT DockWorkArea::ExplorerRestarted() {
    static const UINT message = RegisterWindowMessageW(L"TaskbarCreated");
    return message;
}

void DockWorkArea::Release() {
    if (!window_) return;
    updating_ = true;
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    data.hWnd = window_;
    KillTimer(window_, RefreshTimer);
    SHAppBarMessage(ABM_REMOVE, &data);
    window_ = nullptr;
    monitor_ = nullptr;
    reserved_ = {};
    updating_ = false;
}

void DockWorkArea::Prepare(HWND window, HMONITOR monitor, dock::Edge edge, bool enabled) {
    const UINT side = ShellEdge(edge);
    if (window_ && (!enabled || window_ != window || monitor_ != monitor || side != edge_)) Release();
    if (!enabled || window_) return;
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uCallbackMessage = Callback;
    updating_ = true;
    if (SHAppBarMessage(ABM_NEW, &data)) {
        window_ = window;
        monitor_ = monitor;
        edge_ = side;
    }
    updating_ = false;
}

void DockWorkArea::Reserve(MONITORINFO& info, LONG depth) {
    if (!window_ || updating_) return;
    const RECT& bounds = info.rcMonitor;
    const bool vertical = edge_ == ABE_LEFT || edge_ == ABE_RIGHT;
    depth = std::clamp(depth, 1L, std::max(1L, (vertical ? bounds.right - bounds.left : bounds.bottom - bounds.top) / 2));
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    data.hWnd = window_;
    data.uEdge = edge_;
    data.rc = bounds;
    SetDepth(data.rc, edge_, depth);
    updating_ = true;
    // Ask from the full monitor each time. rcWork already includes our own
    // reservation, and using it as the starting edge would inset us twice.
    if (SHAppBarMessage(ABM_QUERYPOS, &data)) {
        SetDepth(data.rc, edge_, depth);
        if (!EqualRect(&reserved_, &data.rc) || !IncludesReservation(info.rcWork, edge_, reserved_)) {
            if (SHAppBarMessage(ABM_SETPOS, &data)) reserved_ = data.rc;
        }
    }
    updating_ = false;
    if (IsRectEmpty(&reserved_)) return;
    // Draw against the outside of the negotiated strip, inside other bars.
    switch (edge_) {
    case ABE_LEFT: info.rcWork.left = reserved_.left; break;
    case ABE_TOP: info.rcWork.top = reserved_.top; break;
    case ABE_RIGHT: info.rcWork.right = reserved_.right; break;
    default: info.rcWork.bottom = reserved_.bottom; break;
    }
}
}  // namespace lume::platform::windows
