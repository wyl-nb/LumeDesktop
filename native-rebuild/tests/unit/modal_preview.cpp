#include "platform/windows/webview_page_window.h"
#include <string>

int main(int argc, char** argv) {
    if (argc > 2 || (argc == 2 && std::string(argv[1]) != "update")) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    lume::platform::windows::WebViewPageWindow window;
    return window.Run(GetModuleHandleW(nullptr), [&](lume::ui::PageCommand command) {
        if (command != lume::ui::PageCommand::Ready) return std::wstring{};
        return std::wstring(LR"({"version":1,"type":"app-update-notice","kind":"incompatible","updateVersion":"1.1.7","error":"update-incompatible","manual":true})");
    }, true);
}
