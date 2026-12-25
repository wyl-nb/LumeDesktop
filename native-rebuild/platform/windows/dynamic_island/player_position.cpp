#include "platform/windows/dynamic_island/player_position.h"
#include <windows.h>
#include <ole2.h>
#include <uiautomation.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <mutex>
#include <utility>
#include <cctype>
#include <cmath>
#include <filesystem>
#include "platform/windows/dynamic_island/cloud_music_timeline.h"
#include "platform/windows/dynamic_island/player_identity.h"
#include "platform/windows/text_util.h"

namespace lume::platform::windows {
namespace {
template<class T> struct Com {
    T* value = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { Reset(); }
    void Reset() { if (value) value->Release(); value = nullptr; }
    T** Put() { Reset(); return &value; }
    T* operator->() const { return value; }
    explicit operator bool() const { return value != nullptr; }
};
struct Bstr {
    BSTR value = nullptr;
    ~Bstr() { SysFreeString(value); }
    std::wstring Text() const { return value ? std::wstring(value, SysStringLen(value)) : std::wstring(); }
};
// "mm:ss" or "h:mm:ss", optionally padded with spaces; seconds or -1.
int Clock(const std::wstring& text) {
    int total = 0, part = 0, digits = 0, parts = 0;
    for (const wchar_t c : text) {
        if (c == L' ' || c == 0xa0) { if (digits || parts) return -1; continue; }
        if (c >= L'0' && c <= L'9') { part = part * 10 + (c - L'0'); if (++digits > 3) return -1; continue; }
        if (c != L':' || !digits || (parts && part >= 60)) return -1;
        total = total * 60 + part; part = digits = 0;
        if (++parts > 2) return -1;
    }
    if (!parts || digits != 2 || part >= 60) return -1;
    return total * 60 + part;
}
std::wstring Trim(std::wstring value) {
    while (!value.empty() && std::iswspace(value.back())) value.pop_back();
    return value;
}
enum class Player { Unknown, QQ, Cloud, Soda };

Player Identify(const std::string& app) {
    const auto key = music_player::Identify(text::Wide(app)).key;
    if (key == L"cloudmusic") return Player::Cloud;
    if (key == L"qqmusic") return Player::QQ;
    if (key == L"soda") return Player::Soda;
    return Player::Unknown;
}

struct Track {
    Player player = Player::Unknown;
    std::string id;
    std::wstring title, artist;
    // A session can reconnect with the same ID while an old sample is still in flight.
    std::uint64_t generation = 0;
};

bool Matches(HWND window, const Track& track, std::wstring* executable = nullptr) {
    wchar_t name[512]{};
    if (!GetWindowTextW(window, name, 512)) return false;
    if (std::wstring_view(name).find(track.title) == std::wstring_view::npos &&
        !(track.player == Player::Soda && wcsstr(name, L"汽水音乐"))) return false;
    wchar_t cls[80]{};
    if (!GetClassNameW(window, cls, 80)) return false;
    if (track.player == Player::Cloud && wcscmp(cls, L"OrpheusBrowserHost")) return false;
    if (track.player == Player::QQ && wcscmp(cls, L"TXGuiFoundation")) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t path[MAX_PATH]{};
    DWORD size = MAX_PATH;
    const bool named = QueryFullProcessImageNameW(process, 0, path, &size) != FALSE;
    CloseHandle(process);
    const wchar_t* file = named ? wcsrchr(path, L'\\') : nullptr;
    if (!file) return false;
    ++file;
    const bool matches = track.player == Player::Cloud ? !_wcsicmp(file, L"cloudmusic.exe") :
        track.player == Player::QQ ? !_wcsicmp(file, L"QQMusic.exe") :
        !_wcsicmp(file, L"sodamusic.exe") || !_wcsicmp(file, L"qishui.exe") || !_wcsicmp(file, L"soda.exe");
    if (matches && executable) *executable = path;
    return matches;
}

std::wstring DesktopLyric(HWND host, const Track& track) {
    if (!host || track.player != Player::Cloud) return {};
    DWORD player = 0;
    GetWindowThreadProcessId(host, &player);
    if (!player) return {};
    HWND overlay = nullptr;
    while ((overlay = FindWindowExW(nullptr, overlay, L"DesktopLyrics", nullptr))) {
        DWORD owner = 0;
        GetWindowThreadProcessId(overlay, &owner);
        if (owner != player || !IsWindowVisible(overlay)) continue;
        wchar_t value[256]{};
        const auto length = GetWindowTextW(overlay, value, 256);
        if (length <= 0 || length >= 255) continue;
        auto line = Trim(std::wstring(value, length));
        if (!line.empty() && line != track.title && line != L"网易云音乐" &&
            line.find(L" - ") == line.npos) return line;
    }
    return {};
}

HWND FindPlayer(const Track& track, std::wstring& executable) {
    struct Search { const Track& track; std::wstring& path; HWND result = nullptr; } search{track, executable};
    EnumWindows([](HWND h, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<Search*>(data);
        if (!Matches(h, s.track, &s.path)) return TRUE;
        s.result = h;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.result;
}

std::pair<int, int> Times(const std::wstring& text) {
    const auto split = text.find(L'/');
    if (split == text.npos) return {Clock(Trim(text)), -1};
    return {Clock(Trim(text.substr(0, split))), Clock(Trim(text.substr(split + 1)))};
}
}  // namespace

struct PlayerPosition::Impl {
    std::mutex mutex;
    std::condition_variable wake;
    bool stop = false, done = false, playing = false;
    ULONGLONG requested = 0, sampledAt = 0;
    Track requestedTrack;
    std::optional<Reading> latest;
    // A track can change before the player's hidden window updates its title.
    // Accumulate only playing intervals until the first usable reading arrives.
    std::optional<double> pendingPosition;
    double Elapsed(ULONGLONG now) const {
        return playing && now > sampledAt ? (now - sampledAt) / 1000. : 0.;
    }
    std::wstring liveLyric;
    std::wstring previousLyric;
    std::wstring playerPath;
    std::optional<double> seek;

    // Worker-only state. Never hold mutex around a call into another application.
    std::string progressPath;
    Com<IUIAutomation> uia;
    Com<IUIAutomationElement> elapsed, length;
    Com<IUIAutomationRangeValuePattern> slider;
    HWND window = nullptr;
    Track active;
    std::optional<cloud_music::Recording> recording;
    std::optional<cloud_music::Progress> progress;
    ULONGLONG nextRead = 0, nextReplayCheck = 0;
    unsigned misses = 0;
    bool attemptedColdRead = false, anchored = false;
    ULONGLONG nextSave = 0;
    bool savedPlaying = false;

    void Reset() {
        window = nullptr;
        elapsed.Reset();
        length.Reset();
        slider.Reset();
        recording.reset();
        progress.reset();
        attemptedColdRead = anchored = false;
        nextSave = 0;
        nextRead = nextReplayCheck = 0;
        misses = 0;
    }

    void LocateSlider(IUIAutomationElement* root) {
        VARIANT type{}; type.vt = VT_I4; type.lVal = UIA_SliderControlTypeId;
        Com<IUIAutomationCondition> condition;
        Com<IUIAutomationElementArray> elements;
        if (FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, type, condition.Put())) ||
            FAILED(root->FindAll(TreeScope_Descendants, condition.value, elements.Put())) || !elements) return;
        int count = 0;
        elements->get_Length(&count);
        for (int i = 0; i < count && i < 32; ++i) {
            Com<IUIAutomationElement> element;
            Bstr name;
            if (FAILED(elements->GetElement(i, element.Put())) || !element ||
                FAILED(element->get_CurrentName(&name.value))) continue;
            auto label = name.Text();
            std::transform(label.begin(), label.end(), label.begin(), std::towlower);
            if (label.find(L"进度") == label.npos && label.find(L"seek") == label.npos &&
                label.find(L"playback position") == label.npos) continue;
            BOOL readOnly = TRUE;
            if (SUCCEEDED(element->GetCurrentPatternAs(UIA_RangeValuePatternId, IID_IUIAutomationRangeValuePattern,
                    reinterpret_cast<void**>(slider.Put()))) && slider &&
                SUCCEEDED(slider->get_CurrentIsReadOnly(&readOnly)) && !readOnly) break;
            slider.Reset();
        }
    }

