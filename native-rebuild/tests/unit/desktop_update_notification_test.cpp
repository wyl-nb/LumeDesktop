#include "apps/shell/desktop_application.h"
#include <atomic>
#include <filesystem>
#include <iostream>
#include <utility>

namespace {
using namespace lume;
bool passed = true;
void Check(bool value, const char* message) {
    if (!value) { passed = false; std::cerr << "FAIL: " << message << '\n'; }
}
struct File final : application_settings::IPreferencesFile {
    application_settings::FileRead value;
    int writes = 0;
    application_settings::FileRead Read() override { return value; }
    bool WriteAtomically(const std::string& bytes) override {
        ++writes; value = {application_settings::ReadStatus::Loaded, bytes}; return true;
    }
};
struct Startup final : application_settings::IStartupRegistration {
    bool Read(application_settings::StartupEntry& entry) override { entry = {}; return true; }
    bool Write(const application_settings::StartupEntry&) override { Check(false, "no real startup writes"); return false; }
};
struct Transport final : application_settings::IUpdateTransport {
    std::atomic<int> calls{0};
    application_settings::ManifestResponse Fetch(const application_settings::Cancellation&) override {
        ++calls; return {R"({"version":"1.2.0"})", {}};
    }
};
shell::DesktopApplication* active = nullptr;
ULONGLONG deadline = 0;
void CALLBACK Poll(HWND, UINT, UINT_PTR, DWORD) {
    if (!active) return;
    Check(!active->ManagerHandle(), "background checks never create or restore the manager");
    Check(!FindWindowW(L"LumeNativeUpdateNotice", nullptr), "background checks never create native update popups");
    if (GetTickCount64() >= deadline) active->Exit();
}
void Verify(const std::filesystem::path& root) {
    shell::DesktopApplicationOptions options;
    options.verification = true; options.startHidden = true;
    options.clockPreferencesPath = (root / "clock.json").u8string();
    options.calendarPreferencesPath = (root / "calendar.json").u8string();
    options.performancePreferencesPath = (root / "performance.json").u8string();
    options.almanacPreferencesPath = (root / "almanac.json").u8string();
    options.weatherPreferencesPath = (root / "weather.json").u8string();
    options.organizerPreferencesPath = (root / "organizer.json").u8string();
    options.taskbarPaths.stateFile = (root / "taskbar.json").u8string();
    options.minimizePreferencesPath = (root / "minimize.json").u8string();
    options.wallpaperOptions.root = (root / "wallpapers").u8string();
    auto settings = std::make_shared<File>();
    settings->value = {application_settings::ReadStatus::Loaded,
        application_settings::EncodePreferences({"en", false, false})};
    auto transport = std::make_shared<Transport>();
    options.applicationSettings.testPorts = {settings, std::make_shared<Startup>(), transport, L"C:\\Lume\\LumeShell.exe"};
    bool checking = false;
    options.onMessage = [&](const std::wstring& text) {
        if (text.find(L"\"status\":\"checking\"") != text.npos) checking = true;
        if (text.find(L"\"type\":\"app-update-notice\"") != text.npos) {
            Check(false, "automatic result must not be posted as a modal notice");
        }
    };
    int result = 1;
    {
        shell::DesktopApplication app(GetModuleHandleW(nullptr), std::move(options));
        active = &app;
        deadline = GetTickCount64() + 950;
        const auto timer = SetTimer(nullptr, 0, 25, Poll);
        Check(timer != 0, "isolated lifecycle timer created");
        result = app.Run();
        KillTimer(nullptr, timer); active = nullptr;
    }
    Check(result == 0 && !checking && transport->calls == 0,
        "startup never schedules an update check, even with an available transport");
    MSG quit{}; Check(!PeekMessageW(&quit, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE), "composition consumes its own quit");
}
}
int main(int argc, char** argv) {
    Check(argc == 2, "explicit isolated output directory required");
    if (argc == 2) {
        const auto root = std::filesystem::u8path(argv[1]) / std::to_string(GetCurrentProcessId());
        std::filesystem::create_directories(root);
        Verify(root);
    }
    if (passed) std::cout << "PASS startup without scheduled update checks or alerts\n";
    return passed ? 0 : 1;
}
