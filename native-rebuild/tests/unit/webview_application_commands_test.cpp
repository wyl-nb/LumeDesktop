#include "platform/windows/webview_page_window.h"
#include "vendor/nlohmann/json.hpp"
#include <iostream>

namespace {
lume::platform::windows::WebViewPageWindow* active = nullptr;
bool timedOut = false;
void CALLBACK Deadline(HWND, UINT, UINT_PTR timer, DWORD) {
    KillTimer(nullptr, timer);
    timedOut = true;
    if (active) active->RequestClose();
}
}

int main() {
    using namespace lume;
    platform::windows::WebViewPageWindow window;
    active = &window;
    int settings = 0;
    bool valid = true;
    window.ConfigureApplicationCommands([&](std::wstring_view message) {
        const auto json = nlohmann::json::parse(message);
        const auto scope = json.value("scope", "");
        const auto action = json.value("action", "");
        if (scope == "app-settings" && action == "snapshot") return;
        valid = valid && scope == "app-settings";
        if (settings == 0)
            valid = valid && action == "language" && json.value("value", "") == "en";
        else
            valid = valid && action == "uiTheme" && json.value("value", "") == "ocean";
        if (++settings == 2) window.RequestClose();
    });
    const auto timer = SetTimer(nullptr, 0, 12000, Deadline);
    const auto result = window.Run(GetModuleHandleW(nullptr), [](ui::PageCommand) {
        return std::wstring{};
    }, true, LR"JS(
        chrome.webview.postMessage({version:1,scope:"app-settings",action:"language",value:"x".repeat(9000)});
        chrome.webview.postMessage({version:1,scope:"app-settings",action:"language",value:"en"});
        chrome.webview.postMessage({version:1,scope:"app-settings",action:"uiTheme",value:"ocean"});
    )JS");
    KillTimer(nullptr, timer);
    active = nullptr;
    if (result || timedOut || !valid || settings != 2) {
        std::cerr << "FAIL: trusted bounded application messages were not deferred exactly once\n";
        return 1;
    }
    std::cout << "PASS: real WebView2 dispatches bounded settings messages outside COM events\n";
    return 0;
}
