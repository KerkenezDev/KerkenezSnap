#include "integration/ifeo.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <vector>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace ksnap {
namespace {

constexpr const wchar_t* kIfeoBaseKey = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options";
constexpr const wchar_t* kTargets[] = { L"ScreenClippingHost.exe", L"SnippingTool.exe" };
constexpr const wchar_t* kScreenClipProgId = L"KerkenezSnap.ScreenClip";
constexpr const wchar_t* kRegisteredAppName = L"KerkenezSnap";
constexpr const wchar_t* kCapabilitiesSubKey = L"Software\\KerkenezSnap\\Capabilities";
constexpr const wchar_t* kUrlAssocUserChoiceKey = L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\ms-screenclip\\UserChoice";

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
    return s;
}

std::wstring BuildExpectedDebuggerCommand() {
    return L"\"" + GetCurrentExecutablePath() + L"\" --ifeo-launch";
}

bool ContainsSelfReference(const std::wstring& value) {
    const std::wstring lowerVal = ToLower(value);
    const std::wstring lowerSelf = ToLower(GetCurrentExecutablePath());
    return lowerVal.find(L"kerkenezsnap.exe") != std::wstring::npos ||
           (!lowerSelf.empty() && lowerVal.find(lowerSelf) != std::wstring::npos);
}

bool ReadRegString(HKEY root, const wchar_t* subKey, const wchar_t* valueName, REGSAM wowFlags, std::wstring& outValue) {
    outValue.clear();
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subKey, 0, KEY_READ | wowFlags, &hKey) != ERROR_SUCCESS) {
        return false;
    }

    DWORD type = 0;
    DWORD cbData = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &cbData) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && cbData >= sizeof(wchar_t)) {
        std::wstring buf(cbData / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &cbData) == ERROR_SUCCESS) {
            while (!buf.empty() && buf.back() == L'\0') {
                buf.pop_back();
            }
            outValue = std::move(buf);
        }
    }
    RegCloseKey(hKey);
    return !outValue.empty();
}

bool WriteHkcuString(const std::wstring& subKey, const wchar_t* valueName, const std::wstring& data) {
    HKEY hKey = nullptr;
    const LONG rc = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        subKey.c_str(),
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_WRITE,
        nullptr,
        &hKey,
        nullptr);
    if (rc != ERROR_SUCCESS) {
        return false;
    }
    const DWORD byteLen = static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t));
    const LONG setRc = RegSetValueExW(
        hKey,
        valueName,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(data.c_str()),
        byteLen);
    RegCloseKey(hKey);
    return setRc == ERROR_SUCCESS;
}

bool ReadDebuggerValue(const wchar_t* targetExe, std::wstring& outValue) {
    const std::wstring subKey = std::wstring(kIfeoBaseKey) + L"\\" + targetExe;
    return ReadRegString(HKEY_LOCAL_MACHINE, subKey.c_str(), L"Debugger", KEY_WOW64_64KEY, outValue);
}

IfeoTargetState ClassifyTarget(const std::wstring& value) {
    if (value.empty()) {
        return IfeoTargetState::NotInstalled;
    }
    if (ContainsSelfReference(value)) {
        return IfeoTargetState::InstalledForSelf;
    }
    return IfeoTargetState::OtherDebugger;
}

bool RunElevatedSelfVerb(HWND ownerHwnd, const wchar_t* args) {
    const std::wstring exePath = GetCurrentExecutablePath();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = ownerHwnd;
    sei.lpVerb = L"runas";
    sei.lpFile = exePath.c_str();
    sei.lpParameters = args;
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExW(&sei)) {
        return false;
    }

    bool ok = false;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 30000);
        DWORD exitCode = 1;
        if (GetExitCodeProcess(sei.hProcess, &exitCode)) {
            ok = (exitCode == 0);
        }
        CloseHandle(sei.hProcess);
    }
    return ok;
}

} // namespace

