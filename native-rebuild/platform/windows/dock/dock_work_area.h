#pragma once

#include "core/dock/dock_model.h"
#include <windows.h>

namespace lume::platform::windows {
// One reservation per projected Dock. Explorer owns the monitor work area.
class DockWorkArea final {
public:
    static constexpr UINT Callback = WM_APP + 0x7c8;
    static constexpr UINT_PTR RefreshTimer = 0x7c9;
    DockWorkArea() = default;
    DockWorkArea(const DockWorkArea&) = delete;
    DockWorkArea& operator=(const DockWorkArea&) = delete;
    ~DockWorkArea() { Release(); }
    void Release();
    void Prepare(HWND window, HMONITOR monitor, dock::Edge edge, bool enabled);
    void Reserve(MONITORINFO& info, LONG depth);
    bool Updating() const { return updating_; }
    static UINT ExplorerRestarted();
private:
    HWND window_ = nullptr;
    HMONITOR monitor_ = nullptr;
    UINT edge_ = 0;
    RECT reserved_{};
    bool updating_ = false;
};
}  // namespace lume::platform::windows
