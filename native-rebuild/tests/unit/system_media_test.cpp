#include "apps/shell/external_lyrics.h"
#include "platform/windows/dynamic_island/system_media_session.h"
#include "platform/windows/dynamic_island/player_window.h"
#include "platform/windows/music_desktop_controls.h"
#include <windows.h>
#include <cmath>
#include <iostream>
#include <string_view>

using namespace lume;

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    if (mode == "--window-priority") {
        using namespace platform::windows::music_player;
        WindowTrack candidate;
        candidate.window = GetDesktopWindow();
        candidate.path = L"MusicBee.exe";
        if (!PreferWindowTrack(candidate, {}, false) || PreferWindowTrack(candidate, L"cloudmusic.exe", false)) return 1;
        candidate.playing = true;
        if (!PreferWindowTrack(candidate, L"cloudmusic.exe", false) ||
            PreferWindowTrack(candidate, L"MusicBee.exe", false) ||
            PreferWindowTrack(candidate, L"cloudmusic.exe", true)) return 2;
        candidate.playing = false;
        if (!PreferWindowTrack(candidate, L"cloudmusic.exe", false, true) ||
            PreferWindowTrack(candidate, L"MusicBee.exe", false, true) ||
            PreferWindowTrack(candidate, L"cloudmusic.exe", true, true)) return 4;
        candidate.window = nullptr;
        if (PreferWindowTrack(candidate, {}, false)) return 3;
        std::cout << "PASS active window fallback and system session priority\n";
        return 0;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool cold = mode == "--cold-minimized";
    const auto player = cold ? FindWindowW(L"OrpheusBrowserHost", nullptr) : nullptr;
    WINDOWPLACEMENT before{sizeof(WINDOWPLACEMENT)};
    const auto foreground = GetForegroundWindow();
    const auto start = GetTickCount64();
    if (cold && (!IsIconic(player) || !GetWindowPlacement(player, &before))) return 2;
    platform::windows::SystemMediaSession system(mode == "--resume" || mode == "--tray-clock" ? "local-probes" : "");
    if (mode == "--tray-clock") {
        const auto host = FindWindowW(L"OrpheusBrowserHost", nullptr);
        if (!host || IsWindowVisible(host) || IsIconic(host)) return 2;
        const bool maximized = IsZoomed(host) != FALSE;
        const auto deadline = GetTickCount64() + 8000;
        while (GetTickCount64() < deadline) {
            auto current = system.Snapshot();
            if (!current || current->app != "cloudmusic.exe" || !current->positionKnown) {
                Sleep(100);
                continue;
            }
            const auto started = *current;
            if (IsWindowVisible(host) || IsIconic(host) || (IsZoomed(host) != FALSE) != maximized ||
                foreground != GetForegroundWindow() || started.duration <= 0 || started.neteaseId.empty()) return 3;
            Sleep(1250);
            current = system.Snapshot();
            if (!current || !current->positionKnown || current->id != started.id ||
                current->playing != started.playing || IsWindowVisible(host)) return 4;
            const double change = current->position - started.position;
            std::cout << "tray playing=" << started.playing << " duration=" << started.duration
                      << " start=" << started.position << " delta=" << change << '\n';
            if (started.playing) return change > 0.9 && change < 1.8 ? 0 : 5;
            return std::abs(change) < 0.01 ? 0 : 6;
        }
        return 1;
    }
    shell::ExternalLyrics lyrics;
    const auto until = GetTickCount64() + 16000;
    dynamic_island::Media media;
    if (mode == "--provider") {
        media.app = "cloudmusic.exe";
        media.id = "provider-test";
        media.available = media.positionKnown = true;
        media.title = L"晴天";
        media.artist = L"周杰伦";
        media.position = 70;
    }
    while (GetTickCount64() < until) {
        if (mode != "--provider") {
            auto active = system.Snapshot();
            if (active) media = *active;
        }
        if (media.positionKnown) {
            lyrics.Apply(media);
            if (media.lyrics || mode == "--seek") break;
        }
        Sleep(100);
    }
    std::cout << "app=" << media.app << " duration=" << media.duration << " position=" << media.position
        << " canSeek=" << media.canSeek << " known=" << media.positionKnown
        << " cues=" << (media.lyrics ? media.lyrics->size() : 0)
        << " lyricIndex=" << dynamic_island::LyricIndexAt(media.lyrics,media.position) << '\n';
    if (!media.positionKnown) return 1;
    if (cold) {
        WINDOWPLACEMENT after{sizeof(WINDOWPLACEMENT)};
        const bool restored = IsIconic(player) && GetWindowPlacement(player, &after) &&
            EqualRect(&before.rcNormalPosition, &after.rcNormalPosition) && before.flags == after.flags;
        const bool focused = GetForegroundWindow() == foreground;
        std::cout << "restored=" << restored << " focus-preserved=" << focused
                  << " elapsed-ms=" << GetTickCount64() - start << '\n';
        return media.app == "cloudmusic.exe" && media.canSeek && media.lyrics && restored && focused ? 0 : 3;
    }
    if (mode == "--provider") return media.lyrics ? 0 : 1;
    if (mode == "--seek-minimized") {
        const auto window = FindWindowW(L"OrpheusBrowserHost", nullptr);
        if (!window || media.app != "cloudmusic.exe" || media.playing || !media.canSeek) return 2;
        const auto waitFor = [&](bool minimized) {
            const auto deadline = GetTickCount64() + 45000;
            while (GetTickCount64() < deadline && IsWindow(window)) {
                const auto active = system.Snapshot();
                if (!active || active->id != media.id || active->playing) return false;
                if (bool(IsIconic(window)) == minimized) return true;
                Sleep(100);
            }
            return false;
        };
        const double target = media.position > 30 ? media.position - 20 : media.position + 20;
        std::cout << "Waiting for minimize" << std::endl;
        if (!waitFor(true) || !system.Seek(media, target)) return 3;
        Sleep(1400);
        if (!IsIconic(window)) return 4;
        std::cout << "Waiting for restore" << std::endl;
        if (!waitFor(false)) return 5;
        // A separate session can only report what the restored player shows.
        platform::windows::SystemMediaSession probe;
        for (int i = 0; i < 80; ++i) {
            const auto result = probe.Snapshot();
            if (result && result->id == media.id && result->positionKnown) {
                std::cout << "target=" << target << " measured=" << result->position << std::endl;
                const bool ok = std::abs(result->position - target) < 1.2;
                if (!probe.Seek(*result, media.position)) return 6;
                Sleep(1400);
                return ok ? 0 : 7;
            }
            Sleep(100);
        }
        return 8;
    }
    if (mode == "--seek") {
        if (media.playing || !media.canSeek || media.duration < 45) return 2;
        const double original = media.position;
        const double next = original > 30 ? original - 20 : original + 20;
        const auto check = [&](double seconds) {
            if (!system.Seek(media, seconds)) return false;
            Sleep(1500);
            const auto result = system.Snapshot();
            if (!result || result->id != media.id) return false;
            std::cout << "target=" << seconds << " measured=" << result->position << '\n';
            return std::abs(seconds-result->position) < 1.2;
        };
        const bool applied = check(next);
        const bool restored = check(original);
        return applied && restored ? 0 : 1;
    }
    return 0;
}
