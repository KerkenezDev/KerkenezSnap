#include "core/app_args.h"

#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdlib>
#include <cwctype>

namespace ksnap {
namespace {

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return s;
}

bool ContainsCaseInsensitive(const std::wstring& haystack, const std::wstring& needle) {
    return ToLower(haystack).find(ToLower(needle)) != std::wstring::npos;
}

bool StartsWithCaseInsensitive(const std::wstring& s, const std::wstring& prefix) {
    return s.size() >= prefix.size() && ToLower(s.substr(0, prefix.size())) == ToLower(prefix);
}

void ApplyScreenClipUriHints(const std::wstring& uri, LaunchOptions& opts) {
    opts.launchedViaUri = true;
    opts.launchUri = uri;

    const std::wstring lower = ToLower(uri);
    if (lower.find(L"text") != std::wstring::npos ||
        lower.find(L"ocr") != std::wstring::npos ||
        lower.find(L"extract") != std::wstring::npos) {
        opts.ifeoRequestedTextExtract = true;
        opts.startInTextExtractMode = true;
    } else if (lower.find(L"video") != std::wstring::npos ||
               lower.find(L"record") != std::wstring::npos) {
        opts.ifeoRequestedRecord = true;
        opts.startInRecordMode = true;
    }

    if (lower.find(L"clippingmode=window") != std::wstring::npos) {
        opts.modeOverride = CaptureMode::Window;
    } else if (lower.find(L"clippingmode=fullscreen") != std::wstring::npos) {
        opts.modeOverride = CaptureMode::FullScreen;
    } else if (lower.find(L"clippingmode=freeform") != std::wstring::npos) {
        opts.modeOverride = CaptureMode::Freeform;
    } else if (lower.find(L"clippingmode=rectangle") != std::wstring::npos) {
        opts.modeOverride = CaptureMode::Rectangle;
    }
}

} // namespace

LaunchOptions ParseLaunchOptions(const std::vector<std::wstring>& args) {
    LaunchOptions opts;

    // args[0] is normally executable path; handle both full argv and pre-trimmed spans safely.
    size_t i = 0;
    if (!args.empty() && !args[0].empty() && args[0][0] != L'-') {
        i = 1;
    }

    for (; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        const std::wstring lower = ToLower(a);

        if (lower == L"--ifeo-launch") {
            opts.launchedViaIfeo = true;
            if (i + 1 < args.size()) {
                opts.ifeoOriginalTarget = args[i + 1];
                for (size_t j = i + 2; j < args.size(); ++j) {
                    opts.ifeoOriginalArgs.push_back(args[j]);
                    if (ContainsCaseInsensitive(args[j], L"record") ||
                        ContainsCaseInsensitive(args[j], L"video") ||
                        ContainsCaseInsensitive(args[j], L"ms-screenclip://?action=record")) {
                        opts.ifeoRequestedRecord = true;
                        opts.startInRecordMode = true;
                    } else if (ContainsCaseInsensitive(args[j], L"text") ||
                               ContainsCaseInsensitive(args[j], L"ocr") ||
                               ContainsCaseInsensitive(args[j], L"extract") ||
                               ContainsCaseInsensitive(args[j], L"ms-screenclip://?action=text")) {
                        opts.ifeoRequestedTextExtract = true;
                        opts.startInTextExtractMode = true;
                    }
                }
            }
            break; // Ignore remaining IFEO-forwarded arguments from Windows.
        } else if (lower == L"--install") {
            opts.action = LaunchOptions::Action::Install;
        } else if (lower == L"--uninstall") {
            opts.action = LaunchOptions::Action::Uninstall;
        } else if (lower == L"--quiet" || lower == L"-q") {
            opts.quiet = true;
        } else if (lower == L"--purge-config") {
            opts.purgeConfig = true;
        } else if (lower == L"--version" || lower == L"-v") {
            opts.action = LaunchOptions::Action::Version;
        } else if (lower == L"--install-ifeo") {
            opts.action = LaunchOptions::Action::InstallIfeo;
        } else if (lower == L"--uninstall-ifeo") {
            opts.action = LaunchOptions::Action::UninstallIfeo;
        } else if (lower == L"--ifeo-status") {
            opts.action = LaunchOptions::Action::IfeoStatus;
        } else if (lower == L"--create-shortcut") {
            opts.action = LaunchOptions::Action::CreateShortcut;
        } else if (lower == L"--reset-ifeo-prompt") {
            opts.action = LaunchOptions::Action::ResetIfeoPrompt;
        } else if (lower == L"--elevated") {
            opts.elevated = true;
        } else if (lower == L"--capture-clipboard") {
            opts.action = LaunchOptions::Action::CaptureClipboard;
        } else if (lower == L"--capture-fullscreen") {
            opts.action = LaunchOptions::Action::CaptureFullscreen;
            if (i + 1 < args.size() && !args[i + 1].empty() && args[i + 1][0] != L'-') {
                opts.outputPath = args[++i];
            }
        } else if (lower == L"--uri") {
            if (i + 1 < args.size()) {
                ApplyScreenClipUriHints(args[++i], opts);
            } else {
                opts.launchedViaUri = true;
            }
        } else if (StartsWithCaseInsensitive(a, L"ms-screenclip:") || StartsWithCaseInsensitive(a, L"ms-screensketch:")) {
            ApplyScreenClipUriHints(a, opts);
        } else if (lower == L"--record") {
            opts.startInRecordMode = true;
        } else if (lower == L"--text-extract") {
            opts.startInTextExtractMode = true;
        } else if (lower == L"--record-test") {
            opts.action = LaunchOptions::Action::RecordTest;
            if (i + 1 < args.size() && !args[i + 1].empty() && args[i + 1][0] != L'-') {
                opts.outputPath = args[++i];
            }
            if (i + 1 < args.size() && !args[i + 1].empty() && std::iswdigit(args[i + 1][0])) {
                const int parsed = std::wcstol(args[++i].c_str(), nullptr, 10);
                if (parsed >= 200 && parsed <= 30000) {
                    opts.recordTestDurationMs = parsed;
                }
            }
        } else if (lower == L"--mode") {
            if (i + 1 < args.size()) {
                opts.modeOverride = CaptureModeFromString(ToLower(args[++i]));
            }
        } else if (lower == L"--theme") {
            if (i + 1 < args.size()) {
                opts.themeOverride = ThemePreferenceFromString(ToLower(args[++i]));
            }
        } else if (lower == L"--help" || lower == L"-h" || lower == L"/?") {
            opts.action = LaunchOptions::Action::Help;
        }
    }

    return opts;
}

LaunchOptions ParseLaunchOptionsFromCommandLine() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    if (argv) {
        args.reserve(static_cast<size_t>(argc));
        for (int i = 0; i < argc; ++i) {
            args.emplace_back(argv[i]);
        }
        LocalFree(argv);
    }
    LaunchOptions opts = ParseLaunchOptions(args);
    if ((opts.launchedViaIfeo || opts.launchedViaUri) && !opts.startInRecordMode && !opts.startInTextExtractMode) {
        if ((GetAsyncKeyState('T') & 0x8000) != 0) {
            opts.ifeoRequestedTextExtract = true;
            opts.startInTextExtractMode = true;
        } else if ((GetAsyncKeyState('R') & 0x8000) != 0) {
            opts.ifeoRequestedRecord = true;
            opts.startInRecordMode = true;
        }
    }
    return opts;
}

} // namespace ksnap
