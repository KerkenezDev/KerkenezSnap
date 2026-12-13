#pragma once

#include <string>

namespace ksnap {

struct InstallStatus {
    bool installed = false;
    std::wstring installLocation;
    std::wstring installedExe;
    std::wstring registeredVersion;
};

// Returns %LOCALAPPDATA%\KerkenezSnap (or KERKENEZ_SNAP_INSTALL_DIR if set for tests).
std::wstring GetDefaultInstallDirectory();

// Returns <installDir>\KerkenezSnap.exe.
std::wstring GetInstalledExecutablePath();

// Case-insensitive normalized path containment check used before deleting files on uninstall.
bool IsPathInsideDirectory(const std::wstring& path, const std::wstring& dir);

// Queries HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\KerkenezSnap.
InstallStatus GetInstallStatus();

// Installs KerkenezSnap per-user into %LOCALAPPDATA%\KerkenezSnap (no UAC), registers Windows
// Installed Apps / Apps & Features (--uninstall), creates Start Menu shortcut, and registers
// ms-screenclip protocol handler.
bool InstallPerUser(bool quiet, bool openDefaultApps, std::wstring* outMessage = nullptr);

// Cleanly uninstalls per-user registration, protocol hooks, legacy IFEO entries (if present),
// Start Menu shortcut, optional config directory, and %LOCALAPPDATA%\KerkenezSnap binary.
// Never deletes user Pictures/Videos or files outside the dedicated install directory.
bool UninstallPerUser(
    bool quiet,
    bool purgeConfig,
    bool interactiveGuiPrompt,
    std::wstring* outMessage = nullptr);

} // namespace ksnap
