#include "markup/markup_model.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ksnap {
namespace {

float Distance(PointF a, PointF b) noexcept {
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    return std::sqrt(dx * dx + dy * dy);
}

float PointToSegmentDistance(PointF p, PointF a, PointF b) noexcept {
    const float vx = b.x - a.x;
    const float vy = b.y - a.y;
    const float lenSq = vx * vx + vy * vy;
    if (lenSq <= 1e-6f) {
        return Distance(p, a);
    }
    const float t = std::clamp(((p.x - a.x) * vx + (p.y - a.y) * vy) / lenSq, 0.0f, 1.0f);
    const PointF proj{ a.x + t * vx, a.y + t * vy };
    return Distance(p, proj);
}

} // namespace

void MarkupStack::push(MarkupStroke stroke) {
    undoStack_.push_back(std::move(stroke));
    redoStack_.clear();
}

bool MarkupStack::undo() {
    if (undoStack_.empty()) return false;
    redoStack_.push_back(std::move(undoStack_.back()));
    undoStack_.pop_back();
    return true;
}

bool MarkupStack::redo() {
    if (redoStack_.empty()) return false;
    undoStack_.push_back(std::move(redoStack_.back()));
    redoStack_.pop_back();
    return true;
}

void MarkupStack::clear() {
    undoStack_.clear();
    redoStack_.clear();
}

bool TryRecognizeDrawAndHoldShape(const std::vector<PointF>& pts, MarkupStroke& inOutStroke) {
    if (pts.size() < 4) {
        return false;
    }

    float pathLen = 0.0f;
    float minX = (std::numeric_limits<float>::max)();
    float minY = (std::numeric_limits<float>::max)();
    float maxX = (std::numeric_limits<float>::lowest)();
    float maxY = (std::numeric_limits<float>::lowest)();

    for (size_t i = 0; i < pts.size(); ++i) {
        minX = (std::min)(minX, pts[i].x);
        minY = (std::min)(minY, pts[i].y);
        maxX = (std::max)(maxX, pts[i].x);
        maxY = (std::max)(maxY, pts[i].y);
        if (i > 0) {
            pathLen += Distance(pts[i - 1], pts[i]);
        }
    }

    if (pathLen < 24.0f) {
        return false;
    }

    // 1. Check straight line from start -> end.
    const PointF start = pts.front();
    const PointF end = pts.back();
    const float chord = Distance(start, end);
    if (chord >= 24.0f && pathLen <= chord * 1.18f) {
        float maxPerp = 0.0f;
        for (const PointF& p : pts) {
            maxPerp = (std::max)(maxPerp, PointToSegmentDistance(p, start, end));
        }
        if (maxPerp <= (std::max)(6.0f, chord * 0.08f)) {
            inOutStroke.snappedKind = SnappedShapeKind::Line;
            inOutStroke.snapStart = start;
            inOutStroke.snapEnd = end;
            return true;
        }
    }

    // 2. Check closed shape: Rectangle vs Ellipse.
    const float boxW = maxX - minX;
    const float boxH = maxY - minY;
    const float diag = std::sqrt(boxW * boxW + boxH * boxH);
    const float rectPerimeter = 2.0f * (boxW + boxH);
    const float endGap = Distance(start, end);
    if (boxW >= 20.0f && boxH >= 20.0f &&
        endGap <= (std::min)(48.0f, diag * 0.30f) &&
        pathLen >= rectPerimeter * 0.65f &&
        pathLen <= rectPerimeter * 1.40f) {
        const float cx = (minX + maxX) * 0.5f;
        const float cy = (minY + maxY) * 0.5f;
        const float rx = boxW * 0.5f;
        const float ry = boxH * 0.5f;

        double rectErrSum = 0.0;
        double ellipseErrSum = 0.0;
        for (const PointF& p : pts) {
            const float dLeft = std::fabs(p.x - minX);
            const float dRight = std::fabs(maxX - p.x);
            const float dTop = std::fabs(p.y - minY);
            const float dBottom = std::fabs(maxY - p.y);
            const float dRect = (std::min)({ dLeft, dRight, dTop, dBottom }) / diag;
            rectErrSum += dRect;

            const float nx = (p.x - cx) / rx;
            const float ny = (p.y - cy) / ry;
            const float radial = std::sqrt(nx * nx + ny * ny);
            const float dEll = std::fabs(radial - 1.0f) * 0.5f;
            ellipseErrSum += dEll;
        }

        const double avgRectErr = rectErrSum / static_cast<double>(pts.size());
        const double avgEllipseErr = ellipseErrSum / static_cast<double>(pts.size());
        const double bestErr = (std::min)(avgRectErr, avgEllipseErr);

        if (bestErr < 0.14) {
            inOutStroke.bounds = { minX, minY, maxX, maxY };
            inOutStroke.snappedKind = (avgRectErr <= avgEllipseErr)
                ? SnappedShapeKind::Rectangle
                : SnappedShapeKind::Ellipse;
            return true;
        }
    }

    return false;
}

