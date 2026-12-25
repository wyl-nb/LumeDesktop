#pragma once
#include "core/dynamic_island/island_model.h"
#include "platform/windows/dynamic_island/player_identity.h"
#include <audiopolicy.h>

#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <winrt/base.h>
#include <map>
#include <set>

namespace lume::platform::windows::music_player {
inline std::wstring ProcessPath(DWORD pid) {
    winrt::handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    wchar_t path[MAX_PATH]{};
    DWORD size = ARRAYSIZE(path);
    return process && QueryFullProcessImageNameW(process.get(), 0, path, &size)
        ? std::wstring(path, size) : std::wstring{};
}

inline std::set<DWORD> ActiveAudio() {
    std::set<DWORD> active;
    winrt::com_ptr<IMMDeviceEnumerator> devices;
    winrt::com_ptr<IMMDevice> output;
    winrt::com_ptr<IAudioSessionManager2> manager;
    winrt::com_ptr<IAudioSessionEnumerator> sessions;
    int count = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(devices.put()))) ||
        FAILED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, output.put())) ||
        FAILED(output->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, manager.put_void())) ||
        FAILED(manager->GetSessionEnumerator(sessions.put())) || FAILED(sessions->GetCount(&count))) return active;
    for (int i = 0; i < count; ++i) {
        winrt::com_ptr<IAudioSessionControl> control;
        AudioSessionState state{};
        if (FAILED(sessions->GetSession(i, control.put())) || FAILED(control->GetState(&state)) ||
            state != AudioSessionStateActive) continue;
        auto session = control.try_as<IAudioSessionControl2>();
        DWORD pid = 0;
        if (session && SUCCEEDED(session->GetProcessId(&pid)) && pid) active.insert(pid);
    }
    return active;
}

struct WindowTrack {
    HWND window = nullptr;
    DWORD pid = 0;
    std::wstring path, title, artist, lyric;
    bool playing = false;
    bool SameWindow(const WindowTrack& other) const {
        return window && window == other.window && pid == other.pid && path == other.path;
    }
};

inline bool PreferWindowTrack(const WindowTrack& candidate, std::wstring_view sessionApp, bool sessionPlaying,
                              bool selected = false) {
    if (!candidate.window || sessionPlaying) return false;
    if (sessionApp.empty()) return true;
    // An audio stream can remain active while the same player is paused.
    // A window that already won selection must remain controllable after pausing.
    return (candidate.playing || selected) && Identify(candidate.path).key != Identify(sessionApp).key;
}

inline bool ParseCaption(std::wstring caption, Identity player, WindowTrack& track) {
    const auto suffixPos = caption.rfind(L" - ");
    if (suffixPos != caption.npos) {
        const auto suffix = Identify(caption.substr(suffixPos + 3));
        if (!suffix.key.empty() && suffix.key == player.key) caption.resize(suffixPos);
    }
    for (const auto suffix : {L" [foobar2000]", L" - Apple Music", L" - LX Music"}) {
        const std::wstring_view ending(suffix);
        if (caption.size() > ending.size() && caption.compare(caption.size() - ending.size(), ending.size(), ending) == 0)
            caption.resize(caption.size() - ending.size());
    }
    if (caption.empty() || caption.size() > 250 || caption == L"音乐" || caption == L"正在播放" ||
        caption == L"桌面歌词" || caption == L"设置" || caption == L"登录") return false;
    auto split = caption.find(L" - ");
    if (split == caption.npos) split = caption.find(L" — ");
    if (split == caption.npos) split = caption.find(L" – ");
    if (split == caption.npos && !player.key.empty() && Identify(caption).key == player.key) return false;
    if (split == caption.npos) {
        track.title = std::move(caption);
        return true;
    }
    track.title = caption.substr(0, split);
    track.artist = caption.substr(split + 3);
    if (player.key == L"kugou" || player.key == L"aimp" || player.key == L"spotify")
        std::swap(track.artist, track.title);
    return !track.title.empty();
}

