#pragma once
#include "core/dynamic_island/island_model.h"
#include <memory>
#include <optional>
#include <string>
#include <thread>

namespace lume::platform::windows {

// On-demand fallback for media sessions with metadata but no SMTC timeline.
// UI Automation and player-specific reads run on a single background worker.
class PlayerPosition final {
public:
    struct Reading {
        double position = 0, duration = 0;
        bool canSeek = false;
        std::string neteaseId;
    };
    explicit PlayerPosition(const std::string& dataDirectory = {});
    ~PlayerPosition();
    PlayerPosition(const PlayerPosition&) = delete;
    PlayerPosition& operator=(const PlayerPosition&) = delete;
    std::optional<Reading> Read(dynamic_island::Media& media);
    // The live lyric line can be available even when the player has no usable timeline.
    bool Seek(const dynamic_island::Media& media, double seconds);
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
    std::thread worker_;
};

}  // namespace lume::platform::windows
