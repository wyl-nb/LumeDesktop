#pragma once

#include <windows.h>
#include "../lume_window_ids.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

namespace lume_glass {

class WakeSignal {
  std::atomic<bool> sceneDirty_{true};
  std::atomic<bool> frameDirty_{false};
  HANDLE event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
public:
  WakeSignal() { if (!event_) throw std::runtime_error("Cannot create glass wake event"); }
  ~WakeSignal() { CloseHandle(event_); }
  WakeSignal(const WakeSignal&) = delete;
  WakeSignal& operator=(const WakeSignal&) = delete;
  HANDLE Handle() const { return event_; }
  void Notify() const { SetEvent(event_); }
  void SceneChanged() { sceneDirty_ = true; Notify(); }
  bool TakeSceneChange() { return sceneDirty_.exchange(false); }
  void FrameReady() { if (!frameDirty_.exchange(true)) Notify(); }
  bool TakeFrame() { return frameDirty_.exchange(false); }
  bool OnlyFrameChanged() const { return frameDirty_.load() && !sceneDirty_.load(); }
};

// A layer owns its subscription. A capture callback owns only this fanout, so
// callbacks cannot retain a scene or touch a destroyed capture/window object.
class FrameNotifications {
public:
  struct Subscription { std::shared_ptr<WakeSignal> signal; };
private:
  std::mutex mutex_;
  std::vector<std::weak_ptr<Subscription>> subscribers_;
public:
  std::shared_ptr<Subscription> Subscribe(const std::shared_ptr<WakeSignal>& signal) {
    auto subscription = std::make_shared<Subscription>();
    subscription->signal = signal;
    std::lock_guard<std::mutex> lock(mutex_);
    subscribers_.erase(std::remove_if(subscribers_.begin(), subscribers_.end(),
        [](const auto& subscriber) { return subscriber.expired(); }), subscribers_.end());
    subscribers_.push_back(subscription);
    return subscription;
  }
  void Notify() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = subscribers_.begin(); it != subscribers_.end();) {
      if (auto subscription = it->lock()) { subscription->signal->FrameReady(); ++it; }
      else it = subscribers_.erase(it);
    }
  }
};

class WindowEvents {
  inline static thread_local WindowEvents* current_ = nullptr;
  HWINEVENTHOOK hook_ = nullptr;
  HWND owner_;
  RECT samplingArea_{};
  // The Dock, its icon window and external lyrics can all move between two
  // frames. Remember each one's last position to catch crossings in either
  // direction, even when their events are interleaved. A miss forces a scan.
  struct Motion { HWND window{}; RECT bounds{}; };
  std::array<Motion, 8> recent_{};
  size_t next_ = 0;
  bool OutsideLens(HWND window) {
    RECT bounds{}, overlap{};
    if (!window || IsRectEmpty(&samplingArea_) || !GetWindowRect(window, &bounds)) return false;
    InflateRect(&bounds, 34, 34);
    for (auto& motion : recent_) {
      if (motion.window != window) continue;
      const bool outside = !IntersectRect(&overlap, &bounds, &samplingArea_) &&
          !IntersectRect(&overlap, &motion.bounds, &samplingArea_);
      motion.bounds = bounds;
      return outside;
    }
    recent_[next_] = {window, bounds};
    next_ = (next_ + 1) % recent_.size();
    return false;
  }
  static bool IsDesktopIconWindow(HWND window) {
    for (HWND current = window; current; current = GetParent(current)) {
      wchar_t name[64]{};
      GetClassNameW(current, name, ARRAYSIZE(name));
      if (wcscmp(name, L"SHELLDLL_DefView") == 0 ||
          wcscmp(name, L"SysListView32") == 0 ||
          wcscmp(name, L"Progman") == 0 || wcscmp(name, L"WorkerW") == 0)
        return true;
    }
    return false;
  }
  std::shared_ptr<WakeSignal> signal_;
  static void CALLBACK OnEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object,
      LONG child, DWORD, DWORD) {
    if (!current_) return;
    if (event != EVENT_OBJECT_CREATE && event != EVENT_OBJECT_DESTROY &&
        event != EVENT_OBJECT_SHOW && event != EVENT_OBJECT_HIDE &&
        event != EVENT_OBJECT_REORDER && event != EVENT_OBJECT_LOCATIONCHANGE) return;
    const bool wholeWindowEvent = object == OBJID_WINDOW && child == CHILDID_SELF;
    const bool desktopIconEvent = object == OBJID_CLIENT && IsDesktopIconWindow(window);
    if (!wholeWindowEvent && !desktopIconEvent) return;
    if (window && GetPropW(window, lume::window_ids::GlassSurfaceOwnerProp)) return;
    // The owner moves the lens, not the windows underneath it.
    if (event == EVENT_OBJECT_LOCATIONCHANGE && wholeWindowEvent) {
      if (window == current_->owner_) {
        current_->signal_->Notify();
        return;
      }
      if (current_->OutsideLens(window)) return;
    } else if (wholeWindowEvent) {
      for (auto& motion : current_->recent_) {
        if (motion.window == window) motion.window = nullptr;
      }
    }
    current_->signal_->SceneChanged();
  }
public:
  WindowEvents(HWND owner, std::shared_ptr<WakeSignal> signal) : owner_(owner), signal_(std::move(signal)) {
    current_ = this;
    hook_ = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
        OnEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
  }
  ~WindowEvents() { if (hook_) UnhookWinEvent(hook_); current_ = nullptr; }
  WindowEvents(const WindowEvents&) = delete;
  WindowEvents& operator=(const WindowEvents&) = delete;
  void Watch(const RECT& bounds) { samplingArea_ = bounds; }
  bool Available() const { return hook_ != nullptr; }
};

}  // namespace lume_glass