// Runs only on the media worker. Keep title, control target and desktop lyric
// tied to the same process, including when the main window is hidden in the tray.
inline WindowTrack FindWindowTrack(std::wstring_view app, std::wstring_view title,
                                   const WindowTrack* selected = nullptr) {
    const auto wanted = Identify(app);
    const auto appLeaf = Lower(app.substr(app.find_last_of(L"\\/") + 1));
    std::set<DWORD> audio;
    struct Search {
        std::map<DWORD, std::wstring> players;
        std::map<DWORD, std::wstring> lyrics;
        std::wstring_view title;
        const std::set<DWORD>& audio;
        const WindowTrack* selected;
        WindowTrack best;
        int rank = -1;
    } search{{}, {}, title, audio, selected, {}};
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return {};
    winrt::handle handle{snapshot};
    PROCESSENTRY32W entry{sizeof(entry)};
    if (Process32FirstW(snapshot, &entry)) do {
        const auto player = Identify(entry.szExeFile);
        if (app.empty() && player.priority != 2) continue;
        if (!app.empty() && (wanted.key.empty() ? appLeaf != Lower(entry.szExeFile) : wanted.key != player.key))
            continue;
        auto path = ProcessPath(entry.th32ProcessID);
        if (!path.empty()) search.players.emplace(entry.th32ProcessID, std::move(path));
    } while (Process32NextW(snapshot, &entry));
    if (search.players.empty()) return {};
    if (app.empty()) audio = ActiveAudio();
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& state = *reinterpret_cast<Search*>(data);
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        const auto item = state.players.find(pid);
        if (item == state.players.end()) return TRUE;
        wchar_t caption[256]{}, cls[96]{};
        if (!GetWindowTextW(window, caption, ARRAYSIZE(caption))) return TRUE;
        GetClassNameW(window, cls, ARRAYSIZE(cls));
        if (Lower(cls).find(L"lyric") != std::wstring::npos) {
            if (IsWindowVisible(window) && !wcsstr(caption, L" - ") && caption != state.title)
                state.lyrics[pid] = caption;
            return TRUE;
        }
        if (GetWindow(window, GW_OWNER) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
        WindowTrack track;
        track.pid = pid;
        track.window = window;
        track.path = item->second;
        track.playing = state.audio.count(pid) != 0;
        const bool matches = !state.title.empty() && std::wstring_view(caption).find(state.title) != std::wstring_view::npos;
        const auto player = Identify(track.path);
        if (!ParseCaption(caption, player, track) && !matches) return TRUE;
        const bool selected = state.selected && track.SameWindow(*state.selected);
        if (state.title.empty() && track.artist.empty() && !track.playing && !selected) return TRUE;
        if (!state.title.empty() && !matches) return TRUE;
        const int score = (matches ? 32 : 0) + (track.playing ? 16 : 0) + (selected ? 8 : 0) +
                          (!track.artist.empty() ? 4 : 0) + (IsWindowVisible(window) ? 2 : 0);
        if (score > state.rank) {
            state.rank = score;
            state.best = std::move(track);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    auto& track = search.best;
    if (track.path.empty() && !app.empty()) {
        for (const auto& candidate : search.players) {
            if (!track.path.empty() && track.path != candidate.second) {
                track.path.clear();
                break;
            }
            track.path = candidate.second;
        }
    }
    if (const auto lyric = search.lyrics.find(track.pid); lyric != search.lyrics.end() && lyric->second != track.title)
        track.lyric = lyric->second;
    return track;
}

inline void CommandWindow(const WindowTrack& track, dynamic_island::Action action, bool playing) {
    DWORD pid = 0;
    GetWindowThreadProcessId(track.window, &pid);
    if (pid != track.pid || ProcessPath(pid) != track.path) return;
    wchar_t caption[256]{};
    WindowTrack current;
    if (!GetWindowTextW(track.window, caption, ARRAYSIZE(caption)) ||
        !ParseCaption(caption, Identify(track.path), current) ||
        current.title != track.title || current.artist != track.artist) return;
    using dynamic_island::Action;
    const int command = action == Action::Previous ? APPCOMMAND_MEDIA_PREVIOUSTRACK :
        action == Action::Next ? APPCOMMAND_MEDIA_NEXTTRACK :
        playing ? APPCOMMAND_MEDIA_PLAY : APPCOMMAND_MEDIA_PAUSE;
    PostMessageW(track.window, WM_APPCOMMAND, reinterpret_cast<WPARAM>(track.window), MAKELPARAM(0, command));
}

}
