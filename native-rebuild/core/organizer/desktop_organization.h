#pragma once
#include "core/organizer/organizer_model.h"
namespace lume::organizer {
struct DesktopSnapshot {
    std::vector<Item> entries;
    bool complete = false;
};
State DesktopDefaults();
DesktopRole ClassifyDesktopItem(const Item&, const TextKey&);
// Migrate saved references without reading or moving anything on disk.
bool EnsureDesktopCollections(State&, const TextKey&, std::string_view legacyInbox = {});
struct DesktopSync { bool changed = false, limited = false; };
// Only a complete, enabled startup scan may drop stale automatic references.
DesktopSync SyncDesktop(State&, const DesktopSnapshot&, const TextKey&, bool manual = false);
}