    // QQ/Soda expose either two clocks or a single elapsed / total element.
    bool LocateTimes() {
        Com<IUIAutomationElement> root;
        if (!uia || FAILED(uia->ElementFromHandle(window, root.Put())) || !root) return false;
        VARIANT type{}; type.vt = VT_I4; type.lVal = UIA_TextControlTypeId;
        Com<IUIAutomationCondition> texts;
        if (FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, type, texts.Put()))) return false;
        Com<IUIAutomationElementArray> all;
        if (FAILED(root->FindAll(TreeScope_Descendants, texts.value, all.Put())) || !all) return false;
        int count = 0;
        all->get_Length(&count);
        int previous = -1;
        Com<IUIAutomationElement> last;
        for (int i = 0; i < count && i < 400; ++i) {
            Com<IUIAutomationElement> item;
            if (FAILED(all->GetElement(i, item.Put())) || !item) continue;
            Bstr name;
            item->get_CurrentName(&name.value);
            const auto [now, total] = Times(name.Text());
            if (now >= 0 && total > 0 && total >= now) {
                elapsed.value = std::exchange(item.value, nullptr);
            } else if (previous >= 0 && now > 0 && now >= previous) {
                elapsed.value = std::exchange(last.value, nullptr);
                length.value = std::exchange(item.value, nullptr);
            }
            if (elapsed) {
                LocateSlider(root.value);
                return true;
            }
            previous = now;
            last.Reset();
            if (now >= 0) last.value = std::exchange(item.value, nullptr);
        }
        return false;
    }

    std::optional<Reading> SampleClocks(std::optional<double> target) {
        if (!elapsed && !LocateTimes()) return {};
        Bstr a, b;
        if (FAILED(elapsed->get_CurrentName(&a.value))) return {};
        auto [now, total] = Times(a.Text());
        if (length && SUCCEEDED(length->get_CurrentName(&b.value))) total = Clock(Trim(b.Text()));
        if (now < 0 || total <= 0 || now > total) return {};
        if (slider && target) {
            double low = 0, high = 0;
            if (SUCCEEDED(slider->get_CurrentMinimum(&low)) && SUCCEEDED(slider->get_CurrentMaximum(&high)) &&
                high > low && SUCCEEDED(slider->SetValue(low + (high - low) * *target / total)))
                now = static_cast<int>(*target);
        }
        return Reading{static_cast<double>(now), static_cast<double>(total), bool(slider), {}};
    }

    std::optional<Reading> CheckReplay() {
        // Restarting a song mid-track keeps the same SMTC identity and window.
        // Check the indexed history entry at a low rate, faster near the end.
        const auto tick = GetTickCount64();
        {
            std::lock_guard lock(mutex);
            if (!latest || !playing || active.generation != requestedTrack.generation) return {};
            const bool ending = latest->position + Elapsed(tick) >= latest->duration - 1.;
            if (!ending && tick < nextReplayCheck) return {};
            nextReplayCheck = tick + 2000;
        }
        const auto playedAt = cloud_music::LastPlayedAt(recording->id);
        if (playedAt <= recording->playedAt) return {};
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        const auto elapsedMs = now - playedAt;
        if (elapsedMs < 0 || elapsedMs > 15000 || elapsedMs >= recording->duration * 1000) return {};
        recording->playedAt = playedAt;
        nextSave = 0;
        return Reading{elapsedMs / 1000., recording->duration, progress.has_value(), recording->id};
    }

    std::optional<Reading> SampleCloud(std::optional<double> target, bool running) {
        if (!recording) recording = cloud_music::FindRecording(active.title, active.artist);
        if (!recording) return {};
        // Once attached, let Read() advance the existing anchor while hidden.
        // Re-reading history on each poll would include time spent paused.
        const bool background = !IsWindowVisible(window) || IsIconic(window);
        if (anchored && background && !target) return running ? CheckReplay() : std::nullopt;
        auto bar = background ? std::nullopt : cloud_music::ReadProgress(window);
        if (background && !progress && !attemptedColdRead) {
            attemptedColdRead = true;
            bar = cloud_music::LoadProgress(progressPath, window, *recording, running);
        }
        if (bar && bar->HasBar()) {
            progress = bar;
            if (!anchored) nextSave = 0;
        }
        const double duration = recording->duration;
        std::optional<double> position;
        if (bar) position = bar->fraction * duration;
        if (target && progress && Matches(window, active) &&
            cloud_music::Seek(window, *progress, *target / duration, active.title)) {
            position = *target;
            nextSave = 0;
        }
        // A track change observed in the background gives us a new time origin.
        // Never assume that a track already playing at initial attach began at zero.
        if (!position) {
            std::lock_guard lock(mutex);
            if (active.generation == requestedTrack.generation && pendingPosition)
                position = std::min(duration, *pendingPosition + Elapsed(GetTickCount64()));
        }
        if (!position && !anchored && background && running && recording->playedAt > 0) {
            // A cold attach has no visible playback strip. Only a recent matching
            // history entry can supply a plausible starting point.
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            const auto elapsedMs = now - recording->playedAt;
            if (elapsedMs >= 0 && elapsedMs < duration * 1000) position = elapsedMs / 1000.;
        }
        if (!position) return {};
        anchored = true;
        return Reading{*position, duration, progress.has_value(), recording->id};
    }

    void Sample(const Track& track, bool running, std::optional<double> target) {
        if (track.generation != active.generation) {
            Reset();
            active = track;
        }
        if (!target && GetTickCount64() < nextRead) return;
        if (window && !Matches(window, active)) {
            if (active.player == Player::Cloud && IsWindow(window)) {
                // A transient caption mismatch must not discard the last confirmed clock.
                nextRead = GetTickCount64() + 250;
                return;
            }
            Reset();
        }
        if (!window) {
            std::wstring path;
            window = FindPlayer(active, path);
            std::lock_guard lock(mutex);
            if (track.generation == requestedTrack.generation) playerPath = std::move(path);
        }
        const bool cloud = active.player == Player::Cloud;
        std::optional<Reading> sample;
        if (window) sample = cloud ? SampleCloud(target, running) : SampleClocks(target);
        const auto tick = GetTickCount64();
        if (!sample) {
            if (cloud && anchored) {
                nextRead = tick + 750;
                return;
            }
            elapsed.Reset();
            length.Reset();
            slider.Reset();
            misses = std::min(misses + 1, 5u);
            nextRead = tick + (window && (IsIconic(window) || !IsWindowVisible(window)) ? 750 : (250ull << misses));
            return;
        }
        misses = 0;
        // A hidden clock has no UI to sample. Use the shorter interval so
        // resuming just before the end can detect a repeat promptly.
        const bool background = cloud && (!IsWindowVisible(window) || IsIconic(window));
        nextRead = tick + (target ? 400 : background ? 750 : cloud ? (running ? 1800 : 4500) : 250);
        std::lock_guard lock(mutex);
        if (track.generation != requestedTrack.generation) return;
        // Preserve the fractional part while UIA reports the same whole second.
        if (!cloud && latest && latest->position == sample->position && playing) return;
        latest = std::move(sample);
        pendingPosition.reset();
        sampledAt = tick;
    }

    void SaveAnchor(bool exiting) {
        if (!recording || !anchored || progressPath.empty()) return;
        ULONGLONG now;
        double seconds;
        bool running;
        {
            std::lock_guard lock(mutex);
            if (!latest || active.generation != requestedTrack.generation || latest->neteaseId != recording->id) return;
            now = GetTickCount64();
            running = playing;
            if (!exiting && running == savedPlaying && (!running || now < nextSave) && nextSave) return;
            seconds = latest->position;
            if (running) seconds += (now - sampledAt) / 1000.;
        }
        if (seconds >= recording->duration || !Matches(window, active)) return;
        try {
            cloud_music::SaveProgress(progressPath, window, *recording,
                progress.value_or(cloud_music::Progress{}), seconds, running, now);
            savedPlaying = running;
            nextSave = now + 15000;
        } catch (...) { /* A cache failure must not interrupt playback. */ }
    }

    void Run() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation,
                reinterpret_cast<void**>(uia.Put())))) uia.Reset();
        for (;;) {
            Track track;
            bool running;
            std::optional<double> target;
            {
                std::unique_lock lock(mutex);
                wake.wait_for(lock, std::chrono::milliseconds(250), [this] {
                    return stop || seek || (requested && requestedTrack.generation != active.generation);
                });
                if (stop) break;
                if (GetTickCount64() - requested > 3000) requested = 0;
                if (requested) track = requestedTrack;
                running = playing;
                target = std::exchange(seek, {});
            }
            if (track.id.empty()) { if (!active.id.empty()) Reset(); active = {}; continue; }
            try {
                Sample(track, running, target);
                if (track.player == Player::Cloud) {
                    auto line = window && Matches(window, track) ? DesktopLyric(window, track) : std::wstring{};
                    std::lock_guard lock(mutex);
                    if (track.generation == requestedTrack.generation) {
                        // The native lyric overlay can outlive its track's title.
                        if (!line.empty() && line != previousLyric) previousLyric.clear();
                        liveLyric = line == previousLyric ? std::wstring{} : std::move(line);
                    }
                }
                SaveAnchor(false);
            } catch (...) { Reset(); nextRead = GetTickCount64() + 3000; }
        }
        SaveAnchor(true);
        Reset();
        uia.Reset();
        CoUninitialize();
    }
};

