#pragma once

#include "core/config.h"

#include <d2d1.h>
#include <optional>

namespace ksnap {

struct OverlayTheme {
    bool isLight = false;
    bool enableTransparency = true;

    D2D1_COLOR_F backdropDim{};
    D2D1_COLOR_F panelSurface{};
    D2D1_COLOR_F menuSurface{};
    D2D1_COLOR_F tooltipSurface{};
    D2D1_COLOR_F panelBorder{};
    D2D1_COLOR_F divider{};

    D2D1_COLOR_F segmentTrackBg{};
    D2D1_COLOR_F segmentTrackBorder{};
    D2D1_COLOR_F segmentSelectedBg{};
    D2D1_COLOR_F segmentSelectedBorder{};

    D2D1_COLOR_F buttonIdle{};
    D2D1_COLOR_F buttonHover{};
    D2D1_COLOR_F buttonPressed{};
    D2D1_COLOR_F buttonActiveBg{};
    D2D1_COLOR_F buttonActiveBorder{};
    D2D1_COLOR_F closeHoverBg{};
    D2D1_COLOR_F closeHoverFg{};

    D2D1_COLOR_F accent{};
    D2D1_COLOR_F accentHover{};
    D2D1_COLOR_F accentPressed{};
    D2D1_COLOR_F accentText{};

    D2D1_COLOR_F textPrimary{};
    D2D1_COLOR_F textSecondary{};

    D2D1_COLOR_F selectionOuterShadow{};
    D2D1_COLOR_F selectionInnerLine{};
    D2D1_COLOR_F handleFill{};
    D2D1_COLOR_F handleBorder{};
    D2D1_COLOR_F shadowColor{};
};

bool DetectSystemUsesLightTheme();
bool DetectSystemTransparencyEnabled();
std::optional<D2D1_COLOR_F> DetectSystemAccentColor();

OverlayTheme BuildOverlayTheme(
    bool isLight,
    bool enableTransparency,
    std::optional<D2D1_COLOR_F> rawAccent = std::nullopt);

OverlayTheme ResolveOverlayTheme(ThemePreference pref);

} // namespace ksnap
