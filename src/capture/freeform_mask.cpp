#include "capture/freeform_mask.h"

#include <algorithm>
#include <limits>

namespace ksnap {
namespace {

bool PointInPolygonEvenOdd(float px, float py, const std::vector<Point>& poly) noexcept {
    bool inside = false;
    const size_t n = poly.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const float xi = static_cast<float>(poly[i].x);
        const float yi = static_cast<float>(poly[i].y);
        const float xj = static_cast<float>(poly[j].x);
        const float yj = static_cast<float>(poly[j].y);

        const bool crossesY = (yi > py) != (yj > py);
        if (crossesY) {
            const float xIntersect = (xj - xi) * (py - yi) / (yj - yi) + xi;
            if (px < xIntersect) {
                inside = !inside;
            }
        }
    }
    return inside;
}

} // namespace

Rect ComputePolygonBounds(const std::vector<Point>& polygon) noexcept {
    if (polygon.empty()) {
        return {};
    }
    int minX = (std::numeric_limits<int>::max)();
    int minY = (std::numeric_limits<int>::max)();
    int maxX = (std::numeric_limits<int>::min)();
    int maxY = (std::numeric_limits<int>::min)();

    for (const Point& pt : polygon) {
        minX = (std::min)(minX, pt.x);
        minY = (std::min)(minY, pt.y);
        maxX = (std::max)(maxX, pt.x);
        maxY = (std::max)(maxY, pt.y);
    }
    return { minX, minY, maxX + 1, maxY + 1 };
}

void ApplyPolygonAlphaMask(
    std::vector<uint8_t>& bgra,
    int width,
    int height,
    Point cropOrigin,
    const std::vector<Point>& polygon) {

    if (polygon.size() < 3 || width <= 0 || height <= 0) {
        return;
    }
    const size_t expected = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    if (bgra.size() < expected) {
        return;
    }

    constexpr float kOffsets[4][2] = {
        { 0.25f, 0.25f },
        { 0.75f, 0.25f },
        { 0.25f, 0.75f },
        { 0.75f, 0.75f },
    };

    for (int y = 0; y < height; ++y) {
        const float baseY = static_cast<float>(cropOrigin.y + y);
        uint8_t* row = bgra.data() + static_cast<size_t>(y) * static_cast<size_t>(width) * 4;
        for (int x = 0; x < width; ++x) {
            const float baseX = static_cast<float>(cropOrigin.x + x);
            int hits = 0;
            for (const auto& off : kOffsets) {
                if (PointInPolygonEvenOdd(baseX + off[0], baseY + off[1], polygon)) {
                    ++hits;
                }
            }
            uint8_t* px = row + static_cast<size_t>(x) * 4;
            if (hits == 0) {
                px[0] = 0;
                px[1] = 0;
                px[2] = 0;
                px[3] = 0;
            } else if (hits < 4) {
                const uint32_t origA = px[3];
                const uint32_t scaledA = (origA * static_cast<uint32_t>(hits) + 2) / 4;
                px[3] = static_cast<uint8_t>((std::min<uint32_t>)(255u, scaledA));
            }
        }
    }
}

} // namespace ksnap
