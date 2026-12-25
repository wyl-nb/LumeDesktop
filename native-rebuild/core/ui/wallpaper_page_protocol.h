#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace lume::ui {
enum class WallpaperAction {
    Snapshot, Import, StopAll, Cancel, Remove, Apply, ApplyAll,
    Pause, Resume, Stop, Fit, Volume, PauseFullscreen, Preview, EndPreview
};
struct WallpaperPageCommand {
    WallpaperAction action = WallpaperAction::Snapshot;
    std::string id;
    std::uint64_t display = 0;
    int volume = 0;
    bool flag = false;
};
bool ValidWallpaperId(std::string_view id) noexcept;
std::optional<WallpaperPageCommand> ParseWallpaperPageJson(std::wstring_view json) noexcept;
}
