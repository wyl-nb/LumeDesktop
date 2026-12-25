#include "platform/windows/application_settings/application_settings_ports.h"
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2 || std::string(argv[1]) != "--public-readonly") return 2;
    namespace settings = lume::application_settings;
    try {
        settings::Cancellation updateCancellation;
        const auto manifest = lume::platform::windows::CreateApplicationUpdateTransport(false)->Fetch(updateCancellation);
        if (!manifest.error.empty()) {
            std::cerr << "FAIL: update manifest " << manifest.error << '\n';
            return 1;
        }
        const auto update = settings::EvaluateManifest(manifest.body);
        if (update.update.status != "current" && update.update.status != "incompatible") return 1;
        std::cout << "PASS: native HTTPS public update manifest version=" << update.update.version
                  << " policy=" << update.update.status << " error=" << update.error << '\n';
        return 0;
    } catch (...) {
        std::cerr << "FAIL: unexpected public endpoint response\n";
        return 1;
    }
}
