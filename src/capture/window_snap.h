#pragma once

#include "core/geometry.h"

#include <string>
#include <vector>
#include <windows.h>

namespace ksnap {

struct WindowSnapTarget {
    HWND hwnd = nullptr;
    Rect bounds;
    std::wstring title;
};

// Enumerates visible, non-cloaked top-level windows in Z-order (topmost first).
std::vector<WindowSnapTarget> EnumerateSnapWindows(const Rect& virtualBounds);

// Returns the topmost window target containing pt, or nullptr.
const WindowSnapTarget* FindWindowAtPoint(const std::vector<WindowSnapTarget>& targets, Point pt) noexcept;

} // namespace ksnap