void ApplyMosaicToBgra(uint8_t* bgra, int width, int height, const Rect& localRect, int blockSize) {
    if (!bgra || width <= 0 || height <= 0 || blockSize < 2) {
        return;
    }
    const Rect clipped = localRect.normalized().intersect({ 0, 0, width, height });
    if (clipped.empty()) {
        return;
    }

    for (int by = clipped.top; by < clipped.bottom; by += blockSize) {
        const int yEnd = (std::min)(by + blockSize, clipped.bottom);
        for (int bx = clipped.left; bx < clipped.right; bx += blockSize) {
            const int xEnd = (std::min)(bx + blockSize, clipped.right);

            uint64_t sumB = 0, sumG = 0, sumR = 0, count = 0;
            for (int y = by; y < yEnd; ++y) {
                const uint8_t* row = bgra + static_cast<size_t>(y) * static_cast<size_t>(width) * 4;
                for (int x = bx; x < xEnd; ++x) {
                    const uint8_t* px = row + static_cast<size_t>(x) * 4;
                    sumB += px[0];
                    sumG += px[1];
                    sumR += px[2];
                    ++count;
                }
            }
            if (count == 0) continue;

            const uint8_t avgB = static_cast<uint8_t>(sumB / count);
            const uint8_t avgG = static_cast<uint8_t>(sumG / count);
            const uint8_t avgR = static_cast<uint8_t>(sumR / count);

            for (int y = by; y < yEnd; ++y) {
                uint8_t* row = bgra + static_cast<size_t>(y) * static_cast<size_t>(width) * 4;
                for (int x = bx; x < xEnd; ++x) {
                    uint8_t* px = row + static_cast<size_t>(x) * 4;
                    px[0] = avgB;
                    px[1] = avgG;
                    px[2] = avgR;
                    px[3] = 255;
                }
            }
        }
    }
}

void ApplyBoxBlurToBgra(uint8_t* bgra, int width, int height, const Rect& localRect, int radius) {
    if (!bgra || width <= 0 || height <= 0 || radius < 1) {
        return;
    }
    const Rect clipped = localRect.normalized().intersect({ 0, 0, width, height });
    if (clipped.empty()) {
        return;
    }

    const int rw = clipped.width();
    const int rh = clipped.height();
    std::vector<uint8_t> bufA(static_cast<size_t>(rw) * static_cast<size_t>(rh) * 4);
    std::vector<uint8_t> bufB(static_cast<size_t>(rw) * static_cast<size_t>(rh) * 4);

    for (int y = 0; y < rh; ++y) {
        const uint8_t* srcRow = bgra + (static_cast<size_t>(clipped.top + y) * static_cast<size_t>(width) + static_cast<size_t>(clipped.left)) * 4;
        uint8_t* dstRow = bufA.data() + static_cast<size_t>(y) * static_cast<size_t>(rw) * 4;
        std::copy(srcRow, srcRow + static_cast<size_t>(rw) * 4, dstRow);
    }

    // 3-pass separable box blur for smooth Gaussian-like redaction.
    for (int pass = 0; pass < 3; ++pass) {
        // Horizontal: bufA -> bufB
        for (int y = 0; y < rh; ++y) {
            const uint8_t* sRow = bufA.data() + static_cast<size_t>(y) * static_cast<size_t>(rw) * 4;
            uint8_t* dRow = bufB.data() + static_cast<size_t>(y) * static_cast<size_t>(rw) * 4;
            for (int x = 0; x < rw; ++x) {
                const int x0 = (std::max)(0, x - radius);
                const int x1 = (std::min)(rw - 1, x + radius);
                uint32_t sb = 0, sg = 0, sr = 0;
                for (int kx = x0; kx <= x1; ++kx) {
                    sb += sRow[kx * 4 + 0];
                    sg += sRow[kx * 4 + 1];
                    sr += sRow[kx * 4 + 2];
                }
                const uint32_t cnt = static_cast<uint32_t>(x1 - x0 + 1);
                dRow[x * 4 + 0] = static_cast<uint8_t>(sb / cnt);
                dRow[x * 4 + 1] = static_cast<uint8_t>(sg / cnt);
                dRow[x * 4 + 2] = static_cast<uint8_t>(sr / cnt);
                dRow[x * 4 + 3] = 255;
            }
        }
        // Vertical: bufB -> bufA
        for (int y = 0; y < rh; ++y) {
            const int y0 = (std::max)(0, y - radius);
            const int y1 = (std::min)(rh - 1, y + radius);
            const uint32_t cnt = static_cast<uint32_t>(y1 - y0 + 1);
            uint8_t* dRow = bufA.data() + static_cast<size_t>(y) * static_cast<size_t>(rw) * 4;
            for (int x = 0; x < rw; ++x) {
                uint32_t sb = 0, sg = 0, sr = 0;
                for (int ky = y0; ky <= y1; ++ky) {
                    const uint8_t* sPx = bufB.data() + (static_cast<size_t>(ky) * static_cast<size_t>(rw) + static_cast<size_t>(x)) * 4;
                    sb += sPx[0];
                    sg += sPx[1];
                    sr += sPx[2];
                }
                dRow[x * 4 + 0] = static_cast<uint8_t>(sb / cnt);
                dRow[x * 4 + 1] = static_cast<uint8_t>(sg / cnt);
                dRow[x * 4 + 2] = static_cast<uint8_t>(sr / cnt);
                dRow[x * 4 + 3] = 255;
            }
        }
    }

    for (int y = 0; y < rh; ++y) {
        const uint8_t* srcRow = bufA.data() + static_cast<size_t>(y) * static_cast<size_t>(rw) * 4;
        uint8_t* dstRow = bgra + (static_cast<size_t>(clipped.top + y) * static_cast<size_t>(width) + static_cast<size_t>(clipped.left)) * 4;
        std::copy(srcRow, srcRow + static_cast<size_t>(rw) * 4, dstRow);
    }
}

} // namespace ksnap
