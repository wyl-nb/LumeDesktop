#pragma once
#include <windows.h>
#include <array>

namespace lume::platform::windows {
// A pinned Dock owns an AppBar strip. Desktop-only mode keeps the normal application ceiling.
class DockDesktopLayer final {
public:
    static constexpr UINT Message = WM_APP + 0x7c2;
    static constexpr UINT_PTR FallbackTimer = 0x7c2;
    DockDesktopLayer() = default;
    DockDesktopLayer(const DockDesktopLayer&) = delete;
    DockDesktopLayer& operator=(const DockDesktopLayer&) = delete;
    ~DockDesktopLayer() { Stop(); }
    void Start(HWND icons, HWND bar);
    void Stop();
    void Place();
    void SetPinned(bool pinned);
    void SetAutoHide(bool enabled) { autoHide_ = enabled; }
    bool Summon(bool allowFullscreen = true);
    void Restore();
    void Consumed() { pending_ = false; }
    bool Summoned() const { return summoned_; }
    bool Raised() const { return summoned_ || (pinned_ && !yielding_); }
    bool FullscreenBypass() const { return pinned_ || (summoned_ && summonFullscreenBypass_); }
    bool Covered() const { return covered_; }
private:
    void Request();
    static void CALLBACK Event(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    HWND icons_ = nullptr, bar_ = nullptr;
    std::array<HWINEVENTHOOK, 5> hooks_{};
    bool pinned_ = false, yielding_ = false, autoHide_ = false;
    bool pending_ = false, covered_ = false, fallback_ = false, summoned_ = false, summonFullscreenBypass_ = false;
};
}  // namespace lume::platform::windows
