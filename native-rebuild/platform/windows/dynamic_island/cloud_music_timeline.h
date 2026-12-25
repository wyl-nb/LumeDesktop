#pragma once

#include <windows.h>
#include <optional>
#include <string>

namespace lume::platform::windows::cloud_music {

struct Recording {
    std::string id;
    double duration = 0;
    long long playedAt = 0;
};

// NetEase 3.x exposes metadata but no SMTC timeline. Its local track record
// provides a duration and song ID for the exact title and artist.
std::optional<Recording> FindRecording(const std::wstring& title, const std::wstring& artist);

// Read only the indexed occurrence of a previously matched recording.
long long LastPlayedAt(const std::string& id);

struct Progress {
    double fraction = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    UINT dpi = 0;
    bool HasBar() const { return width > 0; }
};

std::optional<Progress> ReadProgress(HWND window);

// One short-lived position for the same player window across a Lume restart.
// A background track change can anchor a clock without measuring a seek bar.
// Zero geometry stores only timing. Never store the title or artist.
void SaveProgress(const std::string& path, HWND window, const Recording& song,
                  const Progress& bar, double seconds, bool playing, ULONGLONG sampledAt);
std::optional<Progress> LoadProgress(const std::string& path, HWND window,
                                     const Recording& song, bool playing);
bool Seek(HWND window, const Progress& bar, double fraction, const std::wstring& title);

}  // namespace lume::platform::windows::cloud_music
