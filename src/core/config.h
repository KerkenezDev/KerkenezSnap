#pragma once

#include <string>

namespace ksnap {

enum class CaptureMode {
    Rectangle,
    Window,
    Freeform,
    FullScreen,
    ColorPicker,
};

enum class ThemePreference {
    System,
    Light,
    Dark,
};

struct AppConfig {
    int version = 1;
    std::wstring saveFolder; // Empty => <Pictures>\Screenshots
    std::wstring videoSaveFolder; // Empty => <Videos>\Captures
    std::wstring defaultFormat = L"png";
    std::wstring videoCodec = L"h264";
    CaptureMode lastMode = CaptureMode::Rectangle;
    ThemePreference theme = ThemePreference::System;
    bool copyToClipboard = true;
    bool autoSaveToDisk = false;
    bool instantCopyOnRelease = false;
    bool ifeoPromptDismissed = false;
    bool showDimensionBadge = true;
    bool showMagnifierOnResize = true;
    int recordingFps = 60;
    int recordingBitrateKbps = 8000;
    bool recordSystemAudio = true;
    bool recordMicrophone = false;
};

std::wstring CaptureModeToString(CaptureMode mode);
CaptureMode CaptureModeFromString(const std::wstring& str);
std::wstring ThemePreferenceToString(ThemePreference pref);
ThemePreference ThemePreferenceFromString(const std::wstring& str);

// Returns %APPDATA%\Kerkenez\snap (or KERKENEZ_SNAP_CONFIG_DIR override when set).
std::wstring GetConfigDirectory();
std::wstring GetConfigFilePath();

// Loads config from config.json, returning defaults if missing or invalid.
AppConfig LoadConfig();

// Saves config atomically via temp file + FlushFileBuffers + MoveFileExW.
bool SaveConfig(const AppConfig& config);

// Resolves effective screenshot output folder, creating it if needed when requested.
std::wstring ResolveSaveDirectory(const AppConfig& config, bool createIfMissing = false);

// Resolves effective video recording folder (<Videos>\Captures by default).
std::wstring ResolveVideoSaveDirectory(const AppConfig& config, bool createIfMissing = false);

// Helpers exposed for unit testing.
std::string SerializeConfigJson(const AppConfig& config);
bool ParseConfigJson(const std::string& jsonText, AppConfig& outConfig);

} // namespace ksnap
