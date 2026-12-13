#include "core/config.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iomanip>
#include <shlobj.h>
#include <sstream>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>
#include <windows.h>

namespace ksnap {
namespace {

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::string EscapeJsonString(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

bool EnsureDirectoryTree(const std::wstring& dir) {
    if (dir.empty()) return false;
    const DWORD attrs = GetFileAttributesW(dir.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return true;
    }
    const int rc = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return rc == ERROR_SUCCESS || rc == ERROR_ALREADY_EXISTS || rc == ERROR_FILE_EXISTS;
}

// Minimal recursive-descent JSON parser (sufficient for config objects & graceful skipping of unknown keys).
struct JsonValue;
using JsonObject = std::unordered_map<std::string, JsonValue>;
using JsonArray = std::vector<JsonValue>;

struct JsonValue {
    std::variant<std::nullptr_t, bool, int64_t, double, std::string, JsonArray, JsonObject> data;
};

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : src_(src) {}

    bool parseRootObject(JsonObject& out) {
        skipWs();
        if (!match('{')) return false;
        return parseObjectBody(out);
    }

private:
    const std::string& src_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) {
            ++pos_;
        }
    }

    bool match(char expected) {
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == expected) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool parseValue(JsonValue& out) {
        skipWs();
        if (pos_ >= src_.size()) return false;
        const char c = src_[pos_];
        if (c == '"') {
            std::string s;
            if (!parseString(s)) return false;
            out.data = std::move(s);
            return true;
        }
        if (c == '{') {
            ++pos_;
            JsonObject obj;
            if (!parseObjectBody(obj)) return false;
            out.data = std::move(obj);
            return true;
        }
        if (c == '[') {
            ++pos_;
            JsonArray arr;
            if (!parseArrayBody(arr)) return false;
            out.data = std::move(arr);
            return true;
        }
        if (c == 't' && src_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.data = true;
            return true;
        }
        if (c == 'f' && src_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.data = false;
            return true;
        }
        if (c == 'n' && src_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.data = nullptr;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parseNumber(out);
        }
        return false;
    }

    bool parseObjectBody(JsonObject& obj) {
        skipWs();
        if (match('}')) return true;
        while (true) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            if (!match(':')) return false;
            JsonValue val;
            if (!parseValue(val)) return false;
            obj[std::move(key)] = std::move(val);
            skipWs();
            if (match('}')) return true;
            if (!match(',')) return false;
        }
    }

    bool parseArrayBody(JsonArray& arr) {
        skipWs();
        if (match(']')) return true;
        while (true) {
            JsonValue val;
            if (!parseValue(val)) return false;
            arr.push_back(std::move(val));
            skipWs();
            if (match(']')) return true;
            if (!match(',')) return false;
        }
    }

    bool parseString(std::string& out) {
        skipWs();
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            const char c = src_[pos_++];
            if (c == '"') {
                return true;
            }
            if (c == '\\') {
                if (pos_ >= src_.size()) return false;
                const char esc = src_[pos_++];
                switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (pos_ + 4 > src_.size()) return false;
                    unsigned int cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char h = src_[pos_++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
                        else return false;
                    }
                    if (cp < 0x80) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default:
                    return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(JsonValue& out) {
        const size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        bool hasDigits = false;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
            ++pos_;
            hasDigits = true;
        }
        if (!hasDigits) return false;
        bool isFloat = false;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            isFloat = true;
            ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                ++pos_;
            }
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            isFloat = true;
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                ++pos_;
            }
        }
        const std::string sub = src_.substr(start, pos_ - start);
        if (isFloat) {
            out.data = std::strtod(sub.c_str(), nullptr);
        } else {
            out.data = static_cast<int64_t>(std::strtoll(sub.c_str(), nullptr, 10));
        }
        return true;
    }
};

} // namespace

std::wstring CaptureModeToString(CaptureMode mode) {
    switch (mode) {
    case CaptureMode::Rectangle: return L"rectangle";
    case CaptureMode::Window: return L"window";
    case CaptureMode::Freeform: return L"freeform";
    case CaptureMode::FullScreen: return L"fullscreen";
    case CaptureMode::ColorPicker: return L"colorpicker";
    }
    return L"rectangle";
}

CaptureMode CaptureModeFromString(const std::wstring& str) {
    if (str == L"window") return CaptureMode::Window;
    if (str == L"freeform") return CaptureMode::Freeform;
    if (str == L"fullscreen") return CaptureMode::FullScreen;
    if (str == L"colorpicker" || str == L"picker") return CaptureMode::ColorPicker;
    return CaptureMode::Rectangle;
}

std::wstring ThemePreferenceToString(ThemePreference pref) {
    switch (pref) {
    case ThemePreference::System: return L"system";
    case ThemePreference::Light: return L"light";
    case ThemePreference::Dark: return L"dark";
    }
    return L"system";
}

ThemePreference ThemePreferenceFromString(const std::wstring& str) {
    if (str == L"light") return ThemePreference::Light;
    if (str == L"dark") return ThemePreference::Dark;
    return ThemePreference::System;
}

