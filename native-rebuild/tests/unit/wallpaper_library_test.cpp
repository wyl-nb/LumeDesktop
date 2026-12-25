#include "core/wallpaper/library.h"
#include "vendor/nlohmann/json.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {
using namespace lume::wallpaper;
using Json = nlohmann::json;
void Expect(bool value, const char* reason) {
    if (!value) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}
void LibraryLifecycle(const std::filesystem::path& base) {
    const auto root = base / "library";
    const auto source = base / std::filesystem::u8path(u8"我的视频.mp4");
    { std::ofstream out(source, std::ios::binary); out << "abc"; }
    Library library(root.u8string());
    Expect(library.Load().ok && library.Items().empty(), "empty library is valid");
    std::atomic<bool> cancelled{true};
    const auto cancelledImport = library.ImportLocal(source.u8string(), &cancelled);
    Expect(!cancelledImport.ok && cancelledImport.error == "WALLPAPER_CANCELLED" &&
        library.Items().empty(), "cancelled local import cannot copy or register");
    const auto imported = library.ImportLocal(source.u8string());
    Expect(imported.ok && !imported.id.empty(), "import UTF8 path");
    Expect(std::filesystem::exists(source), "import preserves source");
    Expect(library.Items().size() == 1 && library.Find(imported.id)->imported,
        "import registers a local entry");
    auto playable = library.ResolvePlayablePath(imported.id);
    Expect(playable.ok && playable.path == imported.path, "local import resolves owned file");
    Library restored(root.u8string());
    Expect(restored.Load().ok && restored.Items().size() == 1, "library reload restores media");
    Expect(restored.ResolvePlayablePath(imported.id).ok, "restored local entry resolves");
    const auto manifest = root / "library.json";
    const auto original = [&] { std::ifstream in(manifest); return std::string(
        std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); }();
    { std::ofstream out(manifest); out << "{\"version\":999,\"items\":[]}"; }
    Expect(!restored.Load().ok && restored.Items().size() == 1,
        "unknown version leaves current snapshot intact");
    Expect(!restored.Save().ok, "saving refuses to replace an unknown-version manifest");
    { std::ofstream out(manifest); out << "{\"version\":1,\"items\":[{\"malformed\":true}]}"; }
    Expect(!restored.Save().ok, "saving refuses semantically corrupt existing manifest");
    auto invalid = Json::parse(original);
    invalid["version"] = 1.5;
    { std::ofstream out(manifest); out << invalid.dump(); }
    Expect(!restored.Load().ok && restored.Items().size() == 1,
        "fractional versions cannot be coerced into the supported library schema");
    invalid = Json::parse(original);
    auto alias = invalid["items"][0];
    alias["item"]["id"] = "different-id";
    invalid["items"].push_back(alias);
    { std::ofstream out(manifest); out << invalid.dump(); }
    Expect(!restored.Load().ok && restored.Items().size() == 1,
        "two library entries cannot own the same removable media file");
    invalid["items"][1]["file"] = "different-file.mp4";
    auto collidingId = imported.id;
    std::transform(collidingId.begin(), collidingId.end(), collidingId.begin(),
        [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
    invalid["items"][1]["item"]["id"] = collidingId;
    { std::ofstream out(manifest); out << invalid.dump(); }
    Expect(!restored.Load().ok && restored.Items().size() == 1,
        "restored library IDs also reject Windows case aliases");
    { std::ofstream out(manifest); out << original; }
    std::filesystem::remove(std::filesystem::u8path(imported.path));
    Expect(restored.Load().ok && restored.Items().size() == 1 &&
        !restored.ResolvePlayablePath(imported.id).ok,
        "a missing media file does not discard unrelated library metadata");
    Expect(restored.Remove(imported.id).ok && restored.Items().empty(), "remove owned entry");
    Expect(std::filesystem::exists(source), "remove never deletes original import source");
    Expect(!restored.ResolvePlayablePath(imported.id).ok, "removed entry is not playable");
}
std::string FileText(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
void WriteText(const std::filesystem::path& path, const std::string& value) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << value;
    Expect(bool(output), "write recovery fixture");
}
void LibraryBackupRecovery(const std::filesystem::path& base) {
    const auto root = base / "recovery";
    const auto source = base / "recovery-source.mp4";
    WriteText(source, "abc");
    Library initial(root.u8string());
    const auto imported = initial.ImportLocal(source.u8string());
    Expect(imported.ok && initial.Save().ok, "create valid primary and backup fixture");
    const auto primary = root / "library.json";
    const auto backup = root / "library.json.bak";
    const auto valid = FileText(primary);
    Expect(FileText(backup) == valid, "backup begins as a validated library snapshot");
    for (const auto& corrupt : {std::string("{"),
             std::string("{\"version\":1,\"items\":[{\"malformed\":true}]}")}) {
        WriteText(primary, corrupt);
        Library restored(root.u8string());
        Expect(restored.Load().ok && restored.Recovered() && restored.Items().size() == 1 &&
            restored.Find(imported.id).has_value(), "damaged primary recovers the valid backup");
        Expect(FileText(primary) == corrupt && FileText(backup) == valid,
            "recovery load is read-only and preserves both manifest files");
        Expect(restored.Save().ok && !restored.Recovered(),
            "recovered library can atomically restore a healthy primary");
        Expect(FileText(backup) == valid, "repair never replaces the valid backup with corrupt primary bytes");
        Library verified(root.u8string());
        Expect(verified.Load().ok && !verified.Recovered() && verified.Find(imported.id).has_value(),
            "repaired primary validates on a fresh load");
    }
    std::filesystem::remove(primary);
    Library missing(root.u8string());
    Expect(missing.Load().ok && missing.Recovered() && missing.Find(imported.id).has_value(),
        "missing primary recovers metadata from a valid backup");
    Expect(missing.Save().ok && !missing.Recovered() && FileText(backup) == valid,
        "missing-primary repair preserves the good backup");
    const auto unsupported = "{\"version\":999,\"items\":[]}";
    WriteText(primary, "{");
    Library blocked(root.u8string());
    Expect(blocked.Load().ok && blocked.Recovered(), "prepare recovered state before an external schema change");
    WriteText(primary, unsupported);
    Expect(!blocked.Load().ok && blocked.Items().size() == 1 &&
        !blocked.Save().ok && FileText(primary) == unsupported && FileText(backup) == valid,
        "explicit unknown primary schema never downgrades even after prior recovery");
    WriteText(primary, "{");
    WriteText(backup, "{");
    Library broken(root.u8string());
    Expect(!broken.Load().ok && !broken.Recovered() && broken.Items().empty(),
        "two damaged manifests cannot be reported as successful recovery");
    WriteText(backup, valid);
    Expect(blocked.Load().ok && blocked.Recovered(), "restore valid backup for save failure checks");
    WriteText(backup, "{");
    Expect(!blocked.Save().ok && blocked.Recovered() && FileText(primary) == "{",
        "a backup that becomes corrupt after recovery blocks repair without claiming success");
    WriteText(backup, valid);
#ifdef _WIN32
    const auto locked = CreateFileW(primary.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Expect(locked != INVALID_HANDLE_VALUE, "lock primary against replacement");
    const auto refused = blocked.Save();
    CloseHandle(locked);
    Expect(!refused.ok && blocked.Recovered() && FileText(primary) == "{" &&
        FileText(backup) == valid, "failed atomic repair leaves the backup and recovered state intact");
    for (const auto& entry : std::filesystem::directory_iterator(root))
        Expect(entry.path().extension() != ".tmp", "failed repair cleans its owned temporary files");
#endif
    Expect(blocked.Save().ok && !blocked.Recovered(), "repair succeeds after the replacement obstruction is removed");
}
}
int main() {
    const auto fixtureRoot = std::filesystem::absolute(std::filesystem::current_path() / "build-artifacts" / "fixtures");
    const auto base = fixtureRoot /
        ("lume-wallpaper-library-test-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(base);
    LibraryLifecycle(base);
    LibraryBackupRecovery(base);
    // Only this test's uniquely created temporary directory is removed.
    Expect(std::filesystem::weakly_canonical(base).parent_path() ==
        std::filesystem::weakly_canonical(fixtureRoot), "fixture cleanup remains in explicitly owned directory");
    std::filesystem::remove_all(base);
    std::cout << "wallpaper library tests passed\n";
}