PlayerPosition::PlayerPosition(const std::string& dataDirectory) : impl_(std::make_shared<Impl>()) {
    if (!dataDirectory.empty())
        impl_->progressPath = (std::filesystem::u8path(dataDirectory) / "media-position.cache").u8string();
    worker_ = std::thread([state = impl_] {
        state->Run();
        std::lock_guard lock(state->mutex);
        state->done = true;
        state->wake.notify_all();
    });
}
PlayerPosition::~PlayerPosition() {
    std::unique_lock lock(impl_->mutex);
    impl_->stop = true;
    impl_->wake.notify_all();
    // A UI Automation call into a hung player must not stall exit.
    const bool finished = impl_->wake.wait_for(lock, std::chrono::milliseconds(1500), [this] { return impl_->done; });
    lock.unlock();
    if (finished) worker_.join();
    else worker_.detach();
}
std::optional<PlayerPosition::Reading> PlayerPosition::Read(dynamic_island::Media& media) {
    const auto player = Identify(media.app);
    if (player == Player::Unknown || media.id.empty() || media.title.empty()) return {};
    auto& state = *impl_;
    std::lock_guard lock(state.mutex);
    const auto tick = GetTickCount64();
    if (state.stop) return {};
    const bool continuous = state.requested && tick - state.requested <= 3000;
    state.requested = tick;
    if (!continuous || state.requestedTrack.id != media.id) {
        const bool switched = continuous && player == Player::Cloud && state.requestedTrack.player == player &&
            (state.requestedTrack.title != media.title || state.requestedTrack.artist != media.artist);
        state.pendingPosition = switched ? std::optional<double>(0.) : std::nullopt;
        state.sampledAt = tick;
        if (!continuous || state.requestedTrack.player != player) state.playerPath.clear();
        state.requestedTrack = {player, media.id, media.title, media.artist, state.requestedTrack.generation + 1};
        state.latest.reset();
        if (switched && !state.liveLyric.empty()) state.previousLyric = std::move(state.liveLyric);
        if (!switched) state.previousLyric.clear();
        state.liveLyric.clear();
        state.seek.reset();
        state.playing = media.playing;
        state.wake.notify_one();
    }
    if (player == Player::Cloud) media.liveLyric = state.liveLyric;
    if (!state.playerPath.empty()) media.playerPath = state.playerPath;
    if (!state.latest) {
        if (state.playing != media.playing) {
            if (state.pendingPosition) *state.pendingPosition += state.Elapsed(tick);
            state.sampledAt = tick;
            state.playing = media.playing;
        }
        return {};
    }
    auto result = *state.latest;
    const double elapsed = state.Elapsed(tick);
    result.position = std::min(result.duration, result.position +
        (player == Player::Cloud ? elapsed : std::min(elapsed, .999)));
    if (state.playing != media.playing) {
        state.playing = media.playing;
        state.latest = result;
        state.sampledAt = tick;
    }
    return result;
}

bool PlayerPosition::Seek(const dynamic_island::Media& media, double seconds) {
    std::lock_guard lock(impl_->mutex);
    if (impl_->stop || !impl_->requested || GetTickCount64() - impl_->requested > 3000 ||
        impl_->requestedTrack.id != media.id || !impl_->latest ||
        !impl_->latest->canSeek || !std::isfinite(seconds)) return false;
    impl_->seek = std::clamp(seconds, 0.0, impl_->latest->duration);
    impl_->requested = GetTickCount64();
    impl_->wake.notify_one();
    return true;
}

}  // namespace lume::platform::windows
