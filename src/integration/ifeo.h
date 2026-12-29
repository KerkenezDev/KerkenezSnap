#pragma once

#include <string>
#include <windows.h>

namespace ksnap {

enum class IfeoTargetState {
    NotInstalled,
    InstalledForSelf,
    OtherDebugger,
};

struct IfeoStatus {
    IfeoTargetState screenClippingHost = IfeoTargetState::NotInstalled;
    IfeoTargetState snippingTool = IfeoTargetState::NotInstalled;
    std::wstring screenClippingHostDebugger;
    std::wstring snippingToolDebugger;

    // Windows 11 AppX protocol routing (ms-screenclip -> UserChoice ProgId).
    bool usesMsScreenClipAppX = false;
    bool protocolRegistered = false;
    bool protocolActiveDefault = false;
    std::wstring msScreenClipProgId;

    [[nodiscard]] bool isFullyInstalledForSelf() const noexcept {
        if (usesMsScreenClipAppX) {
            return protocolRegistered && protocolActiveDefault;
        }
        return screenClippingHost == IfeoTargetState::InstalledForSelf &&
               snippingTool == IfeoTargetState::InstalledForSelf;
    }

    [[nodiscard]] bool isAnyInstalledForSelf() const noexcept {
        return protocolRegistered ||
               screenClippingHost == IfeoTargetState::InstalledForSelf ||
               snippingTool == IfeoTargetState::InstalledForSelf;
    }
};

std::wstring GetCurrentExecutablePath();
bool IsProcessElevated();

// Read-only query under HKLM IFEO and HKCU ms-screenclip UserChoice/protocol registration.
IfeoStatus GetIfeoStatus();

// Per-user (zero-UAC) ms-screenclip protocol & Default Apps registration (Windows 11 primary path).
bool RegisterScreenClipProtocol(std::wstring* outError = nullptr, const std::wstring& exePathOverride = {});
bool UnregisterScreenClipProtocol(std::wstring* outError = nullptr);
bool OpenDefaultAppsForKerkenezSnap();

// Direct registry modifications (requires administrator elevation).
bool InstallIfeoDirect(std::wstring* outError = nullptr);
bool UninstallIfeoDirect(std::wstring* outError = nullptr);

// Runs direct if elevated, or invokes self via ShellExecuteEx("runas").
bool InstallIfeoElevated(HWND ownerHwnd = nullptr);
bool UninstallIfeoElevated(HWND ownerHwnd = nullptr);

// Creates or removes a Start Menu shortcut (%APPDATA%\Microsoft\Windows\Start Menu\Programs\Kerkenez\Kerkenez Snap.lnk),
// cleaning up any legacy top-level Programs\KerkenezSnap.lnk shortcut.
bool CreateUserShortcut(std::wstring* outShortcutPath = nullptr, const std::wstring& exePathOverride = {});
bool RemoveUserShortcut();

} // namespace ksnap