std::wstring GetConfigDirectory() {
    wchar_t envBuf[MAX_PATH]{};
    const DWORD envLen = GetEnvironmentVariableW(L"KERKENEZ_SNAP_CONFIG_DIR", envBuf, MAX_PATH);
    if (envLen > 0 && envLen < MAX_PATH) {
        return std::wstring(envBuf, envLen);
    }

    PWSTR roamingPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &roamingPath)) && roamingPath) {
        std::wstring result = roamingPath;
        CoTaskMemFree(roamingPath);
        if (!result.empty() && result.back() != L'\\') {
            result.push_back(L'\\');
        }
        result += L"Kerkenez\\snap";
        return result;
    }
    return L".";
}

std::wstring GetConfigFilePath() {
    std::wstring dir = GetConfigDirectory();
    if (!dir.empty() && dir.back() != L'\\') {
        dir.push_back(L'\\');
    }
    return dir + L"config.json";
}

std::string SerializeConfigJson(const AppConfig& config) {
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"version\": " << config.version << ",\n";
    oss << "  \"saveFolder\": " << EscapeJsonString(WideToUtf8(config.saveFolder)) << ",\n";
    oss << "  \"videoSaveFolder\": " << EscapeJsonString(WideToUtf8(config.videoSaveFolder)) << ",\n";
    oss << "  \"defaultFormat\": " << EscapeJsonString(WideToUtf8(config.defaultFormat)) << ",\n";
    oss << "  \"videoCodec\": " << EscapeJsonString(WideToUtf8(config.videoCodec)) << ",\n";
    oss << "  \"lastMode\": " << EscapeJsonString(WideToUtf8(CaptureModeToString(config.lastMode))) << ",\n";
    oss << "  \"theme\": " << EscapeJsonString(WideToUtf8(ThemePreferenceToString(config.theme))) << ",\n";
    oss << "  \"copyToClipboard\": " << (config.copyToClipboard ? "true" : "false") << ",\n";
    oss << "  \"autoSaveToDisk\": " << (config.autoSaveToDisk ? "true" : "false") << ",\n";
    oss << "  \"instantCopyOnRelease\": " << (config.instantCopyOnRelease ? "true" : "false") << ",\n";
    oss << "  \"ifeoPromptDismissed\": " << (config.ifeoPromptDismissed ? "true" : "false") << ",\n";
    oss << "  \"showDimensionBadge\": " << (config.showDimensionBadge ? "true" : "false") << ",\n";
    oss << "  \"showMagnifierOnResize\": " << (config.showMagnifierOnResize ? "true" : "false") << ",\n";
    oss << "  \"recordingFps\": " << config.recordingFps << ",\n";
    oss << "  \"recordingBitrateKbps\": " << config.recordingBitrateKbps << ",\n";
    oss << "  \"recordSystemAudio\": " << (config.recordSystemAudio ? "true" : "false") << ",\n";
    oss << "  \"recordMicrophone\": " << (config.recordMicrophone ? "true" : "false") << "\n";
    oss << "}\n";
    return oss.str();
}

bool ParseConfigJson(const std::string& jsonText, AppConfig& outConfig) {
    JsonObject obj;
    JsonParser parser(jsonText);
    if (!parser.parseRootObject(obj)) {
        return false;
    }

    AppConfig cfg;
    if (auto it = obj.find("version"); it != obj.end()) {
        if (auto* v = std::get_if<int64_t>(&it->second.data)) {
            cfg.version = static_cast<int>(*v);
        }
    }
    if (auto it = obj.find("saveFolder"); it != obj.end()) {
        if (auto* v = std::get_if<std::string>(&it->second.data)) {
            cfg.saveFolder = Utf8ToWide(*v);
        }
    }
    if (auto it = obj.find("videoSaveFolder"); it != obj.end()) {
        if (auto* v = std::get_if<std::string>(&it->second.data)) {
            cfg.videoSaveFolder = Utf8ToWide(*v);
        }
    }
    if (auto it = obj.find("defaultFormat"); it != obj.end()) {
        if (auto* v = std::get_if<std::string>(&it->second.data)) {
            if (!v->empty()) cfg.defaultFormat = Utf8ToWide(*v);
        }
    }
    if (auto it = obj.find("videoCodec"); it != obj.end()) {
        if (auto* v = std::get_if<std::string>(&it->second.data)) {
            if (!v->empty()) cfg.videoCodec = Utf8ToWide(*v);
        }
    }
    if (auto it = obj.find("lastMode"); it != obj.end()) {
        if (auto* v = std::get_if<std::string>(&it->second.data)) {
            cfg.lastMode = CaptureModeFromString(Utf8ToWide(*v));
        }
    }
    if (auto it = obj.find("theme"); it != obj.end()) {
        if (auto* v = std::get_if<std::string>(&it->second.data)) {
            cfg.theme = ThemePreferenceFromString(Utf8ToWide(*v));
        }
    }
    if (auto it = obj.find("copyToClipboard"); it != obj.end()) {
        if (auto* v = std::get_if<bool>(&it->second.data)) cfg.copyToClipboard = *v;
    }
    if (auto it = obj.find("autoSaveToDisk"); it != obj.end()) {
        if (auto* v = std::get_if<bool>(&it->second.data)) cfg.autoSaveToDisk = *v;
    }
    if (auto it = obj.find("instantCopyOnRelease"); it != obj.end()) {
        if (auto* v = std::get_if<bool>(&it->second.data)) cfg.instantCopyOnRelease = *v;
    }
    if (auto it = obj.find("ifeoPromptDismissed"); it != obj.end()) {
        if (auto* v = std::get_if<bool>(&it->second.data)) cfg.ifeoPromptDismissed = *v;
    }
    if (auto it = obj.find("showDimensionBadge"); it != obj.end()) {
        if (auto* v = std::get_if<bool>(&it->second.data)) cfg.showDimensionBadge = *v;
    }
    if (auto it = obj.find("showMagnifierOnResize"); it != obj.end()) {
        if (auto* v = std::get_if<bool>(&it->second.data)) cfg.showMagnifierOnResize = *v;
    }
    if (auto it = obj.find("recordingFps"); it != obj.end()) {
        if (auto* v = std::get_if<int64_t>(&it->second.data)) cfg.recordingFps = static_cast<int>(std::clamp<int64_t>(*v, 15, 120));
    }
    if (auto it = obj.find("recordingBitrateKbps"); it != obj.end()) {
        if (auto* v = std::get_if<int64_t>(&it->second.data)) cfg.recordingBitrateKbps = static_cast<int>(std::clamp<int64_t>(*v, 1000, 50000));
    }
    if (auto it = obj.find("recordSystemAudio"); it != obj.end()) {
        if (auto* v = std::get_if<bool>(&it->second.data)) cfg.recordSystemAudio = *v;
    }
    if (auto it = obj.find("recordMicrophone"); it != obj.end()) {
        if (auto* v = std::get_if<bool>(&it->second.data)) cfg.recordMicrophone = *v;
    }

    outConfig = std::move(cfg);
    return true;
}

