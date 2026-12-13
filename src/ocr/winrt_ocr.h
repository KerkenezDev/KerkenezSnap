#pragma once

#include "core/geometry.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ksnap {

enum class OcrStatus {
    Success,
    NoTextFound,
    NoLanguagePack,
    ImageTooLarge,
    EngineError,
};

struct OcrWordBox {
    std::wstring text;
    Rect bounds;
    int lineIndex = 0;
    int wordIndex = 0;
};

struct OcrLineBox {
    std::wstring text;
    Rect bounds;
    std::vector<OcrWordBox> words;
};

struct OcrOutcome {
    OcrStatus status = OcrStatus::EngineError;
    std::wstring text;
    std::wstring message;
    std::vector<OcrLineBox> lines;
};

// Lazily invokes Windows 11 native Windows.Media.Ocr.OcrEngine on demand.
// Applies edge padding, WIC high-quality cubic upscaling, and dark-mode contrast fallback.
// Maps returned word/line bounds into virtual-desktop coordinates using origin.
OcrOutcome ExtractTextFromBgra(
    const uint8_t* bgra,
    int width,
    int height,
    Point origin = { 0, 0 });

// Formats either all detected words (when wordSelectedMask == nullptr) or selected words
// in reading order, preserving line breaks or joining lines with spaces.
std::wstring FormatOcrWords(
    const std::vector<OcrLineBox>& lines,
    const std::vector<bool>* wordSelectedMask,
    bool removeLineBreaks);

} // namespace ksnap
