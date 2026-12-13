#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ksnap {

// Encodes top-down BGRA8 pixels to PNG bytes in memory using WIC.
bool EncodePngWic(const uint8_t* bgra, int width, int height, std::vector<uint8_t>& outPng);

// Builds a bottom-up CF_DIBV5 buffer (BITMAPV5HEADER + BGRA pixels) for legacy clipboard consumers.
bool BuildDibV5(const uint8_t* bgra, int width, int height, std::vector<uint8_t>& outDib);

// Generates KerkenezSnap_YYYY-MM-DD_HH-mm-ss.png (with numeric suffix on collision).
std::wstring GenerateScreenshotPath(const std::wstring& directory);

// Creates parent directories if needed, writes bytes, and flushes buffers to disk.
bool WriteFileFlushed(const std::wstring& path, const std::vector<uint8_t>& bytes);

} // namespace ksnap
