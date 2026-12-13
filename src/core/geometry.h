#pragma once

#include <algorithm>
#include <cmath>
#include <windows.h>

namespace ksnap {

struct Point {
    int x = 0;
    int y = 0;

    bool operator==(const Point& other) const = default;
};

struct PointF {
    float x = 0.0f;
    float y = 0.0f;

    bool operator==(const PointF& other) const = default;
};

struct Size {
    int w = 0;
    int h = 0;

    bool operator==(const Size& other) const = default;
};

struct RectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    [[nodiscard]] constexpr float width() const noexcept { return right - left; }
    [[nodiscard]] constexpr float height() const noexcept { return bottom - top; }
    [[nodiscard]] constexpr bool empty() const noexcept { return width() <= 0.0f || height() <= 0.0f; }

    [[nodiscard]] constexpr RectF normalized() const noexcept {
        return {
            (std::min)(left, right),
            (std::min)(top, bottom),
            (std::max)(left, right),
            (std::max)(top, bottom),
        };
    }
};

struct Rect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    bool operator==(const Rect& other) const = default;

    [[nodiscard]] constexpr int width() const noexcept { return right - left; }
    [[nodiscard]] constexpr int height() const noexcept { return bottom - top; }
    [[nodiscard]] constexpr bool empty() const noexcept { return width() <= 0 || height() <= 0; }

    [[nodiscard]] constexpr Rect normalized() const noexcept {
        return {
            (std::min)(left, right),
            (std::min)(top, bottom),
            (std::max)(left, right),
            (std::max)(top, bottom),
        };
    }

    [[nodiscard]] constexpr bool contains(Point pt) const noexcept {
        return pt.x >= left && pt.x < right && pt.y >= top && pt.y < bottom;
    }

    [[nodiscard]] constexpr Rect intersect(const Rect& other) const noexcept {
        const Rect r{
            (std::max)(left, other.left),
            (std::max)(top, other.top),
            (std::min)(right, other.right),
            (std::min)(bottom, other.bottom),
        };
        if (r.empty()) {
            return {};
        }
        return r;
    }

    [[nodiscard]] constexpr Rect unionWith(const Rect& other) const noexcept {
        if (empty()) return other;
        if (other.empty()) return *this;
        return {
            (std::min)(left, other.left),
            (std::min)(top, other.top),
            (std::max)(right, other.right),
            (std::max)(bottom, other.bottom),
        };
    }

    [[nodiscard]] constexpr Rect offset(int dx, int dy) const noexcept {
        return { left + dx, top + dy, right + dx, bottom + dy };
    }

    [[nodiscard]] constexpr Rect clampTo(const Rect& bounds) const noexcept {
        return {
            std::clamp(left, bounds.left, bounds.right),
            std::clamp(top, bounds.top, bounds.bottom),
            std::clamp(right, bounds.left, bounds.right),
            std::clamp(bottom, bounds.top, bounds.bottom),
        };
    }

    [[nodiscard]] static constexpr Rect fromWin32(const RECT& r) noexcept {
        return { r.left, r.top, r.right, r.bottom };
    }

    [[nodiscard]] constexpr RECT toWin32() const noexcept {
        return { left, top, right, bottom };
    }
};

enum class HandleHit {
    None,
    Body,
    TopLeft,
    Top,
    TopRight,
    Right,
    BottomRight,
    Bottom,
    BottomLeft,
    Left,
};

