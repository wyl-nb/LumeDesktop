#include "platform/windows/shell_activation.h"
#include "platform/windows/application_tray.h"
#include <iostream>
#include <string>

namespace {
bool passed = true;
void Check(bool value, const char* name) {
    if (!value) { passed = false; std::cerr << "FAIL: " << name << '\n'; }
}
}

int main() {
    using namespace lume::platform::windows;
    Check(MapTrayCommand(1).value_or(TrayAction::Exit) == TrayAction::Open,
        "tray open command");
    Check(MapTrayCommand(2).value_or(TrayAction::Open) == TrayAction::Exit,
        "tray exit command");
    Check(MapTrayCommand(3).value_or(TrayAction::Open) == TrayAction::ExportDiagnostics,
        "tray export diagnostics command");
    Check(!MapTrayCommand(4).has_value(), "unknown tray commands are ignored");
    Check(ParseShellLaunch({}).kind == ShellLaunchKind::Interactive, "empty launch opens manager");
    Check(ParseShellLaunch({L"--tray-only"}).kind == ShellLaunchKind::TrayOnly, "native startup remains hidden");
    Check(ParseShellLaunch({L"-tray-only"}).kind == ShellLaunchKind::TrayOnly, "legacy startup spelling");
    Check(ParseShellLaunch({L"--unexpected", L"argument"}).kind == ShellLaunchKind::Invalid, "unknown modes rejected");
    Check(ParseShellLaunch({L"--tray-only", L"extra"}).kind == ShellLaunchKind::Invalid, "ambiguous modes rejected");
    return passed ? 0 : 1;
}
