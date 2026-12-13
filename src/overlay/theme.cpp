#include "overlay/theme.h"

#include <algorithm>
#include <cmath>
#include <windows.h>

namespace ksnap {
namespace {

constexpr const wchar_t* kPersonalizeKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr const wchar_t* kDwmKey = L"Software\\Microsoft\\Windows\\DWM";

bool ReadHkcuDword(const wchar_t* subKey, const wchar_t* valueName, DWORD& outVal) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD data = 0;
    DWORD cb = sizeof(data);
    const LONG rc = RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(&data), &cb);
    RegCloseKey(hKey);
    if (rc == ERROR_SUCCESS && type == REG_DWORD) {
        outVal = data;
        return true;
    }
    return false;
}

float RelativeLuminance(const D2D1_COLOR_F& c) noexcept {
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
}

D2D1_COLOR_F LerpColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t);
}

D2D1_COLOR_F AdjustAccentForTheme(const D2D1_COLOR_F& raw, bool isLight) noexcept {
    const float lum = RelativeLuminance(raw);
    D2D1_COLOR_F c = raw;
    c.a = 1.0f;

    if (isLight) {
        // Light theme needs rich saturated/darkened accent so white text on accent buttons stays high-contrast.
        if (lum > 0.42f) {
            c = LerpColor(c, D2D1::ColorF(0.0f, 0.16f, 0.36f, 1.0f), 0.38f);
        }
    } else {
        // Dark theme needs luminous Fluent accent (like Win11 #60CDFF) with dark text on accent buttons.
        if (lum < 0.42f) {
            c = LerpColor(c, D2D1::ColorF(0.65f, 0.85f, 1.0f, 1.0f), 0.45f);
        }
    }
    return c;
}

} // namespace

bool DetectSystemUsesLightTheme() {
    DWORD val = 0;
    if (ReadHkcuDword(kPersonalizeKey, L"SystemUsesLightTheme", val)) {
        return val != 0;
    }
    if (ReadHkcuDword(kPersonalizeKey, L"AppsUseLightTheme", val)) {
        return val != 0;
    }
    return false;
}

bool DetectSystemTransparencyEnabled() {
    DWORD val = 1;
    if (ReadHkcuDword(kPersonalizeKey, L"EnableTransparency", val)) {
        return val != 0;
    }
    return true;
}

std::optional<D2D1_COLOR_F> DetectSystemAccentColor() {
    DWORD abgr = 0;
    if (!ReadHkcuDword(kDwmKey, L"AccentColor", abgr)) {
        return std::nullopt;
    }
    const float r = static_cast<float>(abgr & 0xFFu) / 255.0f;
    const float g = static_cast<float>((abgr >> 8) & 0xFFu) / 255.0f;
    const float b = static_cast<float>((abgr >> 16) & 0xFFu) / 255.0f;
    return D2D1::ColorF(r, g, b, 1.0f);
}

