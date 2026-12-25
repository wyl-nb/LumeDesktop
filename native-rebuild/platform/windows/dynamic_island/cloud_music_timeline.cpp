#include "platform/windows/dynamic_island/cloud_music_timeline.h"
#include "platform/windows/local_settings_file_store.h"
#include <shlobj.h>
#include <sstream>
#include <winsqlite/winsqlite3.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <filesystem>
#include <vector>

namespace lume::platform::windows::cloud_music {

namespace {
using History = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;

History OpenHistory() {
    PWSTR folder = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder))) return {nullptr, sqlite3_close};
    const auto file = std::filesystem::path(folder) / L"NetEase/CloudMusic/Library/webdb.dat";
    CoTaskMemFree(folder);
    sqlite3* db = nullptr;
    const int opened = sqlite3_open_v2(file.u8string().c_str(), &db, SQLITE_OPEN_READONLY, nullptr);
    History handle(db, sqlite3_close);
    if (opened != SQLITE_OK) return {nullptr, sqlite3_close};
    return handle;
}
}  // namespace

long long LastPlayedAt(const std::string& id) {
    auto db = OpenHistory();
    if (!db) return 0;
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(db.get(), "SELECT playtime FROM historyTracks WHERE id = ?1", -1, &raw, nullptr) != SQLITE_OK)
        return 0;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, sqlite3_finalize);
    sqlite3_bind_text(raw, 1, id.c_str(), -1, SQLITE_STATIC);
    return sqlite3_step(raw) == SQLITE_ROW ? sqlite3_column_int64(raw, 0) : 0;
}

std::optional<Recording> FindRecording(const std::wstring& title, const std::wstring& artist) {
    if (title.empty() || artist.empty()) return {};
    auto db = OpenHistory();
    if (!db) return {};
    // Query only matching records. Reading the existing history is optional,
    // so a busy, missing or incompatible database must not block the player.
    constexpr char query[] =
        "SELECT id, json_extract(jsonStr, '$.duration'), playtime FROM historyTracks "
        "WHERE json_valid(jsonStr) AND json_extract(jsonStr, '$.name') = ?1 COLLATE NOCASE "
        "AND EXISTS (SELECT 1 FROM json_each(jsonStr, '$.artists') "
        "WHERE instr(lower(?2), lower(json_extract(value, '$.name'))) > 0) "
        "ORDER BY playtime DESC LIMIT 1";
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(db.get(), query, -1, &raw, nullptr) != SQLITE_OK) return {};
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, sqlite3_finalize);
    sqlite3_bind_text16(raw, 1, title.c_str(), -1, SQLITE_STATIC);
    sqlite3_bind_text16(raw, 2, artist.c_str(), -1, SQLITE_STATIC);
    if (sqlite3_step(raw) != SQLITE_ROW) return {};
    const auto id = sqlite3_column_int64(raw, 0);
    const double duration = sqlite3_column_double(raw, 1) / 1000;
    if (id <= 0 || !std::isfinite(duration) || duration < 1 || duration > 86400) return {};
    return Recording{std::to_string(id), duration, sqlite3_column_int64(raw, 2)};
}

void SaveProgress(const std::string& path, HWND window, const Recording& song,
                  const Progress& bar, double seconds, bool playing, ULONGLONG sampledAt) {
    DWORD pid = 0;
    if (path.empty() || !song.playedAt || !GetWindowThreadProcessId(window, &pid)) return;
    std::ostringstream message;
    message << pid << ' ' << reinterpret_cast<UINT_PTR>(window) << ' ' << song.playedAt << ' '
            << sampledAt << ' ' << playing << ' ' << std::llround(seconds * 1000.) << ' '
            << bar.width << ' ' << bar.height << ' ' << bar.dpi << ' ' << bar.y << ' ' << song.id;
    LocalSettingsFileStore files;
    const auto temp = path + "." + std::to_string(GetCurrentProcessId()) + ".tmp";
    if (files.Write(temp, message.str()) && !files.Rename(temp, path)) files.Remove(temp);
}

