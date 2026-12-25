#include "platform/windows/organizer/organizer_icon_layout.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/local_settings_file_store.h"
#include "core/organizer/organizer_model.h"
#include "vendor/nlohmann/json.hpp"
#include <windows.h>
#include <ole2.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <exdisp.h>
#include <servprov.h>
#include <wrl/client.h>
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace lume::platform::windows {
namespace {
using Microsoft::WRL::ComPtr;
using Json = nlohmann::json;
constexpr DWORD layoutMask = FWF_SNAPTOGRID | FWF_AUTOARRANGE;
struct Layout {
    DWORD flags = 0;
    std::map<std::string, POINT> positions;
};

ComPtr<IFolderView2> DesktopView() {
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows)))) return {};
    VARIANT location{}, root{};
    location.vt = VT_I4;
    location.lVal = CSIDL_DESKTOP;
    long handle = 0;
    ComPtr<IDispatch> desktop;
    if (FAILED(windows->FindWindowSW(&location, &root, SWC_DESKTOP, &handle, SWFO_NEEDDISPATCH, &desktop)) || !desktop) return {};
    ComPtr<IServiceProvider> service;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> shellView;
    ComPtr<IFolderView2> view;
    if (FAILED(desktop.As(&service)) || FAILED(service->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
        FAILED(browser->QueryActiveShellView(&shellView)) || FAILED(shellView.As(&view))) return {};
    return view;
}

std::optional<Layout> Load(LocalSettingsFileStore& files, const std::string& path) {
    Layout layout;
    if (!files.Exists(path)) return layout;
    std::string bytes;
    if (!files.ReadBounded(path, organizer::MaxStateBytes, bytes)) return {};
    try {
        const auto data = Json::parse(bytes);
        layout.flags = data.at("flags").get<DWORD>() & layoutMask;
        if (!data.at("positions").is_object()) return {};
        for (const auto& entry : data.at("positions").items()) {
            const auto& point = entry.value();
            layout.positions.emplace(entry.key(), POINT{point.at(0).get<LONG>(), point.at(1).get<LONG>()});
        }
        return layout;
    } catch (const Json::exception&) { return {}; }
}

bool Save(LocalSettingsFileStore& files, const std::string& path, const Layout& layout) {
    auto positions = Json::object();
    for (const auto& [key, p] : layout.positions) positions[key] = {p.x, p.y};
    const auto temporary = path + ".tmp";
    const auto bytes = Json{{"flags", layout.flags}, {"positions", std::move(positions)}}.dump();
    if (bytes.size() <= organizer::MaxStateBytes && files.Write(temporary, bytes) && files.Rename(temporary, path)) return true;
    files.Remove(temporary);
    return false;
}

struct ShellPidlDeleter {
    using pointer = PITEMID_CHILD;
    void operator()(pointer value) const { CoTaskMemFree(value); }
};
struct Icon {
    std::unique_ptr<ITEMIDLIST, ShellPidlDeleter> id;
    POINT old{}, target{};
};

bool SamePoint(POINT a, POINT b) { return a.x == b.x && a.y == b.y; }

bool Place(IFolderView2& view, const std::vector<Icon>& icons) {
    std::vector<PCUITEMID_CHILD> ids;
    std::vector<POINT> points;
    for (const auto& icon : icons) {
        if (SamePoint(icon.old, icon.target)) continue;
        ids.push_back(icon.id.get());
        points.push_back(icon.target);
    }
    if (ids.empty()) return true;
    return SUCCEEDED(view.SelectAndPositionItems(static_cast<UINT>(ids.size()), ids.data(), points.data(),
                                                 SVSI_POSITIONITEM | SVSI_DESELECT));
}
} // namespace

OrganizerIconLayout::OrganizerIconLayout(std::string journal) : journal_(std::move(journal)) {}

bool OrganizerIconLayout::Apply(const std::set<std::string>& collected, std::size_t* matched) {
    if (matched) *matched = collected.size();
    if (journal_.empty()) return true;
    LocalSettingsFileStore files;
    auto saved = Load(files, journal_);
    if (!saved) return false;
    const bool hadSaved = !saved->positions.empty();
    if (!hadSaved && collected.empty()) return true;

    const auto view = DesktopView();
    ComPtr<IShellFolder> folder;
    ComPtr<IEnumIDList> items;
    DWORD currentFlags = 0;
    if (!view || FAILED(view->GetFolder(IID_PPV_ARGS(&folder))) ||
        FAILED(view->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&items))) || !items ||
        FAILED(view->GetCurrentFolderFlags(&currentFlags))) return false;
    if (!hadSaved) saved->flags = currentFlags & layoutMask;

    // Choose client coordinates outside all monitors. Explorer still owns
    // the items, so new desktop icons appear normally in its visible grid.
    const POINT parking{GetSystemMetrics(SM_CXVIRTUALSCREEN) + 4096, GetSystemMetrics(SM_CYVIRTUALSCREEN) + 4096};
    std::vector<Icon> layout;
    const auto originalCount = saved->positions.size();
    std::set<std::string> present;
    std::size_t found = 0;
    for (;;) {
        PITEMID_CHILD child = nullptr;
        const auto next = items->Next(1, &child, nullptr);
        if (FAILED(next)) return false;
        if (next != S_OK || !child) break;
        Icon icon;
        icon.id.reset(child);
        STRRET name{};
        wchar_t path[32768]{};
        if (FAILED(folder->GetDisplayNameOf(child, SHGDN_FORPARSING, &name)) ||
            FAILED(StrRetToBufW(&name, child, path, ARRAYSIZE(path)))) continue;
        const auto key = OrganizerPathKey(OrganizerUtf8(path));
        present.insert(key);
        const bool keep = collected.count(key) != 0;
        const auto original = saved->positions.find(key);
        if (!keep && original == saved->positions.end()) continue;
        if (FAILED(view->GetItemPosition(child, &icon.old))) return false;
        if (keep) {
            saved->positions.try_emplace(key, icon.old);
            ++found;
            icon.target = parking;
        } else {
            icon.target = original->second;
        }
        layout.push_back(std::move(icon));
    }
    if (matched) *matched = found;
    if (layout.empty() && !hadSaved) return true;
    // Persist before moving an icon. Rechecks of an unchanged desktop can
    // reuse the existing journal.
    if (originalCount != saved->positions.size() && !Save(files, journal_, *saved)) return false;
    if ((currentFlags & layoutMask) && FAILED(view->SetCurrentFolderFlags(layoutMask, 0))) return false;
    if (!Place(*view.Get(), layout)) return false;
    if (collected.empty()) {
        if (FAILED(view->SetCurrentFolderFlags(layoutMask, saved->flags))) return false;
        return files.Remove(journal_);
    }
    const auto count = saved->positions.size();
    for (auto it = saved->positions.begin(); it != saved->positions.end();) {
        if (collected.count(it->first)) { ++it; continue; }
        if (!present.count(it->first)) {
            const auto path = OrganizerWide(it->first);
            if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES ||
                GetLastError() != ERROR_FILE_NOT_FOUND) { ++it; continue; }
        }
        it = saved->positions.erase(it);
    }
    return count == saved->positions.size() || Save(files, journal_, *saved);
}
}