std::wstring GetCurrentExecutablePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size() - 1) {
            buf.resize(len);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

bool IsProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD returned = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &returned);
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

IfeoStatus GetIfeoStatus() {
    IfeoStatus st;
    ReadDebuggerValue(kTargets[0], st.screenClippingHostDebugger);
    ReadDebuggerValue(kTargets[1], st.snippingToolDebugger);
    st.screenClippingHost = ClassifyTarget(st.screenClippingHostDebugger);
    st.snippingTool = ClassifyTarget(st.snippingToolDebugger);

    ReadRegString(HKEY_CURRENT_USER, kUrlAssocUserChoiceKey, L"ProgId", 0, st.msScreenClipProgId);
    st.usesMsScreenClipAppX = !st.msScreenClipProgId.empty();
    st.protocolActiveDefault = (ToLower(st.msScreenClipProgId) == ToLower(kScreenClipProgId));

    std::wstring protCmd;
    std::wstring regCap;
    const std::wstring cmdSubKey = std::wstring(L"Software\\Classes\\") + kScreenClipProgId + L"\\shell\\open\\command";
    if (ReadRegString(HKEY_CURRENT_USER, cmdSubKey.c_str(), nullptr, 0, protCmd) &&
        ReadRegString(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", kRegisteredAppName, 0, regCap)) {
        st.protocolRegistered = ContainsSelfReference(protCmd);
    }
    return st;
}

bool RegisterScreenClipProtocol(std::wstring* outError, const std::wstring& exePathOverride) {
    const std::wstring exePath = exePathOverride.empty() ? GetCurrentExecutablePath() : exePathOverride;
    if (exePath.empty()) {
        if (outError) *outError = L"Failed to resolve executable path.";
        return false;
    }

    const std::wstring progBase = std::wstring(L"Software\\Classes\\") + kScreenClipProgId;
    const std::wstring iconData = L"\"" + exePath + L"\",0";
    const std::wstring cmdData = L"\"" + exePath + L"\" --uri \"%1\"";

    bool ok = true;
    ok = ok && WriteHkcuString(progBase, nullptr, L"KerkenezSnap Screen Capture");
    ok = ok && WriteHkcuString(progBase, L"URL Protocol", L"");
    ok = ok && WriteHkcuString(progBase + L"\\DefaultIcon", nullptr, iconData);
    ok = ok && WriteHkcuString(progBase + L"\\shell\\open\\command", nullptr, cmdData);

    ok = ok && WriteHkcuString(kCapabilitiesSubKey, L"ApplicationName", L"KerkenezSnap");
    ok = ok && WriteHkcuString(kCapabilitiesSubKey, L"ApplicationDescription", L"Lightweight zero-daemon screenshot, OCR, and screen recording utility");
    ok = ok && WriteHkcuString(std::wstring(kCapabilitiesSubKey) + L"\\URLAssociations", L"ms-screenclip", kScreenClipProgId);
    ok = ok && WriteHkcuString(std::wstring(kCapabilitiesSubKey) + L"\\URLAssociations", L"ms-screensketch", kScreenClipProgId);
    ok = ok && WriteHkcuString(L"Software\\RegisteredApplications", kRegisteredAppName, kCapabilitiesSubKey);

    if (!ok) {
        if (outError) *outError = L"Failed to write HKCU protocol registration keys.";
        return false;
    }

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool UnregisterScreenClipProtocol(std::wstring* outError) {
    HKEY hRegApps = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", 0, KEY_WRITE, &hRegApps) == ERROR_SUCCESS) {
        RegDeleteValueW(hRegApps, kRegisteredAppName);
        RegCloseKey(hRegApps);
    }

    const LONG rcCap = RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\KerkenezSnap");
    const std::wstring progBase = std::wstring(L"Software\\Classes\\") + kScreenClipProgId;
    const LONG rcProg = RegDeleteTreeW(HKEY_CURRENT_USER, progBase.c_str());

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);

    if ((rcCap != ERROR_SUCCESS && rcCap != ERROR_FILE_NOT_FOUND) ||
        (rcProg != ERROR_SUCCESS && rcProg != ERROR_FILE_NOT_FOUND)) {
        if (outError) *outError = L"Failed to remove HKCU protocol registration keys.";
        return false;
    }
    return true;
}