std::optional<Progress> LoadProgress(const std::string& path, HWND window,
                                     const Recording& song, bool playing) {
    if (path.empty() || !song.playedAt || (IsWindowVisible(window) && !IsIconic(window))) return {};
    std::string bytes;
    if (!LocalSettingsFileStore().ReadBounded(path, 256, bytes)) return {};
    DWORD pid = 0, savedPid = 0;
    UINT_PTR handle = 0;
    long long playedAt = 0, positionMs = 0;
    ULONGLONG tick = 0;
    bool wasPlaying = false;
    Progress bar;
    std::istringstream fields(bytes);
    if (!(fields >> savedPid >> handle >> playedAt >> tick >> wasPlaying >> positionMs
                 >> bar.width >> bar.height >> bar.dpi >> bar.y)) return {};
    // Earlier caches end at the bar geometry. Require an exact song ID for
    // new records, especially those without a measured bar.
    std::string savedId;
    const bool hasId = bool(fields >> savedId);
    if (hasId && savedId != song.id) return {};
    const ULONGLONG elapsed = GetTickCount64() - tick;
    if (!GetWindowThreadProcessId(window, &pid) || pid != savedPid ||
        handle != reinterpret_cast<UINT_PTR>(window) || song.playedAt != playedAt ||
        wasPlaying != playing || elapsed > (playing ? 60000ull : 86400000ull)) return {};
    if (bar.HasBar()) {
        if (bar.dpi != GetDpiForWindow(window) || !bar.dpi || bar.width < 400 || bar.width > 16384 ||
            bar.height < 200 || bar.height > 8192 || bar.y <= 0 || bar.y >= bar.height) return {};
        const auto strip = MulDiv(bar.height - bar.y, 96, static_cast<int>(bar.dpi));
        if (strip < 60 || strip > 100) return {};
    } else if (!hasId || bar.width || bar.height || bar.dpi || bar.y) {
        return {};
    }
    const double position = positionMs / 1000. + (playing ? elapsed / 1000. : 0.);
    if (position < 0 || position >= song.duration) return {};
    bar.fraction = position / song.duration;
    return bar;
}

std::optional<Progress> ReadProgress(HWND window) {
    RECT rect{};
    if (IsIconic(window) || !GetClientRect(window, &rect) || rect.right < 400 ||
        rect.bottom < 200 || rect.right > 16384 || rect.bottom > 8192) return {};
    const int width = rect.right;
    const UINT dpi = GetDpiForWindow(window);
    const int scale = static_cast<int>(dpi);
    const int top = rect.bottom - MulDiv(100, scale, 96);
    const int height = MulDiv(40, scale, 96);
    if (top < 0 || height < 8) return {};

    // Only request the bottom player strip. Some versions of Chromium
    // ignore viewport offsets, so use a compatible bitmap and copy just the
    // scanlines of interest to the CPU. No desktop or other window is read.
    const auto source = GetDC(window);
    if (!source) return {};
    const auto dc = CreateCompatibleDC(source);
    const auto bitmap = CreateCompatibleBitmap(source, width, rect.bottom);
    ReleaseDC(window, source);
    if (!dc || !bitmap) {
        if (dc) DeleteDC(dc);
        if (bitmap) DeleteObject(bitmap);
        return {};
    }
    const auto previous = SelectObject(dc, bitmap);
    IntersectClipRect(dc, 0, top, width, top + height);
    const bool rendered = PrintWindow(window, dc, PW_CLIENTONLY | PW_RENDERFULLCONTENT) != FALSE;
    SelectObject(dc, previous);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = rect.bottom;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    std::vector<DWORD> pixels(static_cast<std::size_t>(width) * height);
    const bool copied = rendered && GetDIBits(dc, bitmap, rect.bottom - top - height, height,
        pixels.data(), &info, DIB_RGB_COLORS) == height;
    DeleteObject(bitmap);
    DeleteDC(dc);
    if (!copied) return {};

    // A real bar is contiguous and a few device-independent pixels high.
    // The expanded (hover) state has a white thumb over its last eight DIPs.
    const int marker = MulDiv(10, scale, 96);
    const auto row = [&](int y) { return pixels.data() + width * (height - 1 - y); };
    const auto accent = [](DWORD color) {
        const int r = GetBValue(color), g = GetGValue(color), b = GetRValue(color);
        return std::max({r, g, b}) - std::min({r, g, b}) > 55;
    };
    const auto similar = [](DWORD a, DWORD b) {
        return std::abs(GetRValue(a) - GetRValue(b)) < 44 &&
               std::abs(GetGValue(a) - GetGValue(b)) < 44 &&
               std::abs(GetBValue(a) - GetBValue(b)) < 44;
    };
    for (int y = 0; y < height; ++y) {
        const DWORD color = row(y)[2];
        if (!accent(color)) continue;
        const int first = y;
        int edge = 0;
        while (y < height && similar(row(y)[2], color) && accent(row(y)[2])) {
            const auto line = row(y++);
            int last = 2;
            for (int x = 3; x < width && x - last < marker; ++x) {
                if (similar(line[x], color) && accent(line[x])) last = x;
            }
            edge = std::max(edge, last + 1);
        }
        const int thickness = y - first;
        if (thickness < 2 || thickness > MulDiv(12, scale, 96) || edge < 4) continue;
        const int center = (first + y - 1) / 2;
        // Small cue markers can interrupt the unplayed strip. Only reject
        // a colour change that extends beyond the marker on either side.
        const auto line = row(center);
        bool uniform = true;
        const auto track = line[width - 4];
        for (int x = edge + marker * 2; x < width - marker; x += 16) {
            if (!similar(line[x], track) &&
                (!similar(line[x - marker], track) || !similar(line[x + marker], track))) {
                uniform = false;
                break;
            }
        }
        if (!uniform) continue;
        if (thickness > MulDiv(5, scale, 96)) edge = std::min(width, edge + MulDiv(8, scale, 96));
        return Progress{static_cast<double>(edge) / width, top + center, width, rect.bottom, dpi};
    }
    return {};
}

