#pragma once

#include "capture/color_picker.h"
#include "capture/desktop_capture.h"
#include "core/config.h"
#include "core/geometry.h"
#include "markup/markup_model.h"
#include "ocr/winrt_ocr.h"
#include "overlay/theme.h"

#include <d2d1.h>
#include <dwrite.h>
#include <memory>
#include <string>
#include <vector>
#include <windows.h>
#include <wrl/client.h>

namespace ksnap {

enum class OverlayControlId {
    None,
    ToggleSnip,
    ToggleVideo,
    FormDropdown,
    ToggleMarkup,
    ModeColorPicker,
    ToggleTextExtract,
    ToolbarClose,

    FormMenuRectangle,
    FormMenuWindow,
    FormMenuFullScreen,
    FormMenuFreeform,

    TextBarBack,
    TextBarCopyAll,
    TextBarCopySelected,
    TextBarRemoveLineBreaks,

    ActionCopy,
    ActionSave,
    ActionCopyAndSave,
    ActionMarkup,
    ActionOcr,
    ActionRecord,
    ActionDiscard,

    MarkupPen,
    MarkupHighlighter,
    MarkupArrow,
    MarkupRect,
    MarkupEllipse,
    MarkupText,
    MarkupMosaic,
    MarkupBlur,
    MarkupUndo,
    MarkupRedo,
    MarkupColor0,
    MarkupColor1,
    MarkupColor2,
    MarkupColor3,
    MarkupColor4,
    MarkupColor5,

    IfeoEnable,
    IfeoNotNow,
    IfeoDismissForever,
};

struct ControlHitRect {
    OverlayControlId id = OverlayControlId::None;
    Rect rect;
};

struct ToolbarLayout {
    Rect pillRect;
    Rect segmentTrackRect;
    std::vector<ControlHitRect> buttons;
};

struct FormDropdownLayout {
    Rect menuRect;
    std::vector<ControlHitRect> items;
};

struct TextExtractBarLayout {
    Rect barRect;
    std::vector<ControlHitRect> buttons;
};

struct ActionBarLayout {
    Rect barRect;
    std::vector<ControlHitRect> buttons;
};

struct MarkupBarLayout {
    Rect barRect;
    std::vector<ControlHitRect> buttons;
};

struct IfeoCardLayout {
    Rect cardRect;
    std::vector<ControlHitRect> buttons;
};

struct OverlayViewState {
    CaptureMode mode = CaptureMode::Rectangle;
    CaptureMode activeForm = CaptureMode::Rectangle;
    bool hasSelection = false;
    bool isDragging = false;
    bool showHandles = false;
    bool showDimensionBadge = true;
    Rect activeRect;
    std::wstring selectionLabel;
    HMONITOR activeMonitor = nullptr;
    HMONITOR ifeoCardMonitor = nullptr;
    bool showIfeoCard = false;
    bool usesProtocolSetup = false;
    std::wstring toastMessage;
    OverlayControlId hoveredControl = OverlayControlId::None;
    OverlayControlId pressedControl = OverlayControlId::None;

    // Toolbar flyout states
    bool formDropdownOpen = false;
    float formDropdownProgress = 0.0f;
    bool textExtractMode = false;

    // Text Extractor interactive state
    bool ocrScanning = false;
    bool ocrRemoveLineBreaks = false;
    float textExtractProgress = 0.0f;
    float ocrResultsProgress = 0.0f;
    float ocrScanPulsePhase = 0.0f;
    const std::vector<OcrLineBox>* ocrLines = nullptr;
    const std::vector<bool>* ocrWordSelected = nullptr;
    int ocrHoveredWordFlatIndex = -1;
    bool ocrDraggingBox = false;
    Rect ocrDragRect;
    Rect ocrScopeRect;

    // Freeform lasso state
    const std::vector<Point>* freeformPoints = nullptr;
    bool freeformClosed = false;

    // Magnifier / Color Picker state
    bool showLoupe = false;
    float loupeProgress = 0.0f;
    bool hasLoupeDisplayPos = false;
    PointF loupeDisplayPos{};
    bool isColorPickerMode = false;
    Point cursorPos{};
    int loupeZoom = 4;
    ColorFormat colorFormat = ColorFormat::Hex;
    RgbColor sampledColor{};

