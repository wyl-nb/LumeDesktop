#pragma once
#include "core/organizer/desktop_organization.h"
#include <windows.h>
#include <functional>
#include <memory>
namespace lume::platform::windows {
// Startup and manual scans classify new entries. Change notifications only reconcile existing ones.
class DesktopOrganizerSource final {
public:
    using Receive=std::function<bool(const organizer::DesktopSnapshot&)>;
    DesktopOrganizerSource(HINSTANCE,Receive,std::vector<std::wstring> roots={});
    ~DesktopOrganizerSource();
    bool Start();
    void RefreshLayout();
    bool SetShortcut(unsigned code);
    bool ManualScan() const;
    bool LayoutOnly() const;
    void CancelScan();
    void Stop();
    bool CanRecycle(const std::vector<std::string>& paths) const;
    // Returns only desktop entries removed by the shell, including partial completion.
    std::vector<std::string> Recycle(HWND owner,const std::vector<std::string>& paths) const;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};
}
