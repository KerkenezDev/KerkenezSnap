#include "integration/installer.h"

#include "core/config.h"
#include "integration/ifeo.h"

#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>

#ifndef KSNAP_VERSION_STR
#define KSNAP_VERSION_STR L"0.1.1"
#endif

namespace ksnap {
namespace {

constexpr const wchar_t* kUninstallSubKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\KerkenezSnap";
constexpr const wchar_t* kProjectUrl = L"https://github.com/KerkenezDev/KerkenezSnap";

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return s;
}

std::wstring NormalizeLexicalPath(const std::wstring& p) {
    if (p.empty()) return {};
    std::error_code ec;
    std::filesystem::path norm = std::filesystem::path(p).lexically_normal();
    std::wstring s = norm.wstring();
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) {
        s.pop_back();
    }
    return ToLower(std::move(s));
}

bool PathsEqualCaseInsensitive(const std::wstring& a, const std::wstring& b) {
    const std::wstring na = NormalizeLexicalPath(a);
    const std::wstring nb = NormalizeLexicalPath(b);
    return !na.empty() && na == nb;
}

bool WriteRegStringValue(HKEY hKey, const wchar_t* name, const std::wstring& val) {
    const DWORD byteLen = static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t));
    return RegSetValueExW(hKey, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val.c_str()), byteLen) == ERROR_SUCCESS;
}

bool WriteRegDwordValue(HKEY hKey, const wchar_t* name, DWORD val) {
    return RegSetValueExW(hKey, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val)) == ERROR_SUCCESS;
}

bool ReadRegStringValue(HKEY hKey, const wchar_t* name, std::wstring& outVal) {
    outVal.clear();
    DWORD type = 0;
    DWORD cb = 0;
    if (RegQueryValueExW(hKey, name, nullptr, &type, nullptr, &cb) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ) || cb < sizeof(wchar_t)) {
        return false;
    }
    std::wstring buf(cb / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &cb) != ERROR_SUCCESS) {
        return false;
    }
    while (!buf.empty() && buf.back() == L'\0') {
        buf.pop_back();
    }
    outVal = std::move(buf);
    return !outVal.empty();
}

std::wstring FormatTodayInstallDate() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[16]{};
    swprintf_s(buf, L"%04u%02u%02u", st.wYear, st.wMonth, st.wDay);
    return buf;
}

bool SpawnDeferredSelfDelete(const std::wstring& exePath, const std::wstring& installDir) {
    // Wait briefly so the current process exits cleanly before deleting its own binary and empty folder.
    std::wstring cmdLine =
        L"cmd.exe /d /c \"ping 127.0.0.1 -n 2 >nul & del /f /q \"" + exePath +
        L"\" & rmdir \"" + installDir + L"\"\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(
            nullptr,
            cmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW | DETACHED_PROCESS,
            nullptr,
            nullptr,
            &si,
            &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace

std::wstring GetDefaultInstallDirectory() {
    wchar_t envBuf[MAX_PATH]{};
    const DWORD envLen = GetEnvironmentVariableW(L"KERKENEZ_SNAP_INSTALL_DIR", envBuf, MAX_PATH);
    if (envLen > 0 && envLen < MAX_PATH) {
        return std::wstring(envBuf, envLen);
    }

    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData)) || !localAppData) {
        return {};
    }
    std::wstring dir = localAppData;
    CoTaskMemFree(localAppData);
    if (!dir.empty() && dir.back() != L'\\') {
        dir.push_back(L'\\');
    }
    dir += L"KerkenezSnap";
    return dir;
}

std::wstring GetInstalledExecutablePath() {
    const std::wstring dir = GetDefaultInstallDirectory();
    if (dir.empty()) return {};
    return dir + L"\\KerkenezSnap.exe";
}

bool IsPathInsideDirectory(const std::wstring& path, const std::wstring& dir) {
    const std::wstring normPath = NormalizeLexicalPath(path);
    const std::wstring normDir = NormalizeLexicalPath(dir);
    if (normPath.empty() || normDir.empty() || normPath.size() <= normDir.size()) {
        return false;
    }
    if (normPath.compare(0, normDir.size(), normDir) != 0) {
        return false;
    }
    const wchar_t sep = normPath[normDir.size()];
    return sep == L'\\' || sep == L'/';
}