OverlayTheme BuildOverlayTheme(
    bool isLight,
    bool enableTransparency,
    std::optional<D2D1_COLOR_F> rawAccent) {

    OverlayTheme t{};
    t.isLight = isLight;
    t.enableTransparency = enableTransparency;

    if (isLight) {
        t.backdropDim          = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.30f); // #4D000000
        t.panelSurface         = D2D1::ColorF(0xF3 / 255.0f, 0xF3 / 255.0f, 0xF3 / 255.0f, enableTransparency ? 0.91f : 1.0f);
        t.menuSurface          = D2D1::ColorF(0xF9 / 255.0f, 0xF9 / 255.0f, 0xF9 / 255.0f, enableTransparency ? 0.96f : 1.0f);
        t.tooltipSurface       = D2D1::ColorF(0xF9 / 255.0f, 0xF9 / 255.0f, 0xF9 / 255.0f, enableTransparency ? 0.96f : 1.0f);
        t.panelBorder          = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.11f);
        t.divider              = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f);

        t.segmentTrackBg       = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.055f);
        t.segmentTrackBorder   = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.08f);
        t.segmentSelectedBg    = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f);
        t.segmentSelectedBorder= D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f);

        t.buttonIdle           = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.04f);
        t.buttonHover          = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.06f);
        t.buttonPressed        = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f);
        t.buttonActiveBg       = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.07f);
        t.buttonActiveBorder   = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.14f);
        t.closeHoverBg         = D2D1::ColorF(0xC4 / 255.0f, 0x2B / 255.0f, 0x1C / 255.0f, 0.92f);
        t.closeHoverFg         = D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);

        t.accent               = rawAccent ? AdjustAccentForTheme(*rawAccent, true)
                                           : D2D1::ColorF(0x00 / 255.0f, 0x5F / 255.0f, 0xB8 / 255.0f, 1.0f); // #005FB8
        t.accentHover          = LerpColor(t.accent, D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f), 0.10f);
        t.accentPressed        = LerpColor(t.accent, D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f), 0.20f);
        t.accentText           = RelativeLuminance(t.accent) > 0.45f
                                     ? D2D1::ColorF(0x11 / 255.0f, 0x11 / 255.0f, 0x11 / 255.0f, 1.0f)
                                     : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);

        t.textPrimary          = D2D1::ColorF(0x1A / 255.0f, 0x1A / 255.0f, 0x1A / 255.0f, 1.0f);
        t.textSecondary        = D2D1::ColorF(0x5C / 255.0f, 0x5C / 255.0f, 0x5C / 255.0f, 1.0f);

        t.selectionOuterShadow = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.45f);
        t.selectionInnerLine   = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.97f);
        t.handleFill           = D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);
        t.handleBorder         = t.accent;
        t.shadowColor          = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.14f);
    } else {
        t.backdropDim          = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.42f); // #6B000000
        t.panelSurface         = D2D1::ColorF(0x2C / 255.0f, 0x2C / 255.0f, 0x2C / 255.0f, enableTransparency ? 0.86f : 1.0f);
        t.menuSurface          = D2D1::ColorF(0x2C / 255.0f, 0x2C / 255.0f, 0x2C / 255.0f, enableTransparency ? 0.94f : 1.0f);
        t.tooltipSurface       = D2D1::ColorF(0x2B / 255.0f, 0x2B / 255.0f, 0x2B / 255.0f, enableTransparency ? 0.94f : 1.0f);
        t.panelBorder          = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.125f);
        t.divider              = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.115f);

        t.segmentTrackBg       = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.24f);
        t.segmentTrackBorder   = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f);
        t.segmentSelectedBg    = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f);
        t.segmentSelectedBorder= D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f);

        t.buttonIdle           = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.06f);
        t.buttonHover          = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f);
        t.buttonPressed        = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f);
        t.buttonActiveBg       = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f);
        t.buttonActiveBorder   = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f);
        t.closeHoverBg         = D2D1::ColorF(0xC4 / 255.0f, 0x2B / 255.0f, 0x1C / 255.0f, 0.90f);
        t.closeHoverFg         = D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);

        t.accent               = rawAccent ? AdjustAccentForTheme(*rawAccent, false)
                                           : D2D1::ColorF(0x60 / 255.0f, 0xCD / 255.0f, 0xFF / 255.0f, 1.0f); // #60CDFF
        t.accentHover          = LerpColor(t.accent, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), 0.14f);
        t.accentPressed        = LerpColor(t.accent, D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f), 0.12f);
        t.accentText           = RelativeLuminance(t.accent) > 0.40f
                                     ? D2D1::ColorF(0x11 / 255.0f, 0x11 / 255.0f, 0x11 / 255.0f, 1.0f)
                                     : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);

        t.textPrimary          = D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);
        t.textSecondary        = D2D1::ColorF(0xC8 / 255.0f, 0xC8 / 255.0f, 0xC8 / 255.0f, 1.0f);

        t.selectionOuterShadow = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.45f);
        t.selectionInnerLine   = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.97f);
        t.handleFill           = D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);
        t.handleBorder         = t.accent;
        t.shadowColor          = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.30f);
    }

    return t;
}

OverlayTheme ResolveOverlayTheme(ThemePreference pref) {
    bool isLight = false;
    if (pref == ThemePreference::Light) {
        isLight = true;
    } else if (pref == ThemePreference::Dark) {
        isLight = false;
    } else {
        isLight = DetectSystemUsesLightTheme();
    }
    const bool transparency = DetectSystemTransparencyEnabled();
    const auto accent = DetectSystemAccentColor();
    return BuildOverlayTheme(isLight, transparency, accent);
}

} // namespace ksnap
