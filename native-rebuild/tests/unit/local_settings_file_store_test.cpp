#include "platform/windows/local_settings_file_store.h"
#include "core/settings/json_settings_codec.h"
#include "core/settings/settings_store.h"
#include <windows.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace lume::platform::windows;
void Expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

struct IsolatedProfile {
    HKEY user = nullptr, isolated = nullptr, software = nullptr;
    std::wstring key, original;
    bool created = false, redirected = false, changed = false;
    void Start(const fs::path& folder) {
        wchar_t value[32768]{};
        const auto size = GetEnvironmentVariableW(L"LOCALAPPDATA", value, 32768);
        Expect(size < 32768, "read original local profile");
        original.assign(value, size);
        changed = SetEnvironmentVariableW(L"LOCALAPPDATA", folder.c_str()) != FALSE;
        Expect(changed, "redirect the process-local profile");
        key = L"Software\\LumeDataMoveTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        DWORD disposition = 0;
        Expect(RegOpenCurrentUser(KEY_ALL_ACCESS, &user) == ERROR_SUCCESS, "open registry fixture parent");
        created = RegCreateKeyExW(user, key.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr,
                                  &isolated, &disposition) == ERROR_SUCCESS && disposition == REG_CREATED_NEW_KEY;
        Expect(created, "only use a fresh temporary registry root");
        Expect(RegCreateKeyExW(isolated, L"Software", 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr,
                               &software, nullptr) == ERROR_SUCCESS, "create volatile Software key");
        redirected = RegOverridePredefKey(HKEY_CURRENT_USER, isolated) == ERROR_SUCCESS;
        Expect(redirected, "redirect HKCU before invoking the real storage adapter");
        ResetChoice();
    }
    void ResetChoice() const {
        const auto status = RegDeleteTreeW(software, L"Lume");
        Expect(status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND, "reset only the isolated selection");
        HKEY lumeKey = nullptr;
        Expect(RegCreateKeyExW(software, L"Lume", 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr,
                               &lumeKey, nullptr) == ERROR_SUCCESS, "prepare volatile path settings");
        RegCloseKey(lumeKey);
    }
    ~IsolatedProfile() {
        if (redirected) RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        if (software) RegCloseKey(software);
        if (isolated) RegCloseKey(isolated);
        if (created) RegDeleteTreeW(user, key.c_str());
        if (user) RegCloseKey(user);
        if (changed) SetEnvironmentVariableW(L"LOCALAPPDATA", original.empty() ? nullptr : original.c_str());
    }
};