InstallStatus GetInstallStatus() {
    InstallStatus st;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kUninstallSubKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return st;
    }
    st.installed = true;
    ReadRegStringValue(hKey, L"InstallLocation", st.installLocation);
    ReadRegStringValue(hKey, L"DisplayVersion", st.registeredVersion);
    RegCloseKey(hKey);

    if (!st.installLocation.empty()) {
        st.installedExe = st.installLocation;
        if (st.installedExe.back() != L'\\' && st.installedExe.back() != L'/') {
            st.installedExe.push_back(L'\\');
        }
        st.installedExe += L"KerkenezSnap.exe";
    } else {
        st.installedExe = GetInstalledExecutablePath();
    }
    return st;
}

bool InstallPerUser(bool quiet, bool openDefaultApps, std::wstring* outMessage) {
    const std::wstring sourceExe = GetCurrentExecutablePath();
    const std::wstring installDir = GetDefaultInstallDirectory();
    const std::wstring targetExe = GetInstalledExecutablePath();

    if (sourceExe.empty() || installDir.empty() || targetExe.empty()) {
        if (outMessage) *outMessage = L"Failed to resolve installation paths.";
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(installDir, ec);
    if (ec) {
        if (outMessage) *outMessage = L"Failed to create install directory: " + installDir;
        return false;
    }

    if (!PathsEqualCaseInsensitive(sourceExe, targetExe)) {
        if (!CopyFileW(sourceExe.c_str(), targetExe.c_str(), FALSE)) {
            if (outMessage) *outMessage = L"Failed to copy KerkenezSnap.exe to " + installDir;
            return false;
        }
    }

    DWORD sizeKb = 640;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(targetExe.c_str(), GetFileExInfoStandard, &fad)) {
        const uint64_t bytes = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        sizeKb = static_cast<DWORD>((std::max<uint64_t>)(1ULL, (bytes + 1023ULL) / 1024ULL));
    }

    HKEY hKey = nullptr;
    if (RegCreateKeyExW(
            HKEY_CURRENT_USER,
            kUninstallSubKey,
            0,
            nullptr,
            REG_OPTION_NON_VOLATILE,
            KEY_WRITE,
            nullptr,
            &hKey,
            nullptr) != ERROR_SUCCESS) {
        if (outMessage) *outMessage = L"Failed to register KerkenezSnap in Windows Installed Apps.";
        return false;
    }

    const std::wstring iconSpec = L"\"" + targetExe + L"\",0";
    const std::wstring uninstallCmd = L"\"" + targetExe + L"\" --uninstall";
    const std::wstring quietUninstallCmd = L"\"" + targetExe + L"\" --uninstall --quiet";

    bool regOk = true;
    regOk = regOk && WriteRegStringValue(hKey, L"DisplayName", L"KerkenezSnap");
    regOk = regOk && WriteRegStringValue(hKey, L"DisplayVersion", KSNAP_VERSION_STR);
    regOk = regOk && WriteRegStringValue(hKey, L"Publisher", L"Kerkenez");
    regOk = regOk && WriteRegStringValue(hKey, L"DisplayIcon", iconSpec);
    regOk = regOk && WriteRegStringValue(hKey, L"InstallLocation", installDir);
    regOk = regOk && WriteRegStringValue(hKey, L"UninstallString", uninstallCmd);
    regOk = regOk && WriteRegStringValue(hKey, L"QuietUninstallString", quietUninstallCmd);
    regOk = regOk && WriteRegStringValue(hKey, L"URLInfoAbout", kProjectUrl);
    regOk = regOk && WriteRegStringValue(hKey, L"InstallDate", FormatTodayInstallDate());
    regOk = regOk && WriteRegDwordValue(hKey, L"EstimatedSize", sizeKb);
    regOk = regOk && WriteRegDwordValue(hKey, L"NoModify", 1);
    regOk = regOk && WriteRegDwordValue(hKey, L"NoRepair", 1);
    RegCloseKey(hKey);

    if (!regOk) {
        if (outMessage) *outMessage = L"Failed to write all Installed Apps registry metadata.";
        return false;
    }

    RegisterScreenClipProtocol(nullptr, targetExe);
    CreateUserShortcut(nullptr, targetExe);

    bool openedSettings = false;
    if (!quiet && openDefaultApps) {
        const IfeoStatus st = GetIfeoStatus();
        if (st.usesMsScreenClipAppX && !st.protocolActiveDefault) {
            openedSettings = OpenDefaultAppsForKerkenezSnap();
        }
    }

    if (outMessage) {
        *outMessage = L"Installed KerkenezSnap to " + installDir +
            L" and registered in Windows Installed Apps & Start Menu.";
        if (openedSettings) {
            *outMessage += L"\nOpened Default Apps: pick KerkenezSnap for MS-SCREENCLIP to intercept Win+Shift+S / R / T.";
        }
    }
    return true;
}