bool OpenDefaultAppsForKerkenezSnap() {
    const std::wstring target = std::wstring(L"ms-settings:defaultapps?registeredAppUser=") + kRegisteredAppName;
    const HINSTANCE res = ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(res) > 32;
}

bool InstallIfeoDirect(std::wstring* outError) {
    const std::wstring cmd = BuildExpectedDebuggerCommand();
    const DWORD byteLen = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));

    for (const wchar_t* target : kTargets) {
        const std::wstring subKey = std::wstring(kIfeoBaseKey) + L"\\" + target;
        HKEY hKey = nullptr;
        LONG rc = RegCreateKeyExW(
            HKEY_LOCAL_MACHINE,
            subKey.c_str(),
            0,
            nullptr,
            REG_OPTION_NON_VOLATILE,
            KEY_WRITE | KEY_WOW64_64KEY,
            nullptr,
            &hKey,
            nullptr);
        if (rc != ERROR_SUCCESS) {
            if (outError) *outError = L"Failed to open/create IFEO key for " + std::wstring(target);
            return false;
        }

        rc = RegSetValueExW(hKey, L"Debugger", 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()), byteLen);
        RegCloseKey(hKey);
        if (rc != ERROR_SUCCESS) {
            if (outError) *outError = L"Failed to write IFEO Debugger value for " + std::wstring(target);
            return false;
        }
    }
    return true;
}

bool UninstallIfeoDirect(std::wstring* outError) {
    for (const wchar_t* target : kTargets) {
        std::wstring current;
        if (!ReadDebuggerValue(target, current)) {
            continue;
        }
        if (!ContainsSelfReference(current)) {
            continue; // Do not clobber another registered debugger.
        }

        const std::wstring subKey = std::wstring(kIfeoBaseKey) + L"\\" + target;
        HKEY hKey = nullptr;
        LONG rc = RegOpenKeyExW(HKEY_LOCAL_MACHINE, subKey.c_str(), 0, KEY_READ | KEY_WRITE | KEY_WOW64_64KEY, &hKey);
        if (rc != ERROR_SUCCESS) {
            if (outError) *outError = L"Failed to open IFEO key for " + std::wstring(target);
            return false;
        }

        rc = RegDeleteValueW(hKey, L"Debugger");
        DWORD valueCount = 0;
        DWORD subkeyCount = 0;
        RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, &subkeyCount, nullptr, nullptr, &valueCount, nullptr, nullptr, nullptr, nullptr);
        RegCloseKey(hKey);

        if (rc != ERROR_SUCCESS && rc != ERROR_FILE_NOT_FOUND) {
            if (outError) *outError = L"Failed to delete IFEO Debugger value for " + std::wstring(target);
            return false;
        }

        if (valueCount == 0 && subkeyCount == 0) {
            RegDeleteKeyExW(HKEY_LOCAL_MACHINE, subKey.c_str(), KEY_WOW64_64KEY, 0);
        }
    }
    return true;
}

bool InstallIfeoElevated(HWND ownerHwnd) {
    if (IsProcessElevated()) {
        return InstallIfeoDirect();
    }
    return RunElevatedSelfVerb(ownerHwnd, L"--install-ifeo --elevated");
}

bool UninstallIfeoElevated(HWND ownerHwnd) {
    if (IsProcessElevated()) {
        return UninstallIfeoDirect();
    }
    return RunElevatedSelfVerb(ownerHwnd, L"--uninstall-ifeo --elevated");
}