AppConfig LoadConfig() {
    AppConfig defaults;
    const std::wstring path = GetConfigFilePath();
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return defaults;
    }

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart <= 0 || fileSize.QuadPart > 1024 * 1024) {
        CloseHandle(hFile);
        return defaults;
    }

    std::string content(static_cast<size_t>(fileSize.QuadPart), '\0');
    DWORD bytesRead = 0;
    const BOOL ok = ReadFile(hFile, content.data(), static_cast<DWORD>(content.size()), &bytesRead, nullptr);
    CloseHandle(hFile);
    if (!ok || bytesRead == 0) {
        return defaults;
    }
    content.resize(bytesRead);

    // Strip UTF-8 BOM if present.
    if (content.size() >= 3 &&
        static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF) {
        content.erase(0, 3);
    }

    AppConfig parsed;
    if (!ParseConfigJson(content, parsed)) {
        return defaults;
    }
    return parsed;
}

bool SaveConfig(const AppConfig& config) {
    const std::wstring dir = GetConfigDirectory();
    if (!EnsureDirectoryTree(dir)) {
        return false;
    }

    const std::wstring path = GetConfigFilePath();
    const std::wstring tmpPath = path + L".tmp";
    const std::string json = SerializeConfigJson(config);

    HANDLE hFile = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    DWORD written = 0;
    const BOOL writeOk = WriteFile(hFile, json.data(), static_cast<DWORD>(json.size()), &written, nullptr);
    if (writeOk) {
        FlushFileBuffers(hFile);
    }
    CloseHandle(hFile);

    if (!writeOk || written != json.size()) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }

    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

std::wstring ResolveSaveDirectory(const AppConfig& config, bool createIfMissing) {
    std::wstring dir = config.saveFolder;
    if (dir.empty()) {
        PWSTR picPath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, KF_FLAG_DEFAULT, nullptr, &picPath)) && picPath) {
            dir = picPath;
            CoTaskMemFree(picPath);
            if (!dir.empty() && dir.back() != L'\\') {
                dir.push_back(L'\\');
            }
            dir += L"Screenshots";
        } else {
            PWSTR desktopPath = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr, &desktopPath)) && desktopPath) {
                dir = desktopPath;
                CoTaskMemFree(desktopPath);
            } else {
                dir = L".";
            }
        }
    }

    if (createIfMissing) {
        EnsureDirectoryTree(dir);
    }
    return dir;
}

std::wstring ResolveVideoSaveDirectory(const AppConfig& config, bool createIfMissing) {
    std::wstring dir = config.videoSaveFolder;
    if (dir.empty()) {
        PWSTR vidPath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, KF_FLAG_DEFAULT, nullptr, &vidPath)) && vidPath) {
            dir = vidPath;
            CoTaskMemFree(vidPath);
            if (!dir.empty() && dir.back() != L'\\') {
                dir.push_back(L'\\');
            }
            dir += L"Captures";
        } else {
            dir = ResolveSaveDirectory(config, false);
        }
    }

    if (createIfMissing) {
        EnsureDirectoryTree(dir);
    }
    return dir;
}

} // namespace ksnap
