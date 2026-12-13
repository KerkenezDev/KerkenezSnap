#pragma once

#include "core/geometry.h"

#include <array>
#include <cstdint>
#include <d2d1.h>
#include <string>
#include <vector>

namespace ksnap {

enum class MarkupTool {
    Pen,
    Highlighter,
    Arrow,
    Rectangle,
    Ellipse,
    Text,
    Mosaic,
    Blur,
};

enum class SnappedShapeKind {
    None,
    Line,
    Arrow,
    Rectangle,
    Ellipse,
};

struct MarkupStroke {
    MarkupTool tool = MarkupTool::Pen;
    D2D1_COLOR_F color = D2D1::ColorF(0xE8 / 255.0f, 0x11 / 255.0f, 0x23 / 255.0f, 1.0f);
    float strokeWidth = 3.5f;
    std::vector<PointF> points;
    RectF bounds{};
    std::wstring text;
    SnappedShapeKind snappedKind = SnappedShapeKind::None;
    PointF snapStart{};
    PointF snapEnd{};
};

inline constexpr std::array<D2D1_COLOR_F, 6> kMarkupPalette = {
    D2D1_COLOR_F{ 0xEF / 255.0f, 0x44 / 255.0f, 0x44 / 255.0f, 1.0f }, // Red
    D2D1_COLOR_F{ 0xF5 / 255.0f, 0x9E / 255.0f, 0x0B / 255.0f, 1.0f }, // Amber / Yellow
    D2D1_COLOR_F{ 0x10 / 255.0f, 0xB9 / 255.0f, 0x81 / 255.0f, 1.0f }, // Emerald Green
    D2D1_COLOR_F{ 0x3B / 255.0f, 0x82 / 255.0f, 0xF6 / 255.0f, 1.0f }, // Blue
    D2D1_COLOR_F{ 0xEC / 255.0f, 0x48 / 255.0f, 0x99 / 255.0f, 1.0f }, // Pink
    D2D1_COLOR_F{ 0xF4 / 255.0f, 0xF5 / 255.0f, 0xF9 / 255.0f, 1.0f }, // Crisp White
};

class MarkupStack {
public:
    void push(MarkupStroke stroke);
    bool undo();
    bool redo();
    void clear();

    [[nodiscard]] bool canUndo() const noexcept { return !undoStack_.empty(); }
    [[nodiscard]] bool canRedo() const noexcept { return !redoStack_.empty(); }
    [[nodiscard]] const std::vector<MarkupStroke>& strokes() const noexcept { return undoStack_; }

private:
    std::vector<MarkupStroke> undoStack_;
    std::vector<MarkupStroke> redoStack_;
};

// Draw & Hold shape recognition (~400ms stationary pointer check).
bool TryRecognizeDrawAndHoldShape(const std::vector<PointF>& pts, MarkupStroke& inOutStroke);

// Destructive pixel redaction helpers operating in crop-local BGRA coordinates.
void ApplyMosaicToBgra(uint8_t* bgra, int width, int height, const Rect& localRect, int blockSize = 12);
void ApplyBoxBlurToBgra(uint8_t* bgra, int width, int height, const Rect& localRect, int radius = 8);

} // namespace ksnap