namespace {
// With a minimized host, NetEase collapses its CEF child to 0x0. Restore
// only the measured child layout, only during a seek, without activating
// the player. Leave a user-initiated restore or resize alone.
struct MinimizedLayout {
    HWND host, browser;
    const Progress& bar;
    bool resized = false;
    static constexpr UINT flags = SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER;

    bool Prepare() {
        if (GetDpiForWindow(host) != bar.dpi) return false;
        if (!IsIconic(host)) return true;
        WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
        RECT child{};
        if (!GetWindowPlacement(host, &placement) || !GetClientRect(browser, &child) ||
            child.right || child.bottom || IsHungAppWindow(host)) return false;
        const auto& r = placement.rcNormalPosition;
        if (r.right - r.left != bar.width || r.bottom - r.top != bar.height) return false;
        resized = IsIconic(host) && SetWindowPos(browser, nullptr, 0, 0, bar.width, bar.height, flags);
        if (!resized) return false;
        Sleep(220);  // allow Chromium to recreate its render widget on the worker
        return IsIconic(host);
    }

    ~MinimizedLayout() {
        RECT child{};
        if (resized && IsIconic(host) && GetParent(browser) == host &&
            GetClientRect(browser, &child) && child.right == bar.width && child.bottom == bar.height)
            SetWindowPos(browser, nullptr, 0, 0, 0, 0, flags);
    }
};
}  // namespace

bool Seek(HWND window, const Progress& bar, double fraction, const std::wstring& title) {
    if (!std::isfinite(fraction) || bar.width < 400 || bar.height < 200 ||
        bar.y < 1 || bar.y >= bar.height || title.empty()) return false;
    const auto browser = FindWindowExW(window, nullptr, L"CefBrowserWindow", nullptr);
    if (!browser) return false;
    MinimizedLayout layout{window, browser, bar};
    if (!layout.Prepare()) return false;
    const auto widget = FindWindowExW(browser, nullptr, L"Chrome_WidgetWin_0", nullptr);
    if (!widget) return false;
    const auto renderer = FindWindowExW(widget, nullptr, L"Chrome_RenderWidgetHostHWND", nullptr);
    const auto target = renderer ? renderer : widget;
    RECT r{};
    wchar_t caption[512]{};
    if (!GetWindowTextW(window, caption, 512) || std::wstring_view(caption).find(title) == std::wstring_view::npos ||
        GetAncestor(target, GA_ROOT) != window || !GetClientRect(target, &r) ||
        r.right != bar.width || r.bottom != bar.height) return false;
    const int x = std::clamp(static_cast<int>(std::round(std::clamp(fraction, 0., 1.) * bar.width)), 2, bar.width - 3);
    POINT convert{x, bar.y};
    MapWindowPoints(window, target, &convert, 1);
    if (!PtInRect(&r, convert)) return false;
    const auto point = MAKELPARAM(convert.x, convert.y);
    // Target only the detected playback strip. Leave desktop input and focus alone.
    if (!PostMessageW(target, WM_LBUTTONDOWN, MK_LBUTTON, point)) return false;
    const bool sent = PostMessageW(target, WM_LBUTTONUP, 0, point) != FALSE;
    POINT cursor{};
    if (GetCursorPos(&cursor) && ScreenToClient(target, &cursor) && !PtInRect(&r, cursor)) {
        PostMessageW(target, WM_MOUSEMOVE, 0, MAKELPARAM(-1, -1));
        PostMessageW(target, WM_MOUSELEAVE, 0, 0);
    }
    if (layout.resized) Sleep(180);
    return sent;
}

}  // namespace lume::platform::windows::cloud_music
