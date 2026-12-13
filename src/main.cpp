#include "capture/desktop_capture.h"
#include "capture/window_snap.h"
#include "core/app_args.h"
#include "core/config.h"
#include "core/timing.h"
#include "integration/ifeo.h"
#include "integration/installer.h"
#include "output/clipboard.h"
#include "output/image_export.h"
#include "overlay/overlay_session.h"
#include "overlay/theme.h"
#include "recording/recording_hud.h"
#include "recording/recording_utils.h"
#include "recording/screen_recorder.h"

#include <cstdio>
#include <objbase.h>
#include <string>
#include <windows.h>

#ifndef KSNAP_VERSION_STR
#define KSNAP_VERSION_STR L"0.1.1"
#endif

namespace {

class ScopedComInit {
public:
    ScopedComInit() noexcept {
        hr_ = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    }
    ~ScopedComInit() {
        if (SUCCEEDED(hr_)) {
            CoUninitialize();
        }
    }
private:
    HRESULT hr_ = E_FAIL;
};

bool AttachParentConsoleForCli() {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    const bool hasRedirectedOut = (hOut != nullptr && hOut != INVALID_HANDLE_VALUE && GetFileType(hOut) != FILE_TYPE_UNKNOWN);
    if (hasRedirectedOut) {
        return true;
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* fOut = nullptr;
        FILE* fErr = nullptr;
        freopen_s(&fOut, "CONOUT$", "w", stdout);
        freopen_s(&fErr, "CONOUT$", "w", stderr);
        return true;
    }
    return false;
}

const wchar_t* TargetStateLabel(ksnap::IfeoTargetState s) {
    switch (s) {
    case ksnap::IfeoTargetState::InstalledForSelf: return L"installed (KerkenezSnap)";
    case ksnap::IfeoTargetState::OtherDebugger: return L"other debugger";
    case ksnap::IfeoTargetState::NotInstalled: return L"not installed";
    }
    return L"unknown";
}

int HandleCliAction(const ksnap::LaunchOptions& opts) {
    using Action = ksnap::LaunchOptions::Action;

    if (opts.elevated) {
        if (opts.action == Action::InstallIfeo) {
            return ksnap::InstallIfeoDirect() ? 0 : 1;
        }
        if (opts.action == Action::UninstallIfeo) {
            return ksnap::UninstallIfeoDirect() ? 0 : 1;
        }
    }

    const bool hasConsole = AttachParentConsoleForCli();

    switch (opts.action) {
    case Action::Version:
        wprintf(L"KerkenezSnap %ls\n", KSNAP_VERSION_STR);
        return 0;

    case Action::Help:
        wprintf(
            L"KerkenezSnap %ls - Lightweight Zero-Daemon Screenshot Utility\n"
            L"Usage:\n"
            L"  KerkenezSnap.exe                       Launch interactive capture overlay\n"
            L"  KerkenezSnap.exe --mode <rect|window|freeform|fullscreen|colorpicker>\n"
            L"  KerkenezSnap.exe --record              Launch directly in screen recording mode\n"
            L"  KerkenezSnap.exe --text-extract        Launch directly in Text Extractor UI\n"
            L"  KerkenezSnap.exe --theme <system|light|dark>\n"
            L"  KerkenezSnap.exe --uri <ms-screenclip> Launch via Windows protocol URI\n"
            L"  KerkenezSnap.exe --capture-fullscreen [path.png]\n"
            L"  KerkenezSnap.exe --capture-clipboard\n"
            L"  KerkenezSnap.exe --record-test [out.mp4] [ms]\n"
            L"  KerkenezSnap.exe --install [--quiet]   Install per-user (Windows Installed Apps)\n"
            L"  KerkenezSnap.exe --uninstall [--quiet] [--purge-config]\n"
            L"  KerkenezSnap.exe --install-ifeo        Register Win+Shift+S/R/T & PrtScn integration\n"
            L"  KerkenezSnap.exe --uninstall-ifeo      Remove KerkenezSnap protocol & IFEO hooks\n"
            L"  KerkenezSnap.exe --ifeo-status         Print install, protocol & IFEO hook status\n"
            L"  KerkenezSnap.exe --create-shortcut     Create Start Menu shortcut\n"
            L"  KerkenezSnap.exe --reset-ifeo-prompt   Show shortcut setup card again\n"
            L"  KerkenezSnap.exe --version             Print version\n",
            KSNAP_VERSION_STR);
        return 0;

    case Action::Install: {
        std::wstring msg;
        const bool ok = ksnap::InstallPerUser(opts.quiet, !opts.quiet, &msg);
        if (hasConsole && !msg.empty()) {
            wprintf(L"%ls\n", msg.c_str());
        } else if (!opts.quiet && !msg.empty()) {
            MessageBoxW(nullptr, msg.c_str(), L"KerkenezSnap", MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONERROR));
        }
        return ok ? 0 : 1;
    }

    case Action::Uninstall: {
        std::wstring msg;
        const bool ok = ksnap::UninstallPerUser(opts.quiet, opts.purgeConfig, !hasConsole, &msg);
        if (hasConsole && !msg.empty()) {
            wprintf(L"%ls\n", msg.c_str());
        }
        return ok ? 0 : 1;
    }

    case Action::IfeoStatus: {
        const ksnap::InstallStatus inst = ksnap::GetInstallStatus();
        if (inst.installed) {
            wprintf(L"Installed Apps entry   : installed (%ls, v%ls)\n", inst.installLocation.c_str(), inst.registeredVersion.c_str());
        } else {
            wprintf(L"Installed Apps entry   : not installed (portable)\n");
        }
        const ksnap::IfeoStatus st = ksnap::GetIfeoStatus();
        wprintf(
            L"ms-screenclip protocol : %ls\n",
            st.protocolActiveDefault
                ? L"active default (KerkenezSnap)"
                : (st.protocolRegistered ? L"registered (not selected in Default Apps)" : L"not registered"));
        if (!st.msScreenClipProgId.empty()) {
            wprintf(L"  Current UserChoice   : %ls\n", st.msScreenClipProgId.c_str());
        }
        wprintf(L"ScreenClippingHost.exe : %ls\n", TargetStateLabel(st.screenClippingHost));
        if (!st.screenClippingHostDebugger.empty()) {
            wprintf(L"  Debugger             : %ls\n", st.screenClippingHostDebugger.c_str());
        }
        wprintf(L"SnippingTool.exe       : %ls\n", TargetStateLabel(st.snippingTool));
        if (!st.snippingToolDebugger.empty()) {
            wprintf(L"  Debugger             : %ls\n", st.snippingToolDebugger.c_str());
        }
        wprintf(L"Config path            : %ls\n", ksnap::GetConfigFilePath().c_str());
        const ksnap::OverlayTheme resolvedTheme = ksnap::ResolveOverlayTheme(ksnap::LoadConfig().theme);
        wprintf(L"Detected desktop theme : %ls\n", resolvedTheme.isLight ? L"light" : L"dark");
        return 0;
    }

    case Action::InstallIfeo: {
        std::wstring err;
        const bool regOk = ksnap::RegisterScreenClipProtocol(&err);
        if (!regOk) {
            wprintf(L"Failed to register ms-screenclip protocol: %ls\n", err.c_str());
            return 1;
        }
        const ksnap::IfeoStatus st = ksnap::GetIfeoStatus();
        if (st.usesMsScreenClipAppX) {
            if (st.protocolActiveDefault) {
                wprintf(L"KerkenezSnap is already the active default for ms-screenclip (Win+Shift+S / R / T).\n");
                return 0;
            }
            const bool opened = ksnap::OpenDefaultAppsForKerkenezSnap();
            wprintf(
                L"Registered KerkenezSnap for ms-screenclip & ms-screensketch in HKCU (no UAC required).\n"
                L"%lsSelect ms-screenclip -> KerkenezSnap in Windows Default Apps to intercept Win+Shift+S / R / T.\n",
                opened ? L"Opened Windows Default Apps -> KerkenezSnap. " : L"");
            return 0;
        }
        const bool ok = ksnap::InstallIfeoElevated();
        wprintf(ok ? L"IFEO hook installed for ScreenClippingHost.exe and SnippingTool.exe.\n"
                   : L"Failed or canceled IFEO installation.\n");
        return ok ? 0 : 1;
    }

    case Action::UninstallIfeo: {
        std::wstring err;
        bool ok = ksnap::UnregisterScreenClipProtocol(&err);
        const ksnap::IfeoStatus st = ksnap::GetIfeoStatus();
        if (st.screenClippingHost == ksnap::IfeoTargetState::InstalledForSelf ||
            st.snippingTool == ksnap::IfeoTargetState::InstalledForSelf) {
            ok = ksnap::UninstallIfeoElevated() && ok;
        }
        wprintf(ok ? L"KerkenezSnap protocol registration & IFEO hooks removed.\n"
                   : L"Failed or canceled hook removal.\n");
        return ok ? 0 : 1;
    }

    case Action::CreateShortcut: {
        std::wstring lnkPath;
        const bool ok = ksnap::CreateUserShortcut(&lnkPath);
        if (ok) {
            wprintf(L"Created shortcut: %ls\n", lnkPath.c_str());
            return 0;
        }
        wprintf(L"Failed to create Start Menu shortcut.\n");
        return 1;
    }

    case Action::ResetIfeoPrompt: {
        ksnap::AppConfig cfg = ksnap::LoadConfig();
        cfg.ifeoPromptDismissed = false;
        const bool ok = ksnap::SaveConfig(cfg);
        wprintf(ok ? L"Reset ifeoPromptDismissed=false.\n" : L"Failed to update config.\n");
        return ok ? 0 : 1;
    }

    case Action::CaptureFullscreen: {
        const ksnap::DesktopSnapshot snap = ksnap::CaptureDesktopSnapshot();
        if (snap.monitors.empty() || snap.virtualBounds.empty()) {
            wprintf(L"No monitors captured.\n");
            return 1;
        }
        const std::vector<uint8_t> bgra = snap.cropBgra(snap.virtualBounds);
        std::vector<uint8_t> png;
        if (!ksnap::EncodePngWic(bgra.data(), snap.virtualBounds.width(), snap.virtualBounds.height(), png)) {
            wprintf(L"PNG encoding failed.\n");
            return 1;
        }
        ksnap::AppConfig cfg = ksnap::LoadConfig();
        const std::wstring path = opts.outputPath.empty()
            ? ksnap::GenerateScreenshotPath(ksnap::ResolveSaveDirectory(cfg, true))
            : opts.outputPath;
        if (!ksnap::WriteFileFlushed(path, png)) {
            wprintf(L"Failed to write file: %ls\n", path.c_str());
            return 1;
        }
        wprintf(
            L"Captured %dx%d in %.2f ms -> %ls (%zu bytes)\n",
            snap.virtualBounds.width(),
            snap.virtualBounds.height(),
            snap.captureMs,
            path.c_str(),
            png.size());
        return 0;
    }

    case Action::CaptureClipboard: {
        const ksnap::DesktopSnapshot snap = ksnap::CaptureDesktopSnapshot();
        if (snap.monitors.empty() || snap.virtualBounds.empty()) {
            wprintf(L"No monitors captured.\n");
            return 1;
        }
        const std::vector<uint8_t> bgra = snap.cropBgra(snap.virtualBounds);
        std::vector<uint8_t> png;
        if (!ksnap::EncodePngWic(bgra.data(), snap.virtualBounds.width(), snap.virtualBounds.height(), png)) {
            wprintf(L"PNG encoding failed.\n");
            return 1;
        }
        if (!ksnap::CopyImageToClipboard(bgra.data(), snap.virtualBounds.width(), snap.virtualBounds.height(), png)) {
            wprintf(L"Clipboard copy failed.\n");
            return 1;
        }
        wprintf(
            L"Copied %dx%d to clipboard (PNG + CF_DIBV5, %zu bytes) in %.2f ms\n",
            snap.virtualBounds.width(),
            snap.virtualBounds.height(),
            png.size(),
            snap.captureMs);
        return 0;
    }

    case Action::RecordTest: {
        HMONITOR hmon = MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(hmon, &mi)) {
            wprintf(L"Failed to query primary monitor info.\n");
            return 1;
        }
        const ksnap::Rect monBounds = ksnap::Rect::fromWin32(mi.rcMonitor);
        const int reqW = (std::min)(641, monBounds.width());
        const int reqH = (std::min)(361, monBounds.height());

        ksnap::AppConfig cfg = ksnap::LoadConfig();
        ksnap::RecordingRequest req;
        req.monitor = hmon;
        req.monitorBounds = monBounds;
        req.cropVirtualRect = { monBounds.left, monBounds.top, monBounds.left + reqW, monBounds.top + reqH };
        req.outputPath = opts.outputPath.empty()
            ? ksnap::GenerateVideoPath(ksnap::ResolveVideoSaveDirectory(cfg, true))
            : opts.outputPath;
        req.fps = cfg.recordingFps;
        req.bitrateKbps = cfg.recordingBitrateKbps;
        req.preferHevc = (cfg.videoCodec == L"hevc" || cfg.videoCodec == L"HEVC");
        req.systemAudio = cfg.recordSystemAudio;
        req.microphone = false;

        ksnap::ScreenRecorder recorder;
        if (!recorder.start(req)) {
            wprintf(L"Failed to start recording: %ls\n", recorder.lastError().c_str());
            return 1;
        }

        const int totalMs = opts.recordTestDurationMs;
        if (totalMs >= 1000) {
            Sleep(static_cast<DWORD>(totalMs / 2));
            recorder.setPaused(true);
            Sleep(200);
            recorder.setPaused(false);
            Sleep(static_cast<DWORD>(totalMs - totalMs / 2));
        } else {
            Sleep(static_cast<DWORD>(totalMs));
        }

        const ksnap::RecordingOutcome rec = recorder.stop();
        LARGE_INTEGER fileSize{};
        if (HANDLE hf = CreateFileW(rec.outputPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            hf != INVALID_HANDLE_VALUE) {
            GetFileSizeEx(hf, &fileSize);
            CloseHandle(hf);
        }

        wprintf(
            L"RecordTest: success=%s codec=%ls gpu=%s size=%dx%d frames=%llu audioChunks=%llu bytes=%lld path=%ls\n",
            rec.success ? L"true" : L"false",
            rec.codecName.c_str(),
            rec.usedHardwareGpu ? L"true" : L"false",
            rec.width,
            rec.height,
            static_cast<unsigned long long>(rec.videoFrames),
            static_cast<unsigned long long>(rec.audioChunks),
            static_cast<long long>(fileSize.QuadPart),
            rec.outputPath.c_str());
        if (!rec.success && !rec.errorMessage.empty()) {
            wprintf(L"Error: %ls\n", rec.errorMessage.c_str());
        }
        return rec.success ? 0 : 1;
    }

    default:
        return 0;
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ScopedComInit comInit;

    const ksnap::LaunchOptions opts = ksnap::ParseLaunchOptionsFromCommandLine();
    if (opts.action != ksnap::LaunchOptions::Action::Overlay) {
        return HandleCliAction(opts);
    }

    HANDLE overlayMutex = CreateMutexW(nullptr, FALSE, L"Local\\KerkenezSnapOverlayActive");
    if (overlayMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(overlayMutex);
        return 0;
    }

    ksnap::Stopwatch coldStart;

    // Capture the frozen desktop and enumerate snap windows BEFORE creating any KerkenezSnap window.
    const ksnap::DesktopSnapshot snapshot = ksnap::CaptureDesktopSnapshot();
    if (snapshot.monitors.empty()) {
        return 1;
    }

    const std::vector<ksnap::WindowSnapTarget> snapWindows = ksnap::EnumerateSnapWindows(snapshot.virtualBounds);
    ksnap::AppConfig config = ksnap::LoadConfig();
    const bool ifeoInstalled = ksnap::GetIfeoStatus().isFullyInstalledForSelf();

    wchar_t timingBuf[128]{};
    swprintf_s(
        timingBuf,
        L"KerkenezSnap: snapshot %.2f ms, pre-overlay %.2f ms (%zu monitors)\n",
        snapshot.captureMs,
        coldStart.elapsedMs(),
        snapshot.monitors.size());
    OutputDebugStringW(timingBuf);

    ksnap::OverlaySession session(hInstance, snapshot, snapWindows, config, opts, ifeoInstalled);
    const ksnap::OverlayOutcome outcome = session.run();
    if (outcome.startRecording && outcome.recordMonitor != nullptr && !outcome.recordCropRect.empty()) {
        ksnap::RecordingRequest req;
        req.monitor = outcome.recordMonitor;
        req.monitorBounds = outcome.recordMonitorBounds;
        req.cropVirtualRect = outcome.recordCropRect;
        req.outputPath = ksnap::GenerateVideoPath(ksnap::ResolveVideoSaveDirectory(config, true));
        req.fps = config.recordingFps;
        req.bitrateKbps = config.recordingBitrateKbps;
        req.preferHevc = (config.videoCodec == L"hevc" || config.videoCodec == L"HEVC");
        req.systemAudio = config.recordSystemAudio;
        req.microphone = config.recordMicrophone;

        const ksnap::OverlayTheme theme = ksnap::ResolveOverlayTheme(opts.themeOverride.value_or(config.theme));
        ksnap::RunRecordingHudSession(hInstance, req, theme);
    }

    if (overlayMutex) {
        CloseHandle(overlayMutex);
    }

    return 0;
}
