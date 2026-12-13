#pragma once

#include "capture/color_picker.h"
#include "capture/desktop_capture.h"
#include "capture/window_snap.h"
#include "core/app_args.h"
#include "core/config.h"
#include "markup/markup_model.h"
#include "ocr/winrt_ocr.h"
#include "overlay/overlay_renderer.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>

namespace ksnap {

struct OverlayOutcome {
    bool captured = false;
    bool copiedToClipboard = false;
    std::wstring savedPath;

    bool startRecording = false;
    HMONITOR recordMonitor = nullptr;
    Rect recordMonitorBounds{};
    Rect recordCropRect{};
};

class OverlaySession {
public:
    struct ScalarAnim {
        float start = 0.0f;
        float target = 0.0f;
        float durationMs = 150.0f;
        ULONGLONG startTick = 0;
        bool active = false;
        bool cubic = true;
    };

    OverlaySession(
        HINSTANCE hInstance,
        const DesktopSnapshot& snapshot,
        const std::vector<WindowSnapTarget>& windows,
        AppConfig& config,
        const LaunchOptions& launchOpts,
        bool ifeoInstalled);
    ~OverlaySession();

    OverlaySession(const OverlaySession&) = delete;
    OverlaySession& operator=(const OverlaySession&) = delete;

    // Creates per-monitor windows, renders first frame, and runs message loop until export or cancel.
    OverlayOutcome run();

private:
    enum class DragKind {
        None,
        NewRect,
        FreeformDraw,
        MoveOrResize,
        MarkupDraw,
        OcrWordRange,
        OcrMarquee,
        ButtonPress,
    };

    struct ExportRequest {
        bool copyClipboard = false;
        bool saveDisk = false;
        Rect cropRect;
    };

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(HWND hwnd, size_t monitorIndex, UINT msg, WPARAM wParam, LPARAM lParam);

    Point toGlobalPoint(size_t monitorIndex, LPARAM lParam) const noexcept;
    const MonitorCapture* monitorAt(Point pt) const noexcept;
    OverlayControlId hitTestControls(Point pt) const;

    void syncViewState();
    void ensureUiAnimTimer();
    void renderActiveMonitor();
    void startScalarAnim(ScalarAnim& anim, float currentVal, float targetVal, float durationMs, bool cubic);
    void setFormDropdownOpen(bool open);
    void setMarkupActive(bool active);
    void updateLoupeSample(Point globalPt, bool snapOffset = false);
    void setMode(CaptureMode mode);
    void toggleMarkup();
    void commitEditingText();
    void cancelEditingText();
    void enterTextExtractorMode(bool useCurrentSelection);
    void exitTextExtractorMode();
    void handleOcrScanComplete(uint64_t generation);
    void joinOcrThread();

    int hitTestOcrWord(Point globalPt, int padPx = 2) const noexcept;
    int findNearestOcrWord(Point globalPt) const noexcept;
    bool hasSelectedOcrWords() const noexcept;
    void selectOcrWordRange(int a, int b);
    void selectOcrWordsInRect(const Rect& rect);
    void clearOcrWordSelection();

    void updateHover(Point globalPt);
    void onMouseDown(HWND hwnd, size_t monitorIndex, Point globalPt, bool isDoubleClick);
    void onMouseMove(HWND hwnd, size_t monitorIndex, Point globalPt);
    void onMouseUp(HWND hwnd, Point globalPt);
    void onMouseWheel(short delta);
    void onKeyDown(WPARAM vk);
    void onChar(wchar_t ch);
    void onTimer(HWND hwnd, UINT_PTR timerId);

    void handleControlClick(OverlayControlId id);
    void triggerIfeoInstall();
    void finishWithExport(bool copyClipboard, bool saveDisk);
    void finishWithRecording();
    void finishWithTextCopy(const std::wstring& text);
    void cancelAndClose();
    void destroyWindows();
    void showWindows(bool show);
    void updateCursorForPoint(Point globalPt);

    HINSTANCE hInstance_ = nullptr;
    const DesktopSnapshot& snapshot_;
    const std::vector<WindowSnapTarget>& windows_;
    AppConfig& config_;
    CaptureMode initialMode_;
    OverlayTheme theme_{};
    bool ifeoInstalled_ = false;

    std::vector<HWND> hwnds_;
    OverlayRenderer renderer_;
    OverlayViewState state_;

    DragKind dragKind_ = DragKind::None;
    HandleHit activeHandle_ = HandleHit::None;
    Point dragStartPt_{};
    Rect dragStartRect_{};
    OverlayControlId pressedBtn_ = OverlayControlId::None;

    // Freeform lasso vertices
    std::vector<Point> freeformPoints_;

    // Quick Markup state
    MarkupStack markupStack_;
    MarkupStroke activeStroke_{};
    bool hasActiveStroke_ = false;
    bool editingText_ = false;
    float markupStrokeWidth_ = 3.5f;

    // Text Extractor async & interactive selection state
    std::atomic<uint64_t> ocrGeneration_{ 0 };
    std::mutex ocrResultMutex_;
    OcrOutcome pendingOcrResult_{};
    std::thread ocrThread_;
    std::vector<OcrLineBox> ocrLines_;
    std::vector<bool> ocrWordSelected_;
    int ocrTotalWords_ = 0;
    int ocrAnchorWordIdx_ = -1;
    Rect ocrScopeRect_{};

    // Draw & Hold tracking
    ULONGLONG lastMoveTick_ = 0;
    Point holdAnchorPt_{};
    bool drawHoldSnapped_ = false;

    // Unified Fluent UI animations (Form dropdown, Quick Markup, Text Extractor OCR, Color Picker / Loupe)
    ScalarAnim dropdownAnim_{};
    ScalarAnim markupAnim_{};
    ScalarAnim textExtractAnim_{};
    ScalarAnim ocrResultsAnim_{};
    ScalarAnim loupeAnim_{};
    bool prevShowLoupe_ = false;
    bool uiAnimTimerRunning_ = false;
    PointF loupeTargetOffset_{};
    ULONGLONG lastUiAnimTick_ = 0;

    bool finished_ = false;
    bool hasPendingExport_ = false;
    bool hasPendingRecord_ = false;
    ExportRequest pendingExport_{};
    Rect pendingRecordCrop_{};
    std::wstring pendingTextCopy_;
};

} // namespace ksnap
