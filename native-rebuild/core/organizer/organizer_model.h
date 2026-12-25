#pragma once
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace lume::organizer {
inline constexpr std::size_t MaxCollections=64,MaxTitleLength=80;
inline constexpr int NewCollectionDefaultWidth=260,NewCollectionDefaultHeight=680;
// Bound serialized input/output resources for damaged data, not item counts.
inline constexpr std::size_t MaxStateBytes=32*1024*1024;
inline constexpr const char* DefaultCollectionId="default";
inline constexpr int DefaultIconSpacing=8;
inline constexpr int MaximumIconSpacing=24;
enum class ItemKind { File,Folder,Shortcut };
enum class Mode { Expanded,Collapsed };
enum class Layout { Icons,List };
enum class Accent { None,Blue,Green,Amber,Rose,Purple };
enum class Change { Invalid,Unchanged,Changed,Limit };
enum class DesktopRole { None, Files, Folders, Images, Archives, Shortcuts, Other };
struct DesktopCategory {
    DesktopRole role;
    const char* id;
    const char* key;
    const char* title;
};
inline constexpr DesktopCategory DesktopCategories[] = {
    {DesktopRole::Files, DefaultCollectionId, "files", u8"文件"},
    {DesktopRole::Folders, "d0c00001-0000-4000-8000-000000000001", "folders", u8"文件夹"},
    {DesktopRole::Images, "d0c00001-0000-4000-8000-000000000009", "images", u8"图片"},
    {DesktopRole::Archives, "d0c00001-0000-4000-8000-000000000016", "archives", u8"压缩包"},
    {DesktopRole::Shortcuts, "d0c00000-0000-4000-8000-000000000001", "shortcuts", u8"快捷方式"},
    {DesktopRole::Other, "d0c00001-0000-4000-8000-000000000030", "other", u8"其他"},
};
struct Bounds { int x=0,y=0,width=420,height=392; };
struct Item {
    std::string id,path,name;
    ItemKind kind=ItemKind::File;
    bool desktop=false; // An automatically maintained reference to an actual desktop entry.
    bool pinned=false;  // A user move overrides automatic classification.
};
struct Collection {
    std::string id,title;
    std::optional<Bounds> bounds;
    // The default collection's enabled flag is also the module switch, even
    // when it is a child tab. Group topology must never overwrite that flag.
    bool enabled=true,locked=false,frosted=false,transparent=false;  // New collections start on liquid glass.
    Mode mode=Mode::Expanded;
    Layout layout=Layout::Icons;
    Accent accent=Accent::None; // A tab's own marker, independent of its host's appearance.
    int iconScale=70; // New collections default to 70%; saved sizes remain unchanged.
    int iconSpacing=DefaultIconSpacing;
    bool showNames=true;
    DesktopRole desktopRole=DesktopRole::None;
    std::vector<Item> items;
    // Desktop collections only: normalized paths of desktop entries the user
    // took out (deleted from the collection, dragged back to the desktop).
    // Desktop sync does not add them again while they stay on the desktop.
    std::vector<std::string> dismissed;
    // Tab grouping. A host (empty parent) owns geometry, icon size and material;
    // a tab names its host and contributes its own title, accent and items.
    // Tabs are ordered by their position in State::collections. A host's
    // active is empty or the id of the visible tab (itself or a child).
    std::string parent,active;
    // Host windows only: which set of glass and corner settings the window
    // uses. 0 is the organizer's own set; 1..MaxGlassSlot belong to one more
    // window each, so every window can be tuned on its own.
    int glassSlot=0;
    bool acrylic=false;
};
inline constexpr int MaxGlassSlot=15;
struct State {
    std::vector<Collection> collections;
    bool autoOrganize = true;
    unsigned organizeShortcutCode = 0;
};
// Platform supplies Unicode case normalization; the domain owns no filesystem.
using TextKey=std::function<std::string(std::string_view)>;
State Defaults();
bool ValidId(std::string_view);
bool ValidBounds(const Bounds&);
std::optional<std::string> NormalizeLocalPath(std::string_view);
std::optional<std::string> SanitizeTitle(std::string_view);
std::string DisplayName(std::string_view normalizedPath,ItemKind);
bool Valid(const State&,const TextKey& pathKey);
Collection* Find(State&,std::string_view);
const Collection* Find(const State&,std::string_view);
Change AddItems(Collection&,const std::vector<Item>&,const TextKey& pathKey);
// Removes a reference, never a file. Taking an automatically maintained
// desktop entry out of a desktop collection also dismisses its path there.
Change RemoveItem(Collection&,std::string_view);
// As above for any collection: an automatically maintained desktop entry taken
// out of a custom collection is dismissed in the desktop collections too, so
// desktop sync does not bring it back.
Change RemoveItem(State&,std::string_view collectionId,std::string_view itemId);
// Records that the user took this desktop entry out of every collection.
void DismissDesktopPath(State&,const std::string& path);
Change Reorder(Collection&,const std::vector<std::string>& ids);
Change Rename(Collection&,std::string_view title);
Change CreateCollection(State&,std::string id,std::string_view title="新建收纳",std::optional<Bounds> bounds={});
Change RemoveCollection(State&,std::string_view);
Change Reset(Collection&);
// Tab groups. Tabs() lists the host first, then its children in state order.
// Host() of a tab id is its parent; of a host id, itself.
const Collection* Host(const State&,std::string_view id);
std::vector<const Collection*> Tabs(const State&,std::string_view hostId);
// The visible tab of a host: active if still a member, else the host itself.
const Collection* ActiveTab(const State&,std::string_view hostId);
// Moves every tab of source's group into target's group (appended after the
// target's last tab). The source host's window state is discarded and the
// first merged tab becomes active. Same-group merges are refused.
Change MergeGroup(State&,std::string_view sourceHostId,std::string_view targetHostId);
// Detaches one tab into its own host window at bounds. Detaching a group's
// host promotes its next tab to host, inheriting the window state.
Change DetachTab(State&,std::string_view tabId,Bounds bounds);
Change ActivateTab(State&,std::string_view hostId,std::string_view tabId);
// Moves one tab to position `to` (0-based, clamped) within its group. A tab
// moved to the front becomes the host and inherits the window state; the
// visible tab stays the same.
Change MoveTab(State&,std::string_view tabId,std::size_t to);
// Copies each host's mode/layout/material/lock onto its tabs and clears tab
// window fields. Call after any host edit.
void SyncGroups(State&);
// Removes non-default collections that were closed while empty. Earlier
// builds offered no way to reopen them, so they only consumed slots.
bool PruneClosedEmpty(State&);
// Removes a collection and its items. A removed host promotes its next tab.
// The default collection cannot be removed.
Change DeleteTab(State&,std::string_view tabId);
// Moves items between any two collections; duplicates in the target are
// dropped from the source rather than copied twice.
Change MoveItems(State&,std::string_view fromId,std::string_view toId,const std::vector<std::string>& itemIds,const TextKey& pathKey);
// Search keys must implement NFKC + lowercase, matching original organizer.js.
bool HasSearchTerms(std::string_view,const TextKey& searchKey);
std::vector<std::size_t> Search(const Collection&,std::string_view,const TextKey& searchKey);
}
