#include "core/organizer/desktop_organization.h"
#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <unordered_set>

namespace lume::organizer {
namespace {
using Role = DesktopRole;
constexpr std::string_view LegacyCategoryPrefix = "d0c00001-0000-4000-8000-0000000000";
constexpr std::string_view LegacyInboxId = "d0c00000-0000-4000-8000-000000000003";
constexpr const char* LegacyFilesId = "d0c00000-0000-4000-8000-000000000002";

Role Classify(const Item& item, const TextKey& key) {
    if (item.kind == ItemKind::Folder) return Role::Folders;
    if (item.kind == ItemKind::Shortcut) return Role::Shortcuts;
    const auto dot = item.path.find_last_of('.');
    if (dot == std::string::npos) return Role::Other;
    const auto extension = key(std::string_view(item.path).substr(dot + 1));
    static const std::unordered_set<std::string_view> shortcuts{
        "lnk", "url", "website", "webloc", "appref-ms"
    };
    static const std::unordered_set<std::string_view> images{
        "png", "jpg", "jpeg", "jpe", "gif", "apng", "bmp", "webp", "avif", "ico", "heif", "heic",
        "tif", "tiff", "jfif", "jxl", "svg", "svgz", "dng", "raw", "cr2", "cr3", "arw", "nef"
    };
    static const std::unordered_set<std::string_view> archives{
        "zip", "zipx", "rar", "7z", "tar", "gz", "tgz", "bz", "bz2", "tbz", "tbz2", "xz",
        "cab", "zst", "lz", "lzma", "lz4", "txz", "jar", "war", "br", "tzst", "z", "arj"
    };
    static const std::unordered_set<std::string_view> files{
        "doc", "docx", "docm", "dot", "dotx", "odt", "wps", "wpt", "rtf", "pages", "hwp",
        "pdf", "xps", "oxps", "ofd", "xlsx", "xls", "xlsm", "xlsb", "xlt", "xltx", "et", "ett",
        "ods", "numbers", "csv", "tsv", "ppt", "pptx", "pptm", "pps", "ppsx", "pot", "potx",
        "dps", "dpt", "odp", "key", "txt", "md", "markdown", "mdx", "log", "rst", "org", "one",
        "enex", "nfo", "tex", "bib", "bibtex", "sty", "cls", "latex", "ris", "csl", "nbib",
        "epub", "mobi", "azw", "azw3", "djvu", "chm", "fb2", "srt", "ass", "vtt", "lrc", "eml",
        "msg", "ics", "vcf", "html", "htm", "css", "js", "jsx", "ts", "tsx", "vue", "java",
        "c", "h", "cc", "cpp", "hpp", "cxx", "cs", "py", "pyw", "ipynb", "go", "rs", "swift",
        "kt", "lua", "php", "rb", "dart", "scala", "m", "r", "jl", "asm", "cu", "fs", "zig",
        "ini", "cfg", "conf", "config", "json", "jsonc", "xml", "yaml", "yml", "toml", "env",
        "properties", "sql", "db", "sqlite", "sqlite3", "parquet", "jsonl", "bat", "cmd", "ps1", "sh"
    };
    if (shortcuts.count(extension)) return Role::Shortcuts;
    if (images.count(extension)) return Role::Images;
    if (archives.count(extension)) return Role::Archives;
    if (files.count(extension)) return Role::Files;
    return Role::Other;
}

Collection* Group(State& state, Role role) {
    for (auto& tab : state.collections) if (tab.desktopRole == role) return &tab;
    return nullptr;
}

bool Complete(const State& state) {
    return std::count_if(state.collections.begin(), state.collections.end(), [](const auto& tab) {
        return tab.desktopRole != Role::None;
    }) == std::size(DesktopCategories);
}
} // namespace

DesktopRole ClassifyDesktopItem(const Item& item, const TextKey& key) { return Classify(item, key); }

State DesktopDefaults() {
    State state;
    for (const auto& category : DesktopCategories) {
        Collection tab;
        tab.id = category.id;
        tab.title = category.title;
        tab.desktopRole = category.role;
        if (category.role == Role::Files) tab.bounds = Bounds{0, 0, 260, 680};
        else tab.parent = DefaultCollectionId;
        state.collections.push_back(std::move(tab));
    }
    return state;
}

bool EnsureDesktopCollections(State& state, const TextKey& key, std::string_view legacyInbox) {
    if (!key || Complete(state)) return false;
    const auto* root = Find(state, DefaultCollectionId);
    if (!root) return false;
    // An older installation can have a user-created default window and
    // separate built-in tabs. Keep that window and its grouping intact.
    const bool customRoot = root->desktopRole == Role::None &&
        root->title != u8"桌面收纳" && root->title != u8"桌面";
    const auto automatic = [&](const Collection& tab) {
        if (tab.id == DefaultCollectionId) return !customRoot;
        if (tab.desktopRole != Role::None || tab.id.compare(0, LegacyCategoryPrefix.size(), LegacyCategoryPrefix) == 0)
            return true;
        return (tab.id == LegacyInboxId || tab.id == legacyInbox) &&
               (tab.title == u8"新增" || tab.title == u8"新增图标");
    };
    auto next = DesktopDefaults();
    next.autoOrganize = state.autoOrganize;
    next.organizeShortcutCode = state.organizeShortcutCode;
    auto& host = next.collections.front();
    const auto* previous = Host(state, root->id);
    if (customRoot) {
        host.id = LegacyFilesId;
        for (auto& tab : next.collections) if (!tab.parent.empty()) tab.parent = host.id;
    } else if (previous) {
        host = *previous;
        host.id = DefaultCollectionId;
        host.title = DesktopCategories[0].title;
        host.desktopRole = Role::Files;
        host.enabled = root->enabled;
        host.items.clear();
        host.dismissed.clear();
        host.active.clear();
    }
    const auto hostId = host.id;
    std::set<std::string> removed;
    std::set<std::string> dismissed;
    std::map<Role, std::set<std::string>> placed;
    for (const auto& tab : state.collections) {
        if (!automatic(tab)) continue;
        removed.insert(tab.id);
        for (const auto& path : tab.dismissed)
            if (dismissed.insert(key(path)).second) host.dismissed.push_back(path);
        Role oldRole = tab.desktopRole;
        for (const auto& category : DesktopCategories)
            if (tab.id == category.id && oldRole == Role::None) oldRole = category.role;
        if (oldRole != Role::None) Group(next, oldRole)->accent = tab.accent;
        for (const auto& item : tab.items) {
            const auto role = item.pinned && oldRole != Role::None ? oldRole : Classify(item, key);
            if (placed[role].insert(key(item.path)).second) Group(next, role)->items.push_back(item);
        }
        if (previous && previous->active == tab.id) {
            const auto role = oldRole != Role::None ? oldRole :
                tab.items.empty() ? Role::Files : Classify(tab.items.front(), key);
            if (role != Role::Files) host.active = Group(next, role)->id;
        }
    }
    for (const auto& tab : state.collections) {
        if (removed.count(tab.id)) continue;
        auto copy = tab;
        if (removed.count(copy.parent)) copy.parent = hostId;
        if (removed.count(copy.active)) copy.active.clear();
        next.collections.push_back(std::move(copy));
    }
    SyncGroups(next);
    if (!Valid(next, key)) return false;
    state = std::move(next);
    return true;
}

DesktopSync SyncDesktop(State& state, const DesktopSnapshot& source, const TextKey& key, bool manual) {
    if ((!manual && !state.autoOrganize) || !source.complete || !key) return {};
    auto next = state;
    bool changed = EnsureDesktopCollections(next, key);
    if (!Complete(next)) return {false, true};
    std::map<std::string, const Item*> live;
    for (const auto& entry : source.entries) {
        const auto path = NormalizeLocalPath(entry.path);
        if (!path || *path != entry.path || !ValidId(entry.id)) return {};
        live.emplace(key(entry.path), &entry);
    }
    // Manual references, pinned moves and custom groups always win. A
    // dismissed path remains excluded until the user explicitly adds it back.
    std::set<std::string> present, reserved, dismissed;
    for (const auto& tab : next.collections) {
        for (const auto& item : tab.items) {
            const auto path = key(item.path);
            present.insert(path);
            if (tab.desktopRole == Role::None || !item.desktop || item.pinned) reserved.insert(path);
        }
    }
    for (auto& tab : next.collections) {
        const auto end = std::remove_if(tab.dismissed.begin(), tab.dismissed.end(), [&](const auto& value) {
            const auto path = key(value);
            return present.count(path) || !dismissed.insert(path).second;
        });
        if (end != tab.dismissed.end()) {
            tab.dismissed.erase(end, tab.dismissed.end());
            changed = true;
        }
    }
    // Retain order and identity within each tab and append new entries after
    // the existing references. No files or shortcut targets are modified.
    std::vector<Item> additions;
    for (auto& tab : next.collections) {
        if (tab.desktopRole == Role::None) continue;
        std::vector<Item> keep;
        for (auto& item : tab.items) {
            const auto path = key(item.path);
            if (item.pinned || !item.desktop) {
                keep.push_back(std::move(item));
                continue;
            }
            const auto found = live.find(path);
            if (found == live.end() || !reserved.insert(path).second) {
                changed = true;
                continue;
            }
            const auto& current = *found->second;
            if (item.kind != current.kind || item.path != current.path) {
                item.kind = current.kind;
                item.path = current.path;
                item.name = DisplayName(item.path, item.kind);
                changed = true;
            }
            if (Classify(item, key) == tab.desktopRole) keep.push_back(std::move(item));
            else additions.push_back(std::move(item));
        }
        tab.items = std::move(keep);
    }
    for (const auto& entry : source.entries) {
        const auto path = key(entry.path);
        if (dismissed.count(path) || !reserved.insert(path).second) continue;
        auto& item = additions.emplace_back(entry);
        item.desktop = true;
        item.name = DisplayName(item.path, item.kind);
    }
    for (auto& item : additions) {
        Group(next, Classify(item, key))->items.push_back(std::move(item));
        changed = true;
    }
    if (!changed || !Valid(next, key)) return {};
    state = std::move(next);
    return {true, false};
}
} // namespace lume::organizer
