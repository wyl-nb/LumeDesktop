#include "platform/windows/dynamic_island/system_media_session.h"
#include "platform/windows/dynamic_island/external_media_playback_intent.h"
#include "platform/windows/dynamic_island/media_timeline.h"
#include "platform/windows/dynamic_island/player_window.h"
#include <windows.h>
#include "platform/windows/text_util.h"
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <wincrypt.h>
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <cwctype>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lume::platform::windows {
namespace {
using namespace winrt::Windows::Media::Control;
std::wstring Safe(winrt::hstring value) { return value.c_str() ? std::wstring(value.c_str()) : std::wstring{}; }
GlobalSystemMediaTransportControlsSession MusicSession(
    const GlobalSystemMediaTransportControlsSessionManager& manager,
    const GlobalSystemMediaTransportControlsSession& previous) {
    if (!manager) return nullptr;
    auto current = manager.GetCurrentSession();
    using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
    // An app can lose Windows' current-session flag the instant it pauses.
    // Keep the last selected music player until another music app starts playing.
    GlobalSystemMediaTransportControlsSession best{nullptr};
    int priority = 0;
    for (const auto& candidate : manager.GetSessions()) {
        const auto app = Safe(candidate.SourceAppUserModelId());
        const auto player = music_player::Identify(app);
        if (!player.priority) continue;
        const auto status = candidate.GetPlaybackInfo().PlaybackStatus();
        if (status != Status::Playing && status != Status::Paused) continue;
        const bool selected = previous && previous.SourceAppUserModelId() == candidate.SourceAppUserModelId();
        const int rank = music_player::Rank(player, status == Status::Playing, candidate == current, selected);
        if (rank > priority) {
            best = candidate;
            priority = rank;
        }
    }
    return best;
}

std::string Thumbnail(GlobalSystemMediaTransportControlsSessionMediaProperties const& properties) {
    try {
        auto reference = properties.Thumbnail();
        if (!reference) return {};
        auto stream = reference.OpenReadAsync().get();
        // Some players report Size() 0 for their thumbnail stream; read in chunks.
        auto reader = winrt::Windows::Storage::Streams::DataReader(stream.GetInputStreamAt(0));
        reader.InputStreamOptions(winrt::Windows::Storage::Streams::InputStreamOptions::Partial);
        std::vector<std::uint8_t> bytes;
        for (;;) {
            const auto count = reader.LoadAsync(64 * 1024).get();
            if (!count) break;
            const auto offset = bytes.size();
            if (offset + count > 2 * 1024 * 1024) return {};
            bytes.resize(offset + count);
            reader.ReadBytes(winrt::array_view<std::uint8_t>(bytes.data() + offset, bytes.data() + offset + count));
        }
        if (bytes.size() < 8) return {};
        DWORD encoded = 0;
        if (!CryptBinaryToStringA(bytes.data(), static_cast<DWORD>(bytes.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                                  nullptr, &encoded))
            return {};
        std::string text(encoded, '\0');
        if (!CryptBinaryToStringA(bytes.data(), static_cast<DWORD>(bytes.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                                  text.data(), &encoded))
            return {};
        text.resize(encoded);
        const bool png = bytes[0] == 0x89 && bytes[1] == 'P';
        return std::string(png ? "data:image/png;base64," : "data:image/jpeg;base64,") + text;
    } catch (...) { return {}; }
}
}  // namespace

// Windows media sessions are queried on a private MTA worker: the WinRT calls
// block, and must never stall the UI thread or a game's input.
struct SystemMediaSession::Impl {
    std::mutex mutex;
    std::condition_variable wake;
    std::optional<dynamic_island::Media> latest;
    struct Request {
        dynamic_island::Action action = dynamic_island::Action::Toggle;
        std::optional<ExternalMediaTarget> target;
        bool playing = false;
        std::uint64_t revision = 0;
    };
    struct SeekRequest { ExternalMediaTarget target; double seconds; };
    std::optional<SeekRequest> seek;
    std::deque<Request> controls;
    ExternalMediaPlaybackIntent playbackIntent;
    // After a control the player changes state within a few hundred ms:
    // read every 100 ms for a while so the island confirms it at once.
    ULONGLONG fastUntil = 0;
    bool stop = false, done = false;
    // Queries run only while the island asks for snapshots (it is enabled).
    ULONGLONG requested = 0;
    ULONGLONG latestAt = 0;  // when latest was read

    void Run() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        {
            GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
            GlobalSystemMediaTransportControlsSession session{nullptr};
            std::wstring artworkKey;
            std::string artwork;
            music_player::WindowTrack windowTrack;
            music_player::WindowTrack fallbackTrack;
            ULONGLONG nextFallbackScan = 0;
            bool usingFallback = false;
            std::string windowKey;
            ULONGLONG nextWindowScan = 0;
            ObservedTrackClock clock;
            for (;;) {
                std::deque<Request> pending;
                std::optional<SeekRequest> position;
                {
                    std::unique_lock lock(mutex);
                    const auto interval = GetTickCount64() < fastUntil ? std::chrono::milliseconds(100) : std::chrono::milliseconds(1000);
                    wake.wait_for(lock, interval, [this] {
                        return stop || seek || !controls.empty() || (requested && !latestAt);
                    });
                    if (stop) break;
                    pending.swap(controls);
                    position.swap(seek);
                    if (!position && pending.empty() && GetTickCount64() - requested > 3000) { latest.reset(); continue; }
                }
                try {
                    if (!manager) manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
                    session = MusicSession(manager, session);
                    for (const auto& request : pending) {
                        if (usingFallback && fallbackTrack.window && request.target &&
                            request.target->session == WindowSessionId(fallbackTrack) &&
                            request.target->id == TrackId(request.target->session, fallbackTrack.title, fallbackTrack.artist)) {
                            if (session && session.GetPlaybackInfo().PlaybackStatus() ==
                                GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) continue;
                            bool valid = true;
                            if (request.action == dynamic_island::Action::Toggle) {
                                std::lock_guard lock(mutex);
                                valid = playbackIntent.IsCurrent(
                                    {request.revision, *request.target, request.playing}, GetTickCount64());
                            }
                            if (valid) music_player::CommandWindow(fallbackTrack, request.action, request.playing);
                            continue;
                        }
                        if (request.action == dynamic_island::Action::Toggle && request.target) {
                            auto destination = session;
                            auto target = TargetOf(destination);
                            if (manager && target != request.target) {
                                // Windows can nominate a different current session as soon as
                                // a player pauses. Only retry against the exact requested track.
                                for (const auto& candidate : manager.GetSessions()) {
                                    if (std::hash<std::wstring>{}(Safe(candidate.SourceAppUserModelId())) !=
                                        request.target->session) continue;
                                    if (TargetOf(candidate) != request.target) continue;
                                    destination = candidate;
                                    target = request.target;
                                    break;
                                }
                            }
                            const auto now = GetTickCount64();
                            bool current = false;
                            {
                                std::lock_guard lock(mutex);
                                current = target && playbackIntent.IsCurrent(
                                    {request.revision, *request.target, request.playing}, now);
                            }
                            if (current) Toggle(destination, request);
                        } else {
                            if (request.target && TargetOf(session) == request.target)
                                Control(session, request, windowKey, windowTrack);
                        }
                    }
                    if (position && TargetOf(session) == position->target) {
                        const auto timeline = session.GetTimelineProperties();
                        const auto ticks = static_cast<std::int64_t>(std::llround(position->seconds * 10000000.0));
                        session.TryChangePlaybackPositionAsync(timeline.StartTime().count() + ticks).get();
                    }
                    if (position || !pending.empty()) {
                        std::lock_guard lock(mutex);
                        fastUntil = GetTickCount64() + 1500;
                    }
                    auto media = Read(session, artworkKey, artwork);
                    const auto now = GetTickCount64();
                    const auto app = media ? Safe(session.SourceAppUserModelId()) : std::wstring{};
                    if (media && media->playing) {
                        nextFallbackScan = 0;
                    } else if (now >= nextFallbackScan) {
                        auto candidate = music_player::FindWindowTrack({}, {}, usingFallback ? &fallbackTrack : nullptr);
                        usingFallback = usingFallback && candidate.SameWindow(fallbackTrack);
                        fallbackTrack = std::move(candidate);
                        nextFallbackScan = now + 900;
                    }
                    usingFallback = music_player::PreferWindowTrack(
                        fallbackTrack, app, media && media->playing, usingFallback);
                    if (usingFallback) {
                        media.emplace();
                        media->available = true;
                        media->app = text::Utf8(fallbackTrack.path);
                        media->playerPath = fallbackTrack.path;
                        media->session = WindowSessionId(fallbackTrack);
                        media->title = fallbackTrack.title;
                        media->artist = fallbackTrack.artist;
                        media->playing = fallbackTrack.playing;
                        media->liveLyric = fallbackTrack.lyric;
                        media->id = TrackId(media->session, media->title, media->artist);
                    } else if (media) {
                        if (media->id != windowKey || now >= nextWindowScan) {
                            windowKey = media->id;
                            windowTrack = music_player::FindWindowTrack(app, media->title);
                            const bool refreshLyric = !media->positionKnown && windowTrack.window &&
                                music_player::Identify(windowTrack.path).key != L"cloudmusic";
                            nextWindowScan = now + (refreshLyric ? 900 : 5000);
                        }
                        media->playerPath = windowTrack.path;
                        media->liveLyric = windowTrack.lyric;
                    }
                    std::lock_guard lock(mutex);
                    if (media) {
                        const auto player = music_player::Identify(text::Wide(media->app));
                        // Native player clocks take precedence over extrapolation.
                        if (player.key != L"cloudmusic" && player.key != L"qqmusic" && player.key != L"soda") {
                            const auto reading = clock.Update(media->session, media->id, media->playing, now,
                                {media->position, media->duration, media->positionKnown});
                            media->position = reading.position;
                            media->positionKnown = reading.known;
                        }
                    } else {
                        clock = {};
                    }
                    latest = std::move(media);
                    latestAt = now;
                    const auto target = latest && latest->available
                        ? std::optional<ExternalMediaTarget>(Target(*latest)) : std::nullopt;
                    // A newer click may arrive while a previous WinRT command is in flight.
                    // Its pre-command snapshot must not cancel the queued request.
                    if (controls.empty()) playbackIntent.Observe(target, latest && latest->playing, latestAt);
                } catch (...) {
                    manager = nullptr;
                    std::lock_guard lock(mutex);
                    latest.reset();
                    latestAt = GetTickCount64();
                    playbackIntent.Observe(std::nullopt, false, latestAt);
                }
            }
        }
        winrt::uninit_apartment();
    }

    static std::uint64_t WindowSessionId(const music_player::WindowTrack& track) {
        // Two instances of the same executable may display the same song.
        return std::hash<std::wstring>{}(track.path + L"\n" + std::to_wstring(track.pid) + L":" +
            std::to_wstring(reinterpret_cast<std::uintptr_t>(track.window)));
    }

    static std::string TrackId(std::uint64_t session, const std::wstring& title, const std::wstring& artist) {
        return "system:" + std::to_string(session) + ":" +
            std::to_string(std::hash<std::wstring>{}(title + L"\n" + artist));
    }

    static std::optional<dynamic_island::Media> Read(const GlobalSystemMediaTransportControlsSession& session,
                                                      std::wstring& artworkKey, std::string& artwork) {
        if (!session) return {};
        using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
        const auto playback = session.GetPlaybackInfo();
        const auto status = playback.PlaybackStatus();
        if (status != Status::Playing && status != Status::Paused) return {};
        const auto properties = session.TryGetMediaPropertiesAsync().get();
        const auto timeline = session.GetTimelineProperties();
        dynamic_island::Media media;
        const auto app = Safe(session.SourceAppUserModelId());
        media.session = std::hash<std::wstring>{}(app);
        if (app.size() < 1024) media.app = text::Utf8(app);
        media.title = Safe(properties.Title());
        media.artist = Safe(properties.Artist());
        media.available = !media.title.empty();
        if (!media.available) return {};
        media.id = TrackId(media.session, media.title, media.artist);
        // Artwork is read once per track (players may publish it late, so retry while missing).
        const auto key = app + L"\n" + media.title + L"\n" + media.artist;
        if (key != artworkKey || artwork.empty()) { artworkKey = key; artwork = Thumbnail(properties); }
        media.artwork = artwork;
        media.playing = status == Status::Playing;
        const auto reading = ReadMediaTimeline(
            std::chrono::duration<double>(timeline.EndTime() - timeline.StartTime()).count(),
            std::chrono::duration<double>(timeline.Position() - timeline.StartTime()).count(),
            std::chrono::duration<double>(winrt::clock::now() - timeline.LastUpdatedTime()).count(),
            timeline.LastUpdatedTime().time_since_epoch().count() > 0, media.playing);
        media.duration = reading.duration;
        media.position = reading.position;
        media.positionKnown = reading.known;
        media.canSeek = reading.known && reading.duration > 0 && playback.Controls().IsPlaybackPositionEnabled();
        return media;
    }

    void Toggle(const GlobalSystemMediaTransportControlsSession& session, const Request& request) {
        using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
        const auto original = request.playing ? Status::Paused : Status::Playing;
        const auto stillPending = [&] {
            std::lock_guard lock(mutex);
            return !stop && playbackIntent.IsCurrent({request.revision, *request.target, request.playing}, GetTickCount64());
        };
        if (!session || session.GetPlaybackInfo().PlaybackStatus() != original) return;
        bool handled = false;
        try { handled = session.TryTogglePlayPauseAsync().get(); } catch (...) {}
        if (handled) {
            // Some players accept the request but leave their playback state unchanged.
            for (int i = 0; i < 5 && stillPending(); ++i) {
                Sleep(100);
                if (session.GetPlaybackInfo().PlaybackStatus() != original) return;
            }
        }
        if (!stillPending() || TargetOf(session) != request.target ||
            session.GetPlaybackInfo().PlaybackStatus() != original) return;
        try {
            handled = request.playing ? session.TryPlayAsync().get() : session.TryPauseAsync().get();
        } catch (...) { handled = false; }
        if (handled) {
            for (int i = 0; i < 5 && stillPending(); ++i) {
                Sleep(100);
                if (session.GetPlaybackInfo().PlaybackStatus() != original) return;
            }
        }
        if (!stillPending() || TargetOf(session) != request.target ||
            session.GetPlaybackInfo().PlaybackStatus() != original) return;
        // Only send a global key while the exact track is still the active session.
        const auto manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
        const auto active = manager.GetCurrentSession();
        if (!active || TargetOf(active) != request.target ||
            active.GetPlaybackInfo().PlaybackStatus() != original || !stillPending()) return;
        INPUT keys[2]{};
        for (auto& key : keys) {
            key.type = INPUT_KEYBOARD;
            key.ki.wVk = VK_MEDIA_PLAY_PAUSE;
        }
        keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, keys, sizeof(INPUT));
    }

    static void Control(const GlobalSystemMediaTransportControlsSession& session, const Request& request,
                        const std::string& windowKey, const music_player::WindowTrack& window) {
        using dynamic_island::Action;
        if (!session || !request.target || (request.action != Action::Previous && request.action != Action::Next)) return;
        const auto controls = session.GetPlaybackInfo().Controls();
        const bool handled = request.action == Action::Previous
            ? controls.IsPreviousEnabled() && session.TrySkipPreviousAsync().get()
            : controls.IsNextEnabled() && session.TrySkipNextAsync().get();
        if (handled || !window.window || windowKey != request.target->id) return;

        // A global media key can reach a different player after a session switch.
        // Only retry a refused command on the original, still matching window.
        if (TrackId(request.target->session, window.title, window.artist) == windowKey &&
            TargetOf(session) == request.target)
            music_player::CommandWindow(window, request.action, false);
    }

    static ExternalMediaTarget Target(const dynamic_island::Media& media) {
        return ExternalMediaTargetOf(media.session, media.id);
    }

    static std::optional<ExternalMediaTarget> TargetOf(
        const GlobalSystemMediaTransportControlsSession& session) {
        if (!session) return {};
        const auto app = Safe(session.SourceAppUserModelId());
        if (app.empty() || app.size() >= 1024) return {};
        const auto properties = session.TryGetMediaPropertiesAsync().get();
        const auto title = Safe(properties.Title());
        if (title.empty()) return {};
        const auto sessionId = std::hash<std::wstring>{}(app);
        const auto trackId = TrackId(sessionId, title, Safe(properties.Artist()));
        return ExternalMediaTargetOf(sessionId, trackId);
    }
};

SystemMediaSession::SystemMediaSession(const std::string& dataDirectory)
    : impl_(std::make_shared<Impl>()), position_(dataDirectory) {
    worker_ = std::thread([state = impl_] {
        state->Run();
        { std::lock_guard lock(state->mutex); state->done = true; }
        state->wake.notify_all();
    });
}
SystemMediaSession::~SystemMediaSession() {
    std::unique_lock lock(impl_->mutex);
    impl_->stop = true;
    impl_->wake.notify_all();
    // WinRT media calls have no timeout. If the media service hangs, leave the
    // worker (it owns its state) rather than stall exit.
    const bool finished = impl_->wake.wait_for(lock, std::chrono::milliseconds(1500), [this] { return impl_->done; });
    lock.unlock();
    if (finished) worker_.join();
    else worker_.detach();
}
std::optional<dynamic_island::Media> SystemMediaSession::Snapshot() {
    std::unique_lock lock(impl_->mutex);
    impl_->requested = GetTickCount64();
    if (!impl_->latestAt) impl_->wake.notify_one();
    auto media = impl_->latest;
    const auto target = media && media->available
        ? std::optional<ExternalMediaTarget>(Impl::Target(*media)) : std::nullopt;
    if (media && target)
        media->playing = impl_->playbackIntent.Project(*target, media->playing, impl_->requested);
    // Read up to a second ago: carry a playing position forward to now.
    if (media && media->playing && media->positionKnown)
        media->position = std::min(media->duration > 0 ? media->duration : 604800.0,
            media->position + static_cast<double>(impl_->requested - impl_->latestAt) / 1000);
    lock.unlock();
    // A session can publish a clock but leave its SMTC seek action disabled.
    // Keep the native clock when the two sources agree on the track length.
    if (media && !media->canSeek) {
        const auto reading = position_.Read(*media);
        if (reading && (media->duration <= 0 || std::abs(media->duration - reading->duration) <= 2.0)) {
            if (!media->positionKnown || media->duration <= 0) {
                media->position = reading->position;
                media->duration = reading->duration;
                media->positionKnown = true;
            }
            media->canSeek = reading->canSeek;
            media->neteaseId = reading->neteaseId;
        }
    }
    return media;
}

bool SystemMediaSession::Seek(const dynamic_island::Media& media, double seconds) {
    if (!media.canSeek || !std::isfinite(seconds) || media.duration <= 0) return false;
    std::lock_guard lock(impl_->mutex);
    if (impl_->stop || !impl_->latest || Impl::Target(*impl_->latest) != Impl::Target(media) ||
        GetTickCount64() - impl_->latestAt > 3000) return false;
    if (!impl_->latest->canSeek) return position_.Seek(media, seconds);
    impl_->seek = Impl::SeekRequest{Impl::Target(media), std::clamp(seconds, 0.0, media.duration)};
    impl_->wake.notify_one();
    return true;
}

void SystemMediaSession::Control(dynamic_island::Action action, std::optional<ExternalMediaTarget> expected) {
    if (action == dynamic_island::Action::Toggle) return;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->stop || impl_->controls.size() >= 32 || !impl_->latest || GetTickCount64() - impl_->latestAt > 3000)
            return;
        const auto current = Impl::Target(*impl_->latest);
        if (expected && *expected != current) return;
        impl_->controls.push_back({action, current});
    }
    impl_->wake.notify_all();
}
std::optional<dynamic_island::Media> SystemMediaSession::SetPlaying(
    std::uint64_t session, std::string_view id, bool playing) {
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->stop || !impl_->latest || !impl_->latest->available ||
            GetTickCount64() - impl_->latestAt > 3000) return {};
        const auto target = ExternalMediaTargetOf(session, id);
        const auto observed = Impl::Target(*impl_->latest);
        if (target != observed) return {};

        impl_->controls.erase(std::remove_if(impl_->controls.begin(), impl_->controls.end(),
            [](const auto& request) { return request.action == dynamic_island::Action::Toggle; }), impl_->controls.end());
        if (impl_->controls.size() >= 32) return {};
        const auto now = GetTickCount64();
        const auto intent = impl_->playbackIntent.Set(target, observed, playing, now);
        if (!intent) return {};
        impl_->controls.push_back({dynamic_island::Action::Toggle, target, playing, intent->revision});
        impl_->fastUntil = now + 1500;
        impl_->requested = now;


    }
    impl_->wake.notify_all();
    return Snapshot();
}
}
