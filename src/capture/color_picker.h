#pragma once

#include <cstdint>
#include <string>

namespace ksnap {

enum class ColorFormat {
    Hex,
    Rgb,
    Hsl,
};

struct RgbColor {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;

    bool operator==(const RgbColor&) const = default;
};

struct HslColor {
    int h = 0; // 0..359
    int s = 0; // 0..100
    int l = 0; // 0..100

    bool operator==(const HslColor&) const = default;
};

HslColor RgbToHsl(RgbColor c) noexcept;
ColorFormat CycleColorFormat(ColorFormat fmt) noexcept;
std::wstring ColorFormatLabel(ColorFormat fmt);
std::wstring FormatColor(RgbColor c, ColorFormat fmt);

} // namespace ksnap
