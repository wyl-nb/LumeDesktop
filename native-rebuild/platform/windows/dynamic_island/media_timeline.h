#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace lume::platform::windows {
struct MediaTimelineReading {
    double position = 0, duration = 0;
    bool known = false;
};

// SMTC's default timestamp is the Windows epoch, not the start of a song.
// Total length alone does not make that an advancing playback timeline.
inline MediaTimelineReading ReadMediaTimeline(double duration, double position,
    double timestampAge, bool timestampPresent, bool playing) {
    MediaTimelineReading result;
    if (std::isfinite(duration) && duration > 0 && duration <= 604800) result.duration = duration;
    if (!timestampPresent || !std::isfinite(timestampAge) || timestampAge < -1 ||
        !std::isfinite(position) || position < 0 || position > 604800) return result;
    if (playing) position += (std::max)(0.0, timestampAge);
    if (!std::isfinite(position) || position > 604800) return result;
    result.position = result.duration > 0 ? (std::min)(position, result.duration) : position;
    result.known = true;
    return result;
}

// The first observation may be in the middle of a track. Only a measured
// position or an observed track change in the same player anchors the clock.
class ObservedTrackClock {
public:
    MediaTimelineReading Update(std::uint64_t session, const std::string& track, bool playing,
                                std::uint64_t now, MediaTimelineReading reading) {
        const bool continuous = session == session_ && !track_.empty() && now >= sampledAt_ &&
                                now - sampledAt_ <= 3000;
        if (!reading.known && continuous) {
            if (track != track_) {
                reading.known = true;
                reading.position = 0;
            } else if (last_.known) {
                reading.known = true;
                reading.position = last_.position + (playing_ ? (now - sampledAt_) / 1000.0 : 0.0);
            }
            if (reading.duration > 0) reading.position = std::min(reading.duration, reading.position);
        }
        session_ = session;
        track_ = track;
        playing_ = playing;
        sampledAt_ = now;
        last_ = reading;
        return reading;
    }
private:
    std::uint64_t session_ = 0, sampledAt_ = 0;
    std::string track_;
    bool playing_ = false;
    MediaTimelineReading last_;
};
}
