#pragma once
#include "core/dock/dock_model.h"
#include <windows.h>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace lume::platform::windows::dock_sources {
namespace detail {
bool IsSettledWindow(HWND window);
// Only a fully visible, settled foreground window is eligible for a minimize toggle.
bool CanToggleForeground(HWND window, HWND foreground, std::optional<HWND> atPress);
}  // namespace detail
// Case-insensitive path identity and NFKC lowercase search keys.
std::string PathKey(std::string_view);
std::string SearchKey(std::string_view);
bool IsWindowsSettings(const std::string& path);
// Files and folders on the user and public desktops, excluding hidden and
// system entries such as desktop.ini. Paths are normalized UTF-8.
std::vector<std::string> DesktopPaths();
// The program a shortcut starts, or the path itself for anything else.
std::string ShortcutTarget(const std::string& path);
// Programs with a taskbar-style window (visible, unowned, not a tool window,
// not cloaked), excluding this process and Explorer's shell windows.
std::vector<dock::RunningApp> RunningApps();
// The session can schedule a foreground request after a preview. The toggle
// decision is always made here, at click time, never on animation completion.
using RequestFocus = std::function<void(HWND)>;
// Restores and focuses the program's windows; a program already in front is
// minimized, and one with several windows cycles to the next. A hidden WeChat
// main window can also be restored. Returns false when there is no reusable
// window (the caller starts the program instead).
bool ActivateProgram(const std::string& executable, bool animateActivation = false,
                     std::optional<HWND> foregroundAtPress = std::nullopt, const RequestFocus& request = {});
// Notification activation prefers an existing logged-in WeChat main window,
// including its hidden tray window, and never toggles minimize or launches it.
bool FocusWeChatApplication();
bool CloseProgram(const std::string& executable);
// Taskbar-style windows in first-seen order, each marked minimized or not.
std::vector<dock::ProgramWindow> ProgramWindows();
std::vector<dock::ProgramWindow> ProgramWindowsFor(const std::string& executable);
// Restores and focuses a window; a window already in front is minimized.
bool ActivateWindow(std::uint64_t handle, bool animateActivation = false,
                    std::optional<HWND> foregroundAtPress = std::nullopt, const RequestFocus& request = {});
// Selecting a preview always restores/focuses; it never toggles minimization.
bool FocusWindow(std::uint64_t handle);
// True when `path` is the Recycle Bin, or a shortcut to it.
bool IsRecycleBin(const std::string& path);
// Accepts existing, real local targets. Managed Shell shortcuts and drive roots
// are never passed to the Recycle Bin.
bool CanRecycle(const std::string& path);
// Returns each source path that the Shell moved to the Recycle Bin.
std::vector<std::string> Recycle(HWND owner, const std::vector<std::string>& paths);
// Registers the desktop folders for shell change notifications to `window`.
ULONG WatchDesktop(HWND window, UINT message);
void StopWatching(ULONG registration);
}  // namespace lume::platform::windows::dock_sources
