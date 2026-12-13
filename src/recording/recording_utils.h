#pragma once

#include "core/geometry.h"

#include <string>

namespace ksnap {

// Snaps a capture selection inside monitor/desktop bounds to even width and height
// (minimum 16x16 when bounds allow) as required by H.264/HEVC NV12 hardware encoders.
Rect SnapRectToEvenDimensions(const Rect& selection, const Rect& bounds) noexcept;

// Generates KerkenezSnap_YYYY-MM-DD_HH-mm-ss.mp4 (with numeric suffix on collision).
std::wstring GenerateVideoPath(const std::wstring& directory);

} // namespace ksnap
