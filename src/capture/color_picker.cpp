#include "capture/color_picker.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ksnap {

HslColor RgbToHsl(RgbColor c) noexcept {
    const double r = static_cast<double>(c.r) / 255.0;
    const double g = static_cast<double>(c.g) / 255.0;
    const double b = static_cast<double>(c.b) / 255.0;

    const double maxC = (std::max)({ r, g, b });
    const double minC = (std::min)({ r, g, b });
    const double delta = maxC - minC;
    const double l = (maxC + minC) * 0.5;

    double h = 0.0;
    double s = 0.0;

    if (delta > 1e-6) {
        s = delta / (1.0 - std::abs(2.0 * l - 1.0));
        if (maxC == r) {
            h = 60.0 * std::fmod(((g - b) / delta), 6.0);
        } else if (maxC == g) {
            h = 60.0 * (((b - r) / delta) + 2.0);
        } else {
            h = 60.0 * (((r - g) / delta) + 4.0);
        }
        if (h < 0.0) {
            h += 360.0;
        }
    }

    HslColor out;
    out.h = static_cast<int>(std::lround(h)) % 360;
    out.s = std::clamp(static_cast<int>(std::lround(s * 100.0)), 0, 100);
    out.l = std::clamp(static_cast<int>(std::lround(l * 100.0)), 0, 100);
    return out;
}

ColorFormat CycleColorFormat(ColorFormat fmt) noexcept {
    switch (fmt) {
    case ColorFormat::Hex: return ColorFormat::Rgb;
    case ColorFormat::Rgb: return ColorFormat::Hsl;
    case ColorFormat::Hsl: return ColorFormat::Hex;
    }
    return ColorFormat::Hex;
}

std::wstring ColorFormatLabel(ColorFormat fmt) {
    switch (fmt) {
    case ColorFormat::Hex: return L"HEX";
    case ColorFormat::Rgb: return L"RGB";
    case ColorFormat::Hsl: return L"HSL";
    }
    return L"HEX";
}

std::wstring FormatColor(RgbColor c, ColorFormat fmt) {
    wchar_t buf[64]{};
    switch (fmt) {
    case ColorFormat::Hex:
        swprintf_s(buf, L"#%02X%02X%02X", c.r, c.g, c.b);
        break;
    case ColorFormat::Rgb:
        swprintf_s(buf, L"rgb(%u, %u, %u)", c.r, c.g, c.b);
        break;
    case ColorFormat::Hsl: {
        const HslColor hsl = RgbToHsl(c);
        swprintf_s(buf, L"hsl(%d, %d%%, %d%%)", hsl.h, hsl.s, hsl.l);
        break;
    }
    }
    return buf;
}

} // namespace ksnap