std::wstring AppendPathComponent(std::wstring base, const wchar_t* child) {
    if (!base.empty() && base.back() != L'\\' && base.back() != L'/') {
        base.push_back(L'\\');
    }
    base += child;
    return base;
}

std::wstring ResolveStartMenuProgramsDir(bool createIfMissing) {
    std::wstring envBuf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetEnvironmentVariableW(
            L"KERKENEZ_SNAP_START_MENU_PROGRAMS_DIR",
            envBuf.data(),
            static_cast<DWORD>(envBuf.size()));
        if (len == 0) {
            break;
        }
        if (len < envBuf.size()) {
            envBuf.resize(len);
            return envBuf;
        }
        envBuf.resize(len);
    }

    PWSTR programsDir = nullptr;
    const DWORD flags = createIfMissing ? KF_FLAG_CREATE : 0;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Programs, flags, nullptr, &programsDir)) || !programsDir) {
        return {};
    }
    std::wstring result = programsDir;
    CoTaskMemFree(programsDir);
    return result;
}

bool CreateUserShortcut(std::wstring* outShortcutPath, const std::wstring& exePathOverride) {
    const std::wstring programsDir = ResolveStartMenuProgramsDir(true);
    if (programsDir.empty()) {
        return false;
    }

    const std::wstring kerkenezDir = AppendPathComponent(programsDir, L"Kerkenez");
    const std::wstring linkPath = AppendPathComponent(kerkenezDir, L"Kerkenez Snap.lnk");
    const std::wstring legacyLinkPath = AppendPathComponent(programsDir, L"KerkenezSnap.lnk");

    std::error_code ec;
    std::filesystem::create_directories(kerkenezDir, ec);
    if (ec) {
        std::error_code checkEc;
        if (!std::filesystem::is_directory(kerkenezDir, checkEc)) {
            return false;
        }
    }

    const std::wstring exePath = exePathOverride.empty() ? GetCurrentExecutablePath() : exePathOverride;
    if (exePath.empty()) {
        return false;
    }

    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || !link) {
        return false;
    }

    std::wstring workDir;
    if (const size_t slash = exePath.find_last_of(L"\\/"); slash != std::wstring::npos) {
        workDir = exePath.substr(0, slash);
    }

    link->SetPath(exePath.c_str());
    link->SetIconLocation(exePath.c_str(), 0);
    if (!workDir.empty()) {
        link->SetWorkingDirectory(workDir.c_str());
    }
    link->SetDescription(L"KerkenezSnap - Lightweight Zero-Daemon Screenshot Utility");

    ComPtr<IPersistFile> persist;
    if (FAILED(link.As(&persist)) || !persist) {
        return false;
    }

    if (FAILED(persist->Save(linkPath.c_str(), TRUE))) {
        return false;
    }

    if (GetFileAttributesW(legacyLinkPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(legacyLinkPath.c_str());
    }

    if (outShortcutPath) {
        *outShortcutPath = linkPath;
    }
    return true;
}

bool RemoveUserShortcut() {
    const std::wstring programsDir = ResolveStartMenuProgramsDir(false);
    if (programsDir.empty()) {
        return false;
    }

    const std::wstring kerkenezDir = AppendPathComponent(programsDir, L"Kerkenez");
    const std::wstring linkPath = AppendPathComponent(kerkenezDir, L"Kerkenez Snap.lnk");
    const std::wstring legacyLinkPath = AppendPathComponent(programsDir, L"KerkenezSnap.lnk");

    bool ok = true;
    if (GetFileAttributesW(linkPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        ok = (DeleteFileW(linkPath.c_str()) != FALSE) && ok;
    }
    if (GetFileAttributesW(legacyLinkPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        ok = (DeleteFileW(legacyLinkPath.c_str()) != FALSE) && ok;
    }
    // Best-effort cleanup; only succeeds when the suite folder is empty.
    RemoveDirectoryW(kerkenezDir.c_str());
    return ok;
}

} // namespace ksnap
