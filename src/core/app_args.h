#pragma once

#include "core/config.h"

#include <optional>
#include <string>
#include <vector>

namespace ksnap {

struct LaunchOptions {
    enum class Action {
        Overlay,
        Install,
        Uninstall,
        Version,
        InstallIfeo,
        UninstallIfeo,
        IfeoStatus,
        CreateShortcut,
        CaptureFullscreen,
        CaptureClipboard,
        RecordTest,
        ResetIfeoPrompt,
        Help,
    };

    Action action = Action::Overlay;
    bool elevated = false;
    bool quiet = false;
    bool purgeConfig = false;
    bool launchedViaIfeo = false;
    bool launchedViaUri = false;
    bool ifeoRequestedRecord = false;
    bool ifeoRequestedTextExtract = false;
    bool startInRecordMode = false;
    bool startInTextExtractMode = false;
    int recordTestDurationMs = 1200;
    std::optional<CaptureMode> modeOverride;
    std::optional<ThemePreference> themeOverride;
    std::wstring outputPath;
    std::wstring launchUri;
    std::wstring ifeoOriginalTarget;
    std::vector<std::wstring> ifeoOriginalArgs;
};

LaunchOptions ParseLaunchOptions(const std::vector<std::wstring>& args);
LaunchOptions ParseLaunchOptionsFromCommandLine();

} // namespace ksnap