    // Quick Markup / Recording state
    bool recordMode = false;
    bool markupActive = false;
    float markupBarProgress = 0.0f;
    MarkupTool markupTool = MarkupTool::Pen;
    int selectedColorIndex = 0;
    const std::vector<MarkupStroke>* committedStrokes = nullptr;
    const MarkupStroke* activeStroke = nullptr;
    bool showTextCaret = false;
    bool canUndo = false;
    bool canRedo = false;
};

ToolbarLayout ComputeToolbarLayout(const MonitorCapture& mon);
FormDropdownLayout ComputeFormDropdownLayout(const MonitorCapture& mon);
TextExtractBarLayout ComputeTextExtractBarLayout(const MonitorCapture& mon);
ActionBarLayout ComputeActionBarLayout(const Rect& sel, const MonitorCapture& mon, bool recordMode = false);
MarkupBarLayout ComputeMarkupBarLayout(const MonitorCapture& mon);
IfeoCardLayout ComputeIfeoCardLayout(const MonitorCapture& mon);
RectF ComputeLoupeBoxRect(Point cursorPos, const MonitorCapture& mon, bool isColorPickerMode);

class OverlayRenderer {
public:
    OverlayRenderer() = default;
    ~OverlayRenderer();

    OverlayRenderer(const OverlayRenderer&) = delete;
    OverlayRenderer& operator=(const OverlayRenderer&) = delete;

    bool initialize(
        const DesktopSnapshot& snapshot,
        const std::vector<HWND>& monitorWindows,
        const OverlayTheme& theme);
    void setTheme(const OverlayTheme& theme);
    void renderMonitor(size_t monitorIndex, const OverlayViewState& state);
    void presentMonitorToDc(size_t monitorIndex, HDC targetDc, const OverlayViewState& state);
    void renderAll(const OverlayViewState& state);
    void shutdown();

private:
    struct MonitorTarget {
        const MonitorCapture* capture = nullptr;
        HWND hwnd = nullptr;
        float dpiScale = 1.0f;
        HDC memDc = nullptr;
        HBITMAP dibBitmap = nullptr;
        HGDIOBJ oldBitmap = nullptr;
        void* dibBits = nullptr;
        int width = 0;
        int height = 0;
        bool hasRendered = false;
        Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> dc;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> frozenBitmap;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> blurredBitmap;
        Microsoft::WRL::ComPtr<ID2D1Layer> panelLayer;
        Microsoft::WRL::ComPtr<ID2D1Layer> animLayer;

        MonitorTarget() = default;
        ~MonitorTarget();
        MonitorTarget(const MonitorTarget&) = delete;
        MonitorTarget& operator=(const MonitorTarget&) = delete;
    };

    bool createDeviceResources();
    bool createMonitorTarget(const MonitorCapture& mon, HWND hwnd, MonitorTarget& out);
    void drawPanelShadow(ID2D1RenderTarget* dc, const D2D1_ROUNDED_RECT& rrect, float scale);
    void drawFluentPanel(
        MonitorTarget& mt,
        const D2D1_ROUNDED_RECT& rrect,
        const D2D1_COLOR_F& tint,
        const D2D1_COLOR_F& border,
        float borderWidth,
        bool withShadow = true);
    void drawSelectionOverlay(MonitorTarget& mt, const OverlayViewState& state);
    void drawFreeformOverlay(MonitorTarget& mt, const OverlayViewState& state);
    void drawToolbar(MonitorTarget& mt, const OverlayViewState& state);
    void drawTextExtractBar(MonitorTarget& mt, const OverlayViewState& state);
    void drawTextExtractorOverlay(MonitorTarget& mt, const OverlayViewState& state);
    void drawFormDropdown(MonitorTarget& mt, const OverlayViewState& state);
    void drawMarkupBar(MonitorTarget& mt, const OverlayViewState& state);
    void drawControlTooltip(MonitorTarget& mt, const Rect& anchorBar, const std::vector<ControlHitRect>& buttons, OverlayControlId hovered);
    void drawActionBar(MonitorTarget& mt, const OverlayViewState& state);
    void drawMagnifierLoupe(MonitorTarget& mt, const OverlayViewState& state);
    void drawIfeoCard(MonitorTarget& mt, const OverlayViewState& state);
    void drawToast(MonitorTarget& mt, const OverlayViewState& state);
    void drawFluentIconGlyph(ID2D1RenderTarget* dc, wchar_t ch, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect, ID2D1Brush* brush, float scale);
    void drawTextExtractGlyph(ID2D1RenderTarget* dc, const D2D1_RECT_F& iconRect, ID2D1Brush* brush, float scale);
    void drawModeGlyph(ID2D1RenderTarget* dc, OverlayControlId id, const D2D1_RECT_F& iconRect, ID2D1Brush* brush, float scale, CaptureMode activeForm = CaptureMode::Rectangle);

    const DesktopSnapshot* snapshot_ = nullptr;
    OverlayTheme theme_{};
    bool hasFluentIconFont_ = false;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwriteFactory_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textRegular_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textSemibold_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textSmall_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textBadge_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> iconFormat_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> iconSmallFormat_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> iconMenuFormat_;
    std::vector<std::unique_ptr<MonitorTarget>> targets_;
};

} // namespace ksnap