inline HandleHit HitTestSelection(const Rect& sel, Point pt, int handleRadiusPx) noexcept {
    if (sel.empty()) {
        return HandleHit::None;
    }

    const int cx = (sel.left + sel.right) / 2;
    const int cy = (sel.top + sel.bottom) / 2;
    const int r2 = handleRadiusPx * handleRadiusPx;

    auto nearPt = [&](int hx, int hy) noexcept {
        const int dx = pt.x - hx;
        const int dy = pt.y - hy;
        return (dx * dx + dy * dy) <= r2;
    };

    if (nearPt(sel.left, sel.top)) return HandleHit::TopLeft;
    if (nearPt(sel.right, sel.top)) return HandleHit::TopRight;
    if (nearPt(sel.right, sel.bottom)) return HandleHit::BottomRight;
    if (nearPt(sel.left, sel.bottom)) return HandleHit::BottomLeft;

    if (sel.width() >= handleRadiusPx * 3) {
        if (nearPt(cx, sel.top)) return HandleHit::Top;
        if (nearPt(cx, sel.bottom)) return HandleHit::Bottom;
    }
    if (sel.height() >= handleRadiusPx * 3) {
        if (nearPt(sel.left, cy)) return HandleHit::Left;
        if (nearPt(sel.right, cy)) return HandleHit::Right;
    }

    // Edge bands for easier resizing even between handles.
    const int edgePad = (std::max)(4, handleRadiusPx / 2);
    if (pt.x >= sel.left - edgePad && pt.x <= sel.right + edgePad &&
        pt.y >= sel.top - edgePad && pt.y <= sel.bottom + edgePad) {
        if (std::abs(pt.x - sel.left) <= edgePad) {
            if (std::abs(pt.y - sel.top) <= edgePad) return HandleHit::TopLeft;
            if (std::abs(pt.y - sel.bottom) <= edgePad) return HandleHit::BottomLeft;
            return HandleHit::Left;
        }
        if (std::abs(pt.x - sel.right) <= edgePad) {
            if (std::abs(pt.y - sel.top) <= edgePad) return HandleHit::TopRight;
            if (std::abs(pt.y - sel.bottom) <= edgePad) return HandleHit::BottomRight;
            return HandleHit::Right;
        }
        if (std::abs(pt.y - sel.top) <= edgePad) return HandleHit::Top;
        if (std::abs(pt.y - sel.bottom) <= edgePad) return HandleHit::Bottom;
        if (sel.contains(pt)) return HandleHit::Body;
    }

    return HandleHit::None;
}

inline Rect ApplyResize(const Rect& startRect, HandleHit handle, Point delta, const Rect& bounds, int minExtent = 4) noexcept {
    if (handle == HandleHit::None || startRect.empty()) {
        return startRect;
    }

    if (handle == HandleHit::Body) {
        const int w = startRect.width();
        const int h = startRect.height();
        int newLeft = startRect.left + delta.x;
        int newTop = startRect.top + delta.y;
        if (!bounds.empty()) {
            const int maxLeft = (std::max)(bounds.left, bounds.right - w);
            const int maxTop = (std::max)(bounds.top, bounds.bottom - h);
            newLeft = std::clamp(newLeft, bounds.left, maxLeft);
            newTop = std::clamp(newTop, bounds.top, maxTop);
        }
        return { newLeft, newTop, newLeft + w, newTop + h };
    }

    Rect r = startRect;
    switch (handle) {
    case HandleHit::TopLeft:
        r.left += delta.x;
        r.top += delta.y;
        break;
    case HandleHit::Top:
        r.top += delta.y;
        break;
    case HandleHit::TopRight:
        r.right += delta.x;
        r.top += delta.y;
        break;
    case HandleHit::Right:
        r.right += delta.x;
        break;
    case HandleHit::BottomRight:
        r.right += delta.x;
        r.bottom += delta.y;
        break;
    case HandleHit::Bottom:
        r.bottom += delta.y;
        break;
    case HandleHit::BottomLeft:
        r.left += delta.x;
        r.bottom += delta.y;
        break;
    case HandleHit::Left:
        r.left += delta.x;
        break;
    default:
        break;
    }

    if (!bounds.empty()) {
        r = r.clampTo(bounds);
    }

    // Prevent inversion during handle resize while respecting minExtent.
    if (handle == HandleHit::TopLeft || handle == HandleHit::Left || handle == HandleHit::BottomLeft) {
        if (r.right - r.left < minExtent) {
            r.left = r.right - minExtent;
        }
    } else if (handle == HandleHit::TopRight || handle == HandleHit::Right || handle == HandleHit::BottomRight) {
        if (r.right - r.left < minExtent) {
            r.right = r.left + minExtent;
        }
    }

    if (handle == HandleHit::TopLeft || handle == HandleHit::Top || handle == HandleHit::TopRight) {
        if (r.bottom - r.top < minExtent) {
            r.top = r.bottom - minExtent;
        }
    } else if (handle == HandleHit::BottomLeft || handle == HandleHit::Bottom || handle == HandleHit::BottomRight) {
        if (r.bottom - r.top < minExtent) {
            r.bottom = r.top + minExtent;
        }
    }

    if (!bounds.empty()) {
        r = r.clampTo(bounds);
    }
    return r;
}

} // namespace ksnap
