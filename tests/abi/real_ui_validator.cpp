// Test-only bridge to the real pinned Pulse validator. Not shipped in extensions.
#include "src/app/extensions/native/ui_model.h"
#include <cstdio>

extern "C" int pulse_validate_real_ui(const PulseUiModelTree* tree) {
    pulse::extensions::UiTree result;
    std::set<std::string> commands;
    std::string error;
    const auto status = pulse::extensions::native::ConvertUiModel(tree, result, commands, error);
    if (status != PULSE_OK) {
        std::fprintf(stderr, "Real Pulse UI validator rejected tree: status=%d %s\n",
                     static_cast<int>(status), error.c_str());
        return 0;
    }
    return 1;
}
