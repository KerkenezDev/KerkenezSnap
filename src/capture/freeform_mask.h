#pragma once

#include "core/geometry.h"

#include <cstdint>
#include <vector>

namespace ksnap {

// Computes tight bounding box enclosing all polygon vertices.
Rect ComputePolygonBounds(const std::vector<Point>& polygon) noexcept;

// Applies a 2x2 subpixel even-odd polygon alpha mask to a cropped top-down BGRA buffer.
// Pixels outside the polygon become transparent (0,0,0,0) with premultiplied-compatible alpha.
void ApplyPolygonAlphaMask(
    std::vector<uint8_t>& bgra,
    int width,
    int height,
    Point cropOrigin,
    const std::vector<Point>& polygon);

} // namespace ksnap
