#pragma once

#include "capture/desktop_capture.h"
#include "core/geometry.h"
#include "markup/markup_model.h"

#include <cstdint>
#include <d2d1.h>
#include <dwrite.h>
#include <vector>

namespace ksnap {

// Renders live vector markup strokes + mosaic/blur redactions onto a monitor's Direct2D context.
void RenderMarkupLive(
    ID2D1RenderTarget* dc,
    ID2D1Factory* d2dFactory,
    IDWriteTextFormat* textFormat,
    const MonitorCapture& mon,
    ID2D1Bitmap* blurredBitmap,
    const DesktopSnapshot& snapshot,
    const std::vector<MarkupStroke>& strokes,
    const MarkupStroke* activeStroke,
    bool showTextCaret,
    const Rect& clipRect);

// Destructively applies redactions, multiply-blended highlighters, and vector/text markup
// onto a cropped BGRA8 buffer at native DPI before clipboard/disk export.
bool FlattenMarkupOntoBgra(
    std::vector<uint8_t>& bgra,
    int width,
    int height,
    Point cropOrigin,
    const std::vector<MarkupStroke>& strokes);

} // namespace ksnap
