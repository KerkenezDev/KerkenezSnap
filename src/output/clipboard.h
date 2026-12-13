#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ksnap {

// Copies image to Windows clipboard using concrete HGLOBAL buffers for both
// registered "PNG" format and CF_DIBV5 so data persists after process exit.
bool CopyImageToClipboard(const uint8_t* bgra, int width, int height, const std::vector<uint8_t>& pngBytes);

// Copies UTF-16 text to Windows clipboard using concrete CF_UNICODETEXT HGLOBAL.
bool CopyTextToClipboard(const std::wstring& text);

} // namespace ksnap
