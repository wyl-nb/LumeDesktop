#pragma once

#include <cstdint>

#include <atomic>
#include <optional>
#include <string>
#include <vector>

namespace lume::wallpaper {

enum class MediaKind { Image, Video };
inline constexpr std::uint64_t kMaxWallpaperBytes = 1024ull * 1024ull * 1024ull;
inline constexpr std::size_t kMaxLibraryItems = 20000u;

struct LibraryItem {
    std::string id, title;
    MediaKind kind = MediaKind::Image;
    std::uint32_t width = 0, height = 0;
    std::uint64_t sizeBytes = 0;
    std::string extension;
};
struct LibraryEntry {
    LibraryItem item;
    std::string localPath; // Absolute UTF-8; always underneath this library root.
    bool imported = false;
    bool protectedMedia = false;
    // Pass through older, externally managed records when saving user imports.
    std::string legacyMetadata;
};

struct LibraryResult {
    bool ok = false;
    std::string id;
    std::string path;
    std::string error;
};

// All calls are serialized by the owning wallpaper actor.
class Library final {
public:
    explicit Library(std::string root);
    LibraryResult Load() noexcept;
    LibraryResult Save() noexcept;
    LibraryResult ImportLocal(const std::string& path, const std::atomic<bool>* cancel = nullptr) noexcept;
    LibraryResult Remove(const std::string& id) noexcept;
    std::optional<LibraryEntry> Find(const std::string& id) const noexcept;
    LibraryResult ResolvePlayablePath(const std::string& id) const noexcept;
    const std::vector<LibraryEntry>& Items() const noexcept { return items_; }
    const std::string& Root() const noexcept { return root_; }
    // True after loading a backup, until a primary load or save succeeds.
    bool Recovered() const noexcept { return recovered_; }

private:
    std::string root_;
    std::vector<LibraryEntry> items_;
    bool recovered_ = false;
};

} // namespace lume::wallpaper