bool UninstallPerUser(
    bool quiet,
    bool purgeConfig,
    bool interactiveGuiPrompt,
    std::wstring* outMessage) {

    if (!quiet && interactiveGuiPrompt) {
        const int choice = MessageBoxW(
            nullptr,
            L"Uninstall KerkenezSnap?\n\n"
            L"This removes KerkenezSnap from Installed Apps, Start Menu, and Windows shortcut hooks.\n"
            L"Your saved screenshots and videos will not be deleted.",
            L"Uninstall KerkenezSnap",
            MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
        if (choice != IDYES) {
            if (outMessage) *outMessage = L"Uninstall canceled.";
            return true;
        }
    }

    UnregisterScreenClipProtocol();

    const IfeoStatus ifeoSt = GetIfeoStatus();
    if (ifeoSt.screenClippingHost == IfeoTargetState::InstalledForSelf ||
        ifeoSt.snippingTool == IfeoTargetState::InstalledForSelf) {
        UninstallIfeoElevated(nullptr);
    }

    RemoveUserShortcut();

    // Read InstallLocation before deleting the Uninstall registry key.
    const InstallStatus inst = GetInstallStatus();
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallSubKey);

    if (purgeConfig) {
        const std::wstring cfgFile = GetConfigFilePath();
        if (!cfgFile.empty()) {
            DeleteFileW(cfgFile.c_str());
            if (const size_t slash = cfgFile.find_last_of(L"\\/"); slash != std::wstring::npos) {
                RemoveDirectoryW(cfgFile.substr(0, slash).c_str());
            }
        }
    }

    const std::wstring defaultDir = GetDefaultInstallDirectory();
    const std::wstring candidateDir = !inst.installLocation.empty() ? inst.installLocation : defaultDir;
    const std::wstring candidateExe = !inst.installedExe.empty() ? inst.installedExe : GetInstalledExecutablePath();

    // Safety guard: never delete binaries outside the dedicated per-user install directory.
    if (!candidateDir.empty() && !candidateExe.empty() &&
        IsPathInsideDirectory(candidateExe, defaultDir) &&
        GetFileAttributesW(candidateExe.c_str()) != INVALID_FILE_ATTRIBUTES) {
        const std::wstring currentExe = GetCurrentExecutablePath();
        if (PathsEqualCaseInsensitive(currentExe, candidateExe)) {
            SpawnDeferredSelfDelete(candidateExe, candidateDir);
        } else {
            DeleteFileW(candidateExe.c_str());
            RemoveDirectoryW(candidateDir.c_str());
        }
    }

    if (outMessage) {
        *outMessage = L"KerkenezSnap has been uninstalled cleanly.";
    }
    if (!quiet && interactiveGuiPrompt) {
        MessageBoxW(nullptr, L"KerkenezSnap has been uninstalled.", L"KerkenezSnap", MB_OK | MB_ICONINFORMATION);
    }
    return true;
}

} // namespace ksnap
