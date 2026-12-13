#pragma once

#include "core/geometry.h"

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace ksnap {

struct MonitorCapture {
    HMONITOR hmon = nullptr;
    std::wstring deviceName;
    Rect bounds;
    UINT dpiX = 96;
    UINT dpiY = 96;
    bool isPrimary = false;
    bool usedDxgi = false;
    bool wasHdr = false;
    std::vector<uint8_t> bgra; // bounds.width() * bounds.height() * 4, top-down, A=255
};

struct DesktopSnapshot {
    Rect virtualBounds;
    std::vector<MonitorCapture> monitors;
    double captureMs = 0.0;

    [[nodiscard]] const MonitorCapture* findMonitorAt(Point pt) const noexcept;
    [[nodiscard]] const MonitorCapture* findPrimaryMonitor() const noexcept;

    // Crops arbitrary virtual-desktop rectangle into top-down BGRA8 buffer (width * height * 4).
    // Handles multi-monitor spanning and negative virtual coordinates.
    [[nodiscard]] std::vector<uint8_t> cropBgra(const Rect& rect) const;

    // Samples a single physical pixel directly from frozen RAM buffer (zero GDI GetPixel calls).
    bool samplePixelRgb(Point pt, uint8_t& outR, uint8_t& outG, uint8_t& outB) const noexcept;
};

// Captures all active monitors synchronously before any overlay window is created.
DesktopSnapshot CaptureDesktopSnapshot();

// IEEE 754 binary16 -> binary32 helper (exposed for unit tests).
float HalfToFloat(uint16_t h) noexcept;

// Converts linear scRGB channel (1.0 = 80 nits) to sRGB 8-bit byte using per-display SDR white scale.
uint8_t LinearScRgbToSrgbByte(float linearChannel, float sdrWhiteScale) noexcept;

} // namespace ksnap