void DataDirectoryRegression(const fs::path& root, LocalSettingsFileStore& files, const IsolatedProfile& profile) {
    const auto program = root / "program", legacy = root / "appdata" / "Lume";
    const auto target = root / L"新位置", staging = root / L"新位置.moving";
    const auto write = [&](const fs::path& path, const std::string& value) {
        fs::create_directories(path.parent_path());
        Expect(files.Write(path.u8string(), value), "write isolated migration fixture");
    };
    const auto contains = [&](const fs::path& path, const std::string& value) {
        std::string actual;
        return files.Read(path.u8string(), actual) && actual == value;
    };
    std::string error, pending;
    const auto start = [&] { return ApplyPendingDataMoveFor(program.wstring(), error); };
    const auto choose = [&](const fs::path& path) { return SetDataDirectoryChoice(path.u8string(), pending); };
    write(legacy / "WebView2" / "cache", "browser");
    write(legacy / "shell-items" / "bin.lnk", "shortcut");
    const auto fresh = legacy / "Data";
    Expect(start() && error.empty() && GetUserDataRootPath() == fresh.u8string() && !fs::exists(program / "Data"),
           "browser caches and shortcuts alone are not a previous installation's data");
    Expect(GetWallpaperRootPathFor(program.wstring()) == (legacy / "Wallpapers").u8string(),
           "user data and wallpaper media have separate shared directories");
    write(fresh / "ui-preferences.json", "first user");
    Expect(ApplyPendingDataMoveFor((root / "debug-build").wstring(), error) && GetUserDataRootPath() == fresh.u8string() &&
           contains(fresh / "ui-preferences.json", "first user"), "installed and development builds use the same profile");
    const auto custom = root / "custom";
    write(custom / "Account" / "keep.txt", "unrelated");
    Expect(choose(custom).empty() && start() &&
           contains(custom / "Account" / "keep.txt", "unrelated"), "a move preserves unrelated files");
    Expect(choose(fresh).empty(), "request a return to the default folder");
    fs::rename(custom, root / "offline");
    Expect(!start() && error == "data-directory-unavailable" && PendingDataDirectory().empty() &&
           !fs::exists(custom) && !fs::exists(fresh / "ui-preferences.json"),
           "do not create or move an empty source while the configured drive is unavailable");
    fs::rename(root / "offline", custom);
    Expect(start() && GetUserDataRootPath() == custom.u8string() && choose(fresh).empty() && start() &&
           contains(fresh / "ui-preferences.json", "first user"), "the original profile returns when its drive is back");

    profile.ResetChoice();
    const auto second = root / "other-appdata";
    Expect(SetEnvironmentVariableW(L"LOCALAPPDATA", second.c_str()) && start() &&
           GetUserDataRootPath() == (second / "Lume" / "Data").u8string() && !files.Exists(GetUiPreferencesPath()),
           "another Windows profile starts with its own empty settings");
    profile.ResetChoice();
    Expect(SetEnvironmentVariableW(L"LOCALAPPDATA", legacy.parent_path().c_str()) != FALSE, "restore first profile");
    write(legacy / "media-position.cache", "media-time");
    write(legacy / "todo-data" / "local" / "todo-data.json.corrupt", "quarantine");
    write(legacy / "application-settings.json", "{}");
    write(legacy / "dock-preferences.json.bak", "backup");
    write(legacy / "countdown-preferences.json.instance-2.json", "second");
    write(legacy / "countdown-preferences.json.instance-2.json.event", "event");
    write(legacy / "todo-data" / "local" / "todo-data.json", "todos");
    write(legacy / "personal.json", "private");
    write(target / "keep.txt", "destination");
    write(target / ".lume-write-probe", "existing probe");
    write(staging / "keep.txt", "existing sibling");
    Expect(start() && GetUserDataRootPath() == legacy.u8string(), "upgrade keeps existing profile data");
    Expect(choose(target).empty() && pending == target.u8string() && PendingDataDirectory() == pending &&
           GetUserDataRootPath() == legacy.u8string() && !fs::exists(target / "application-settings.json"),
           "a nonempty Unicode folder is scheduled, not applied live");
    Expect(choose(legacy).empty() && pending.empty() && PendingDataDirectory().empty() && start() &&
           GetUserDataRootPath() == legacy.u8string(), "selecting the current folder cancels the planned move");
    Expect(choose(legacy / "child") == "data-directory-invalid" &&
           choose(legacy.parent_path()) == "data-directory-invalid" && PendingDataDirectory().empty(),
           "refuse both parent and child destinations");
    Expect(choose(target).empty() && start() && error.empty() && PendingDataDirectory().empty() &&
           GetApplicationSettingsPath() == (target / "application-settings.json").u8string(),
           "startup switches actual settings paths to the requested folder");
    Expect(contains(target / "application-settings.json", "{}") &&
           contains(target / "dock-preferences.json.bak", "backup") &&
           contains(target / "media-position.cache", "media-time") &&
           contains(target / "countdown-preferences.json.instance-2.json", "second") &&
           contains(target / "countdown-preferences.json.instance-2.json.event", "event") &&
           contains(target / "todo-data" / "local" / "todo-data.json", "todos") &&
           contains(target / "todo-data" / "local" / "todo-data.json.corrupt", "quarantine"),
           "settings, backups, widget instance sidecars and to-dos arrive together");
    Expect(contains(legacy / "WebView2" / "cache", "browser") &&
           contains(legacy / "shell-items" / "bin.lnk", "shortcut") && contains(legacy / "personal.json", "private") &&
           !fs::exists(target / "WebView2") && !fs::exists(target / "shell-items") && !fs::exists(target / "personal.json") &&
           contains(target / "keep.txt", "destination") && contains(target / ".lume-write-probe", "existing probe") &&
           contains(staging / "keep.txt", "existing sibling"), "leave unrelated files and fixed profile folders untouched");
    write(target / "application-settings.json", "{\"changed\":true}");
    Expect(start() && GetUserDataRootPath() == target.u8string() && choose(legacy).empty() && start() &&
           GetUserDataRootPath() == legacy.u8string() && contains(legacy / "application-settings.json", "{\"changed\":true}") &&
           contains(target / "keep.txt", "destination") && !fs::exists(legacy / "keep.txt"),
           "a later launch can move the updated settings back into the old nonempty profile");

    const auto collision = root / "collision";
    fs::create_directory(collision);
    Expect(choose(collision).empty(), "schedule an empty folder before it changes");
    write(collision / "application-settings.json", "foreign");
    Expect(!start() && error == "data-directory-conflict" && PendingDataDirectory().empty() &&
           GetUserDataRootPath() == legacy.u8string() && contains(collision / "application-settings.json", "foreign") &&
           contains(legacy / "application-settings.json", "{\"changed\":true}"), "recheck for destination collisions at startup");
    Expect(choose(collision) == "data-directory-conflict" && PendingDataDirectory().empty(),
           "selection rejects an already conflicting folder without scheduling a move");
    const auto blocked = root / "blocked-move";
    fs::create_directory(blocked);
    Expect(choose(blocked).empty(), "schedule the source-lock fixture");
    const auto locked = legacy / "todo-data" / "local" / "todo-data.json";
    const auto handle = CreateFileW(locked.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Expect(handle != INVALID_HANDLE_VALUE, "hold one source file exclusively");
    const bool moved = start();
    CloseHandle(handle);
    Expect(!moved && !error.empty() && PendingDataDirectory().empty() && GetUserDataRootPath() == legacy.u8string() &&
           contains(locked, "todos") && contains(legacy / "application-settings.json", "{\"changed\":true}") &&
           !fs::exists(blocked / "application-settings.json"), "a locked source leaves the working profile intact");
}

void Run(const fs::path& root) {
    fs::create_directory(root);
    const auto appData = root / "appdata";
    fs::create_directory(appData);
    IsolatedProfile isolated;
    isolated.Start(appData);
    const auto path = (root / "preferences.json").u8string();
    lume::platform::windows::LocalSettingsFileStore files;
    lume::settings::JsonSettingsCodec codec;
    lume::settings::SettingsStore store(files, codec);
    lume::settings::SettingsSnapshot value;
    for (const auto* style : {"mond", "insideDream", "welfare", "sevenSegment", "pixel", "simple", "largeDate"}) {
        value.clock.style = style;
        value.clock.enabled = !value.clock.enabled;
        Expect(store.Save(path, value), "repeated atomic saves succeed on a Unicode path");
        const auto loaded = store.Load(path);
        Expect(loaded.clock.style == style && loaded.clock.enabled == value.clock.enabled, "real persisted values reload");
    }
    std::string previous;
    Expect(files.Read(path, previous), "read saved preferences");
    Expect(!files.Rename(path + ".missing", path), "missing source rename fails");
    std::string retained;
    Expect(files.Read(path, retained) && retained == previous, "failed rename never deletes destination");
    retained="unchanged";
    Expect(!files.ReadBounded(path,previous.size()-1,retained)&&retained=="unchanged","bounded read rejects oversize without modifying output");
    Expect(files.ReadBounded(path,previous.size(),retained)&&retained==previous,"bounded read accepts exact limit on Unicode path");
    Expect(files.Write(path+".empty","")&&files.ReadBounded(path+".empty",0,retained)&&retained.empty(),"zero-byte files remain readable within zero limit");
    Expect(!files.Write({}, "value") && !files.Rename(path, {}) && !files.Exists({}),
           "empty configuration path cannot write into the working directory");
    const auto program = root / "program";
    std::filesystem::create_directories(program);
    const auto wallpaperRoot = GetWallpaperRootPathFor(program.wstring());
    const auto shared = appData / "Lume" / "Wallpapers";
    const auto installed = program / "Wallpapers";
    Expect(wallpaperRoot == shared.u8string() && fs::is_directory(shared) && !fs::exists(installed),
           "a fresh library is shared across builds for this Windows profile");
    fs::create_directories(installed);
    Expect(files.Write((installed / "library.json").u8string(), "old collection") &&
           GetWallpaperRootPathFor(program.wstring()) == installed.u8string(),
           "a library from an older installation stays accessible until a shared library exists");
    fs::create_directories(shared / "media");
    Expect(files.Write((shared / "library.json").u8string(), "{\"items\":[]}") &&
           files.Write((shared / "media" / "a.apk").u8string(), "media"), "prepare a shared collection");
    const auto debug = root / "debug-build";
    std::string media, old;
    Expect(GetWallpaperRootPathFor(program.wstring()) == shared.u8string() &&
           GetWallpaperRootPathFor(debug.wstring()) == shared.u8string() &&
           files.Read((shared / "media" / "a.apk").u8string(), media) && media == "media" &&
           files.Read((installed / "library.json").u8string(), old) && old == "old collection" &&
           !fs::exists(debug / "Wallpapers"), "launching another build never moves or replaces library data");
    const auto chosen = root / L"壁纸";
    Expect(GetWallpaperRootPathFor(program.wstring(), chosen.u8string()) == chosen.u8string(),
           "an explicit library choice wins over both defaults");
    DataDirectoryRegression(root, files, isolated);
    isolated.ResetChoice();
    const auto profile = root / "profile";
    std::filesystem::create_directories(profile);
    Expect(files.Write((profile / "Lume").u8string(), "occupied"), "prepare blocked preferences directory");
    Expect(SetEnvironmentVariableW(L"LOCALAPPDATA", profile.c_str()) != FALSE, "use the isolated blocked profile");
    std::string error;
    const auto newProgram = root / "new-program";
    Expect(ApplyPendingDataMoveFor(newProgram.wstring(), error) &&
           GetUiPreferencesPath() == (newProgram / "Data" / "ui-preferences.json").u8string(),
           "a blocked profile still allows the program-side data folder");
}
}

int main() try {
    const auto temp = fs::temp_directory_path();
    const auto fixture = temp / (L"lume-config-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                 std::to_wstring(GetTickCount64()));
    Expect(fs::create_directory(fixture), "use a fresh test directory");
    Run(fixture / L"中文");
    Expect(fs::equivalent(fixture.parent_path(), temp), "cleanup belongs to this test's temporary root");
    fs::remove_all(fixture);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
}
