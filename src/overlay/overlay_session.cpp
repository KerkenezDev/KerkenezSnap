#include "overlay/overlay_session.h"

#include "capture/freeform_mask.h"
#include "integration/ifeo.h"
#include "markup/markup_renderer.h"
#include "ocr/winrt_ocr.h"
#include "output/clipboard.h"
#include "output/image_export.h"

#include <algorithm>
#include <cmath>
#include <windowsx.h>

namespace ksnap {
namespace {

constexpr const wchar_t* kOverlayWindowClass = L"KerkenezSnapOverlayWnd";
constexpr UINT_PTR kTimerDrawHoldId = 101;
constexpr UINT_PTR kTimerTextCaretId = 102;
constexpr UINT_PTR kTimerUiAnimId = 103;
constexpr UINT kMsgOcrComplete = WM_APP + 10;

bool StepScalarAnim(OverlaySession::ScalarAnim& anim, ULONGLONG now, float& outValue) noexcept {
    if (!anim.active) return false;
    const ULONGLONG elapsed = (now >= anim.startTick) ? (now - anim.startTick) : 0;
    const float rawT = std::clamp(static_cast<float>(elapsed) / (std::max)(1.0f, anim.durationMs), 0.0f, 1.0f);
    const float invT = 1.0f - rawT;
    const float eased = anim.cubic ? (1.0f - invT * invT * invT) : (1.0f - invT * invT);
    outValue = anim.start + (anim.target - anim.start) * eased;
    if (rawT >= 1.0f) {
        outValue = anim.target;
        anim.active = false;
    }
    return true;
}

struct WindowBinding {
    OverlaySession* session = nullptr;
    size_t monitorIndex = 0;
};

} // namespace

OverlaySession::OverlaySession(
    HINSTANCE hInstance,
    const DesktopSnapshot& snapshot,
    const std::vector<WindowSnapTarget>& windows,
    AppConfig& config,
    const LaunchOptions& launchOpts,
    bool ifeoInstalled)
    : hInstance_(hInstance)
    , snapshot_(snapshot)
    , windows_(windows)
    , config_(config)
    , initialMode_(config.lastMode)
    , theme_(ResolveOverlayTheme(launchOpts.themeOverride.value_or(config.theme)))
    , ifeoInstalled_(ifeoInstalled) {

    state_.mode = launchOpts.modeOverride.value_or(config.lastMode);
    if (state_.mode == CaptureMode::ColorPicker) {
        state_.activeForm = CaptureMode::Rectangle;
    } else {
        state_.activeForm = state_.mode;
    }
    state_.recordMode = launchOpts.startInRecordMode;
    if (state_.recordMode && (state_.mode == CaptureMode::ColorPicker || state_.mode == CaptureMode::Freeform)) {
        state_.mode = CaptureMode::Rectangle;
        state_.activeForm = CaptureMode::Rectangle;
    }
    if (launchOpts.startInTextExtractMode) {
        state_.textExtractMode = true;
        state_.recordMode = false;
        state_.ocrScanning = true;
    }
    state_.showDimensionBadge = config.showDimensionBadge;
    state_.usesProtocolSetup = GetIfeoStatus().usesMsScreenClipAppX;
    state_.showIfeoCard = !launchOpts.launchedViaIfeo && !launchOpts.launchedViaUri && !ifeoInstalled && !config.ifeoPromptDismissed;

    POINT cursorPt{};
    GetCursorPos(&cursorPt);
    const MonitorCapture* curMon = snapshot_.findMonitorAt({ cursorPt.x, cursorPt.y });
    if (!curMon) curMon = snapshot_.findPrimaryMonitor();
    if (curMon) state_.activeMonitor = curMon->hmon;

    const MonitorCapture* priMon = snapshot_.findPrimaryMonitor();
    if (priMon) state_.ifeoCardMonitor = priMon->hmon;

    updateLoupeSample({ cursorPt.x, cursorPt.y }, true);
    updateHover({ cursorPt.x, cursorPt.y });
    syncViewState();
    state_.loupeProgress = state_.showLoupe ? 1.0f : 0.0f;
    prevShowLoupe_ = state_.showLoupe;
}

OverlaySession::~OverlaySession() {
    destroyWindows();
}

LRESULT CALLBACK OverlaySession::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }

    auto* binding = reinterpret_cast<WindowBinding*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (binding && binding->session) {
        return binding->session->handleMessage(hwnd, binding->monitorIndex, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

Point OverlaySession::toGlobalPoint(size_t monitorIndex, LPARAM lParam) const noexcept {
    const auto& bounds = snapshot_.monitors[monitorIndex].bounds;
    return {
        bounds.left + GET_X_LPARAM(lParam),
        bounds.top + GET_Y_LPARAM(lParam),
    };
}

const MonitorCapture* OverlaySession::monitorAt(Point pt) const noexcept {
    return snapshot_.findMonitorAt(pt);
}

void OverlaySession::syncViewState() {
    state_.freeformPoints = &freeformPoints_;
    state_.committedStrokes = &markupStack_.strokes();
    state_.activeStroke = hasActiveStroke_ ? &activeStroke_ : nullptr;
    state_.canUndo = markupStack_.canUndo();
    state_.canRedo = markupStack_.canRedo();
    state_.isColorPickerMode = (state_.mode == CaptureMode::ColorPicker);

    const bool draggingResize =
        (dragKind_ == DragKind::NewRect) ||
        (dragKind_ == DragKind::MoveOrResize && activeHandle_ != HandleHit::Body);
    state_.showLoupe = !state_.textExtractMode && (state_.isColorPickerMode || (config_.showMagnifierOnResize && draggingResize));
    state_.showHandles = !state_.textExtractMode && state_.hasSelection && !state_.isDragging && !state_.markupActive && state_.mode != CaptureMode::Freeform;
    state_.ocrLines = &ocrLines_;
    state_.ocrWordSelected = &ocrWordSelected_;
    state_.ocrScopeRect = ocrScopeRect_;

    if (state_.showLoupe != prevShowLoupe_) {
        prevShowLoupe_ = state_.showLoupe;
        if (state_.showLoupe) {
            updateLoupeSample(state_.cursorPos, true);
            startScalarAnim(loupeAnim_, state_.loupeProgress, 1.0f, 140.0f, true);
        } else {
            startScalarAnim(loupeAnim_, state_.loupeProgress, 0.0f, 90.0f, false);
        }
    }
}

void OverlaySession::ensureUiAnimTimer() {
    if (!hwnds_.empty()) {
        if (lastUiAnimTick_ == 0) {
            lastUiAnimTick_ = GetTickCount64();
        }
        SetTimer(hwnds_.front(), kTimerUiAnimId, 16, nullptr);
    }
}

void OverlaySession::startScalarAnim(ScalarAnim& anim, float currentVal, float targetVal, float durationMs, bool cubic) {
    if (hwnds_.empty()) {
        anim.active = false;
        return;
    }
    anim.start = currentVal;
    anim.target = targetVal;
    anim.durationMs = durationMs;
    anim.startTick = GetTickCount64();
    anim.cubic = cubic;
    anim.active = true;
    ensureUiAnimTimer();
}

void OverlaySession::updateLoupeSample(Point globalPt, bool snapPosition) {
    state_.cursorPos = globalPt;
    snapshot_.samplePixelRgb(globalPt, state_.sampledColor.r, state_.sampledColor.g, state_.sampledColor.b);

    const MonitorCapture* mon = monitorAt(globalPt);
    if (!mon) mon = snapshot_.findPrimaryMonitor();
    if (!mon) return;

    const RectF box = ComputeLoupeBoxRect(globalPt, *mon, state_.isColorPickerMode);
    loupeTargetPos_ = { box.left, box.top };
    if (snapPosition || !state_.hasLoupeDisplayPos) {
        state_.loupeDisplayPos = loupeTargetPos_;
        state_.hasLoupeDisplayPos = true;
    } else if (state_.showLoupe) {
        const float dx = loupeTargetPos_.x - state_.loupeDisplayPos.x;
        const float dy = loupeTargetPos_.y - state_.loupeDisplayPos.y;
        if (dx * dx + dy * dy > 0.25f) {
            ensureUiAnimTimer();
        }
    }
}

OverlayControlId OverlaySession::hitTestControls(Point pt) const {
    const MonitorCapture* mon = monitorAt(pt);
    if (!mon) return OverlayControlId::None;

    if (mon->hmon == state_.activeMonitor) {
        if (state_.textExtractMode) {
            const TextExtractBarLayout tb = ComputeTextExtractBarLayout(*mon);
            if (tb.barRect.contains(pt)) {
                for (const auto& btn : tb.buttons) {
                    if (btn.rect.contains(pt)) return btn.id;
                }
                return OverlayControlId::None;
            }
            return OverlayControlId::None;
        }
        if (state_.formDropdownOpen) {
            const FormDropdownLayout dl = ComputeFormDropdownLayout(*mon);
            if (dl.menuRect.contains(pt)) {
                for (const auto& item : dl.items) {
                    if (item.rect.contains(pt)) return item.id;
                }
                return OverlayControlId::None;
            }
        }
        const ToolbarLayout tb = ComputeToolbarLayout(*mon);
        if (tb.pillRect.contains(pt)) {
            for (const auto& btn : tb.buttons) {
                if (btn.rect.contains(pt)) return btn.id;
            }
            return OverlayControlId::None;
        }
        if (state_.markupActive) {
            const MarkupBarLayout mb = ComputeMarkupBarLayout(*mon);
            if (mb.barRect.contains(pt)) {
                for (const auto& btn : mb.buttons) {
                    if (btn.rect.contains(pt)) return btn.id;
                }
                return OverlayControlId::None;
            }
        }
    }

    if (!state_.textExtractMode && state_.hasSelection && !state_.isDragging) {
        const Rect fullSel = state_.activeRect.normalized();
        Point anchorPt{ fullSel.right - 1, fullSel.bottom - 1 };
        const bool showBarHere = mon->bounds.contains(anchorPt) || (state_.activeMonitor == mon->hmon && !fullSel.intersect(mon->bounds).empty());
        if (showBarHere && !fullSel.intersect(mon->bounds).empty()) {
            const ActionBarLayout ab = ComputeActionBarLayout(fullSel, *mon, state_.recordMode);
            if (ab.barRect.contains(pt)) {
                for (const auto& btn : ab.buttons) {
                    if (btn.rect.contains(pt)) return btn.id;
                }
                return OverlayControlId::None;
            }
        }
    }

    if (state_.showIfeoCard && mon->hmon == state_.ifeoCardMonitor) {
        const IfeoCardLayout ic = ComputeIfeoCardLayout(*mon);
        if (ic.cardRect.contains(pt)) {
            for (const auto& btn : ic.buttons) {
                if (btn.rect.contains(pt)) return btn.id;
            }
        }
    }

    return OverlayControlId::None;
}

void OverlaySession::setFormDropdownOpen(bool open) {
    if (state_.formDropdownOpen == open && !dropdownAnim_.active) {
        state_.formDropdownProgress = open ? 1.0f : 0.0f;
        return;
    }
    state_.formDropdownOpen = open;
    const float target = open ? 1.0f : 0.0f;
    if (hwnds_.empty()) {
        state_.formDropdownProgress = target;
        dropdownAnim_.active = false;
        return;
    }
    startScalarAnim(dropdownAnim_, state_.formDropdownProgress, target, open ? 150.0f : 100.0f, open);
}

void OverlaySession::setMarkupActive(bool active) {
    if (state_.markupActive == active && !markupAnim_.active) {
        state_.markupBarProgress = active ? 1.0f : 0.0f;
        return;
    }
    state_.markupActive = active;
    const float target = active ? 1.0f : 0.0f;
    if (hwnds_.empty()) {
        state_.markupBarProgress = target;
        markupAnim_.active = false;
        return;
    }
    startScalarAnim(markupAnim_, state_.markupBarProgress, target, active ? 160.0f : 110.0f, active);
}

void OverlaySession::setMode(CaptureMode mode) {
    commitEditingText();
    state_.mode = mode;
    if (mode != CaptureMode::ColorPicker) {
        state_.activeForm = mode;
    }
    setFormDropdownOpen(false);
    state_.hasSelection = false;
    state_.isDragging = false;
    state_.activeRect = {};
    state_.selectionLabel.clear();
    freeformPoints_.clear();
    state_.freeformClosed = false;
    markupStack_.clear();
    hasActiveStroke_ = false;
    if (mode == CaptureMode::ColorPicker) {
        setMarkupActive(false);
        state_.textExtractMode = false;
        state_.recordMode = false;
    }

    POINT pt{};
    GetCursorPos(&pt);
    updateLoupeSample({ pt.x, pt.y }, mode == CaptureMode::ColorPicker);
    updateHover({ pt.x, pt.y });
    syncViewState();
}

void OverlaySession::toggleMarkup() {
    if (state_.mode == CaptureMode::ColorPicker) {
        return;
    }
    commitEditingText();
    setMarkupActive(!state_.markupActive);
    syncViewState();
}

void OverlaySession::commitEditingText() {
    if (!editingText_) return;
    editingText_ = false;
    state_.showTextCaret = false;
    if (!hwnds_.empty()) {
        KillTimer(hwnds_.front(), kTimerTextCaretId);
    }
    if (hasActiveStroke_ && !activeStroke_.text.empty()) {
        markupStack_.push(std::move(activeStroke_));
    }
    hasActiveStroke_ = false;
    syncViewState();
}

void OverlaySession::cancelEditingText() {
    if (!editingText_) return;
    editingText_ = false;
    state_.showTextCaret = false;
    if (!hwnds_.empty()) {
        KillTimer(hwnds_.front(), kTimerTextCaretId);
    }
    hasActiveStroke_ = false;
    syncViewState();
}

void OverlaySession::joinOcrThread() {
    ocrGeneration_.fetch_add(1, std::memory_order_acq_rel);
    if (ocrThread_.joinable()) {
        ocrThread_.join();
    }
}

void OverlaySession::enterTextExtractorMode(bool useCurrentSelection) {
    commitEditingText();
    joinOcrThread();

    state_.textExtractMode = true;
    state_.recordMode = false;
    setMarkupActive(false);
    setFormDropdownOpen(false);
    state_.ocrScanning = true;
    state_.ocrHoveredWordFlatIndex = -1;
    state_.ocrDraggingBox = false;
    state_.ocrResultsProgress = 0.0f;
    ocrResultsAnim_.active = false;
    state_.ocrScanPulsePhase = 0.0f;
    state_.toastMessage.clear();
    startScalarAnim(textExtractAnim_, state_.textExtractProgress, 1.0f, 180.0f, true);

    ocrLines_.clear();
    ocrWordSelected_.clear();
    ocrTotalWords_ = 0;
    ocrAnchorWordIdx_ = -1;

    Rect scopeRect;
    if (useCurrentSelection && state_.hasSelection) {
        scopeRect = state_.activeRect.normalized().clampTo(snapshot_.virtualBounds);
    }
    ocrScopeRect_ = scopeRect;
    syncViewState();

    const uint64_t gen = ocrGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
    HWND notifyHwnd = hwnds_.empty() ? nullptr : hwnds_.front();
    const bool hasMarkup = !markupStack_.strokes().empty();
    const std::vector<MarkupStroke> strokesCopy = markupStack_.strokes();

    ocrThread_ = std::thread([this, gen, notifyHwnd, scopeRect, hasMarkup, strokesCopy]() {
        OcrOutcome merged;
        merged.status = OcrStatus::NoTextFound;
        merged.message = L"No text detected on screen.";

        if (!scopeRect.empty()) {
            std::vector<uint8_t> bgra = snapshot_.cropBgra(scopeRect);
            if (!bgra.empty()) {
                if (hasMarkup) {
                    FlattenMarkupOntoBgra(bgra, scopeRect.width(), scopeRect.height(), { scopeRect.left, scopeRect.top }, strokesCopy);
                }
                merged = ExtractTextFromBgra(bgra.data(), scopeRect.width(), scopeRect.height(), { scopeRect.left, scopeRect.top });
            }
        } else {
            // Scan all monitors in parallel for instant multi-monitor text highlighting.
            const size_t nMon = snapshot_.monitors.size();
            std::vector<OcrOutcome> perMon(nMon);
            std::vector<std::thread> workers;
            workers.reserve(nMon);
            for (size_t i = 0; i < nMon; ++i) {
                workers.emplace_back([&, i]() {
                    const auto& mon = snapshot_.monitors[i];
                    perMon[i] = ExtractTextFromBgra(
                        mon.bgra.data(),
                        mon.bounds.width(),
                        mon.bounds.height(),
                        { mon.bounds.left, mon.bounds.top });
                });
            }
            for (auto& w : workers) {
                w.join();
            }

            bool anyNoLang = false;
            for (auto& res : perMon) {
                if (res.status == OcrStatus::NoLanguagePack) anyNoLang = true;
                if (res.status == OcrStatus::Success) {
                    merged.status = OcrStatus::Success;
                    for (auto& line : res.lines) {
                        const int newLineIdx = static_cast<int>(merged.lines.size());
                        for (auto& wd : line.words) {
                            wd.lineIndex = newLineIdx;
                        }
                        merged.lines.push_back(std::move(line));
                    }
                }
            }
            if (merged.status != OcrStatus::Success && anyNoLang) {
                merged.status = OcrStatus::NoLanguagePack;
                merged.message = L"No Windows OCR language pack installed. Add one in Settings > Time & language.";
            }
        }

        if (ocrGeneration_.load(std::memory_order_acquire) == gen) {
            {
                std::lock_guard<std::mutex> lock(ocrResultMutex_);
                pendingOcrResult_ = std::move(merged);
            }
            if (notifyHwnd && IsWindow(notifyHwnd)) {
                PostMessageW(notifyHwnd, kMsgOcrComplete, static_cast<WPARAM>(gen), 0);
            }
        }
    });
}

void OverlaySession::exitTextExtractorMode() {
    joinOcrThread();
    state_.textExtractMode = false;
    state_.ocrScanning = false;
    textExtractAnim_.active = false;
    ocrResultsAnim_.active = false;
    state_.textExtractProgress = 0.0f;
    state_.ocrResultsProgress = 0.0f;
    state_.ocrHoveredWordFlatIndex = -1;
    state_.ocrDraggingBox = false;
    ocrLines_.clear();
    ocrWordSelected_.clear();
    ocrTotalWords_ = 0;
    ocrAnchorWordIdx_ = -1;
    ocrScopeRect_ = {};

    POINT pt{};
    GetCursorPos(&pt);
    updateHover({ pt.x, pt.y });
    syncViewState();
}

void OverlaySession::handleOcrScanComplete(uint64_t generation) {
    if (generation != ocrGeneration_.load(std::memory_order_acquire) || !state_.textExtractMode) {
        return;
    }

    OcrOutcome result;
    {
        std::lock_guard<std::mutex> lock(ocrResultMutex_);
        result = std::move(pendingOcrResult_);
    }

    ocrLines_ = std::move(result.lines);
    ocrTotalWords_ = 0;
    for (const auto& l : ocrLines_) {
        ocrTotalWords_ += static_cast<int>(l.words.size());
    }
    ocrWordSelected_.assign(static_cast<size_t>(ocrTotalWords_), false);
    state_.ocrScanning = false;
    state_.ocrHoveredWordFlatIndex = -1;
    state_.ocrResultsProgress = 0.0f;
    startScalarAnim(ocrResultsAnim_, 0.0f, 1.0f, 200.0f, true);

    if (result.status == OcrStatus::NoLanguagePack || result.status == OcrStatus::EngineError) {
        state_.toastMessage = result.message;
    } else if (ocrTotalWords_ == 0) {
        state_.toastMessage = L"No text detected \u2014 drag a box over text to scan closely.";
    } else {
        state_.toastMessage.clear();
    }

    syncViewState();
    renderer_.renderAll(state_);
}

int OverlaySession::hitTestOcrWord(Point globalPt, int padPx) const noexcept {
    int flatIdx = 0;
    for (const auto& line : ocrLines_) {
        for (const auto& word : line.words) {
            const Rect r{
                word.bounds.left - padPx,
                word.bounds.top - padPx,
                word.bounds.right + padPx,
                word.bounds.bottom + padPx,
            };
            if (r.contains(globalPt)) {
                return flatIdx;
            }
            ++flatIdx;
        }
    }
    return -1;
}

int OverlaySession::findNearestOcrWord(Point globalPt) const noexcept {
    int bestIdx = -1;
    double bestDistSq = 1e18;
    int flatIdx = 0;
    for (const auto& line : ocrLines_) {
        for (const auto& word : line.words) {
            const int cx = std::clamp(globalPt.x, word.bounds.left, word.bounds.right);
            const int cy = std::clamp(globalPt.y, word.bounds.top, word.bounds.bottom);
            const double dx = static_cast<double>(globalPt.x - cx);
            const double dy = static_cast<double>(globalPt.y - cy);
            // Weight vertical distance higher so horizontal drag stays on the intended line.
            const double d2 = dx * dx + (dy * 3.0) * (dy * 3.0);
            if (d2 < bestDistSq) {
                bestDistSq = d2;
                bestIdx = flatIdx;
            }
            ++flatIdx;
        }
    }
    return (bestDistSq <= 160.0 * 160.0) ? bestIdx : -1;
}

bool OverlaySession::hasSelectedOcrWords() const noexcept {
    for (bool sel : ocrWordSelected_) {
        if (sel) return true;
    }
    return false;
}

void OverlaySession::selectOcrWordRange(int a, int b) {
    if (ocrTotalWords_ <= 0 || a < 0 || b < 0) return;
    const int lo = (std::max)(0, (std::min)(a, b));
    const int hi = (std::min)(ocrTotalWords_ - 1, (std::max)(a, b));
    std::fill(ocrWordSelected_.begin(), ocrWordSelected_.end(), false);
    for (int i = lo; i <= hi; ++i) {
        ocrWordSelected_[static_cast<size_t>(i)] = true;
    }
}

void OverlaySession::selectOcrWordsInRect(const Rect& rect) {
    const Rect norm = rect.normalized();
    int flatIdx = 0;
    for (const auto& line : ocrLines_) {
        for (const auto& word : line.words) {
            if (static_cast<size_t>(flatIdx) < ocrWordSelected_.size()) {
                ocrWordSelected_[static_cast<size_t>(flatIdx)] = !norm.intersect(word.bounds).empty();
            }
            ++flatIdx;
        }
    }
}

void OverlaySession::clearOcrWordSelection() {
    std::fill(ocrWordSelected_.begin(), ocrWordSelected_.end(), false);
    ocrAnchorWordIdx_ = -1;
}

void OverlaySession::updateHover(Point globalPt) {
    if (const MonitorCapture* mon = monitorAt(globalPt)) {
        state_.activeMonitor = mon->hmon;
    }
    updateLoupeSample(globalPt);

    state_.hoveredControl = hitTestControls(globalPt);
    if (state_.textExtractMode) {
        state_.ocrHoveredWordFlatIndex = (state_.hoveredControl == OverlayControlId::None)
            ? hitTestOcrWord(globalPt, 2)
            : -1;
        return;
    }
    if (state_.hasSelection || state_.isDragging) {
        return;
    }

    if (state_.hoveredControl != OverlayControlId::None) {
        if (state_.mode == CaptureMode::Window || state_.mode == CaptureMode::FullScreen) {
            state_.activeRect = {};
            state_.selectionLabel.clear();
        }
        return;
    }

    if (state_.mode == CaptureMode::Window) {
        if (const WindowSnapTarget* win = FindWindowAtPoint(windows_, globalPt)) {
            state_.activeRect = win->bounds;
            state_.selectionLabel = win->title;
        } else {
            state_.activeRect = {};
            state_.selectionLabel.clear();
        }
    } else if (state_.mode == CaptureMode::FullScreen) {
        if (const MonitorCapture* mon = monitorAt(globalPt)) {
            state_.activeRect = mon->bounds;
            state_.selectionLabel = mon->deviceName;
        }
    } else {
        state_.activeRect = {};
        state_.selectionLabel.clear();
    }
}

void OverlaySession::updateCursorForPoint(Point globalPt) {
    if (dragKind_ == DragKind::NewRect || dragKind_ == DragKind::FreeformDraw || dragKind_ == DragKind::MarkupDraw) {
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
        return;
    }

    if (hitTestControls(globalPt) != OverlayControlId::None) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return;
    }

    if (state_.textExtractMode) {
        SetCursor(LoadCursorW(nullptr, hitTestOcrWord(globalPt, 4) >= 0 ? IDC_IBEAM : IDC_CROSS));
        return;
    }

    if (state_.markupActive && state_.hasSelection && state_.activeRect.normalized().contains(globalPt)) {
        SetCursor(LoadCursorW(nullptr, state_.markupTool == MarkupTool::Text ? IDC_IBEAM : IDC_CROSS));
        return;
    }

    if (state_.hasSelection && state_.showHandles) {
        const float scale = [&]() {
            if (const MonitorCapture* mon = monitorAt(globalPt)) {
                return static_cast<float>(mon->dpiX) / 96.0f;
            }
            return 1.0f;
        }();
        const int radius = static_cast<int>(10.0f * scale);
        const HandleHit hit = HitTestSelection(state_.activeRect.normalized(), globalPt, radius);
        switch (hit) {
        case HandleHit::TopLeft:
        case HandleHit::BottomRight:
            SetCursor(LoadCursorW(nullptr, IDC_SIZENWSE));
            return;
        case HandleHit::TopRight:
        case HandleHit::BottomLeft:
            SetCursor(LoadCursorW(nullptr, IDC_SIZENESW));
            return;
        case HandleHit::Left:
        case HandleHit::Right:
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return;
        case HandleHit::Top:
        case HandleHit::Bottom:
            SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
            return;
        case HandleHit::Body:
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            return;
        default:
            break;
        }
    }

    if (state_.mode == CaptureMode::Rectangle || state_.mode == CaptureMode::Freeform || state_.mode == CaptureMode::ColorPicker) {
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
    } else {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
    }
}

void OverlaySession::onMouseDown(HWND hwnd, size_t, Point globalPt, bool isDoubleClick) {
    state_.toastMessage.clear();

    const OverlayControlId ctrl = hitTestControls(globalPt);
    if (ctrl != OverlayControlId::None) {
        dragKind_ = DragKind::ButtonPress;
        pressedBtn_ = ctrl;
        state_.pressedControl = ctrl;
        SetCapture(hwnd);
        renderer_.renderAll(state_);
        return;
    }

    // Clicking anywhere outside the open Form Dropdown dismisses it cleanly.
    if (state_.formDropdownOpen) {
        setFormDropdownOpen(false);
        renderer_.renderAll(state_);
        return;
    }

    if (state_.textExtractMode) {
        if (state_.ocrScanning) {
            return;
        }
        const int wordIdx = hitTestOcrWord(globalPt, 6);
        if (wordIdx >= 0) {
            if (isDoubleClick) {
                selectOcrWordRange(wordIdx, wordIdx);
                renderer_.renderAll(state_);
                return;
            }
            dragKind_ = DragKind::OcrWordRange;
            ocrAnchorWordIdx_ = wordIdx;
            selectOcrWordRange(wordIdx, wordIdx);
            SetCapture(hwnd);
            renderer_.renderAll(state_);
        } else {
            dragKind_ = DragKind::OcrMarquee;
            dragStartPt_ = globalPt;
            clearOcrWordSelection();
            state_.ocrDraggingBox = true;
            state_.ocrDragRect = { globalPt.x, globalPt.y, globalPt.x, globalPt.y };
            SetCapture(hwnd);
            renderer_.renderAll(state_);
        }
        return;
    }

    if (state_.mode == CaptureMode::ColorPicker) {
        updateLoupeSample(globalPt);
        finishWithTextCopy(FormatColor(state_.sampledColor, state_.colorFormat));
        return;
    }

    if (state_.markupActive && state_.hasSelection && state_.activeRect.normalized().contains(globalPt)) {
        if (editingText_) {
            commitEditingText();
        }
        if (state_.markupTool == MarkupTool::Text) {
            activeStroke_ = MarkupStroke{};
            activeStroke_.tool = MarkupTool::Text;
            activeStroke_.color = kMarkupPalette[static_cast<size_t>(state_.selectedColorIndex)];
            activeStroke_.strokeWidth = markupStrokeWidth_;
            activeStroke_.bounds = {
                static_cast<float>(globalPt.x),
                static_cast<float>(globalPt.y),
                static_cast<float>(globalPt.x),
                static_cast<float>(globalPt.y),
            };
            hasActiveStroke_ = true;
            editingText_ = true;
            state_.showTextCaret = true;
            SetTimer(hwnd, kTimerTextCaretId, 500, nullptr);
            syncViewState();
            renderer_.renderAll(state_);
            return;
        }

        dragKind_ = DragKind::MarkupDraw;
        dragStartPt_ = globalPt;
        activeStroke_ = MarkupStroke{};
        activeStroke_.tool = state_.markupTool;
        activeStroke_.color = kMarkupPalette[static_cast<size_t>(state_.selectedColorIndex)];
        activeStroke_.strokeWidth = markupStrokeWidth_;
        const PointF p{ static_cast<float>(globalPt.x), static_cast<float>(globalPt.y) };
        activeStroke_.points.push_back(p);
        activeStroke_.bounds = { p.x, p.y, p.x, p.y };
        hasActiveStroke_ = true;
        drawHoldSnapped_ = false;
        lastMoveTick_ = GetTickCount64();
        holdAnchorPt_ = globalPt;

        if (state_.markupTool == MarkupTool::Pen || state_.markupTool == MarkupTool::Highlighter) {
            SetTimer(hwnd, kTimerDrawHoldId, 50, nullptr);
        }

        SetCapture(hwnd);
        syncViewState();
        renderer_.renderAll(state_);
        return;
    }

    if (state_.hasSelection && state_.showHandles) {
        const float scale = [&]() {
            if (const MonitorCapture* mon = monitorAt(globalPt)) {
                return static_cast<float>(mon->dpiX) / 96.0f;
            }
            return 1.0f;
        }();
        const int radius = static_cast<int>(10.0f * scale);
        const HandleHit hit = HitTestSelection(state_.activeRect.normalized(), globalPt, radius);
        if (hit != HandleHit::None) {
            if (isDoubleClick && hit == HandleHit::Body) {
                finishWithExport(true, config_.autoSaveToDisk);
                return;
            }
            dragKind_ = DragKind::MoveOrResize;
            activeHandle_ = hit;
            dragStartPt_ = globalPt;
            dragStartRect_ = state_.activeRect.normalized();
            state_.isDragging = true;
            SetCapture(hwnd);
            syncViewState();
            renderer_.renderAll(state_);
            return;
        }
    }

    if (state_.mode == CaptureMode::Rectangle) {
        commitEditingText();
        markupStack_.clear();
        dragKind_ = DragKind::NewRect;
        dragStartPt_ = globalPt;
        state_.hasSelection = false;
        state_.isDragging = true;
        state_.selectionLabel.clear();
        state_.activeRect = { globalPt.x, globalPt.y, globalPt.x, globalPt.y };
        SetCapture(hwnd);
        syncViewState();
        renderer_.renderAll(state_);
        return;
    }

    if (state_.mode == CaptureMode::Freeform) {
        commitEditingText();
        markupStack_.clear();
        dragKind_ = DragKind::FreeformDraw;
        freeformPoints_.clear();
        freeformPoints_.push_back(globalPt);
        state_.freeformClosed = false;
        state_.hasSelection = false;
        state_.isDragging = true;
        state_.activeRect = {};
        SetCapture(hwnd);
        syncViewState();
        renderer_.renderAll(state_);
        return;
    }

    if (state_.mode == CaptureMode::Window) {
        if (const WindowSnapTarget* win = FindWindowAtPoint(windows_, globalPt)) {
            commitEditingText();
            markupStack_.clear();
            state_.activeRect = win->bounds;
            state_.selectionLabel = win->title;
            state_.hasSelection = true;
            state_.isDragging = false;
            if (state_.textExtractMode) {
                enterTextExtractorMode(true);
                renderer_.renderAll(state_);
                return;
            }
            if (config_.instantCopyOnRelease && !state_.markupActive && !state_.recordMode) {
                finishWithExport(config_.copyToClipboard, config_.autoSaveToDisk);
                return;
            }
            syncViewState();
            renderer_.renderAll(state_);
        }
        return;
    }

    if (state_.mode == CaptureMode::FullScreen) {
        if (state_.recordMode) {
            if (const MonitorCapture* mon = monitorAt(globalPt)) {
                state_.activeRect = mon->bounds;
                finishWithRecording();
            }
            return;
        }
        if (state_.textExtractMode) {
            if (const MonitorCapture* mon = monitorAt(globalPt)) {
                state_.activeRect = mon->bounds;
                state_.hasSelection = true;
                enterTextExtractorMode(true);
            }
            return;
        }
        const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (shiftDown) {
            state_.activeRect = snapshot_.virtualBounds;
        } else if (const MonitorCapture* mon = monitorAt(globalPt)) {
            state_.activeRect = mon->bounds;
        } else {
            return;
        }
        if (state_.markupActive) {
            state_.hasSelection = true;
            syncViewState();
            renderer_.renderAll(state_);
            return;
        }
        finishWithExport(config_.copyToClipboard, config_.autoSaveToDisk);
    }
}

void OverlaySession::onMouseMove(HWND hwnd, size_t, Point globalPt) {
    if (const MonitorCapture* mon = monitorAt(globalPt)) {
        state_.activeMonitor = mon->hmon;
    }
    updateLoupeSample(globalPt);

    if (dragKind_ == DragKind::ButtonPress) {
        const OverlayControlId over = hitTestControls(globalPt);
        state_.hoveredControl = over;
        state_.pressedControl = (over == pressedBtn_) ? pressedBtn_ : OverlayControlId::None;
        renderer_.renderAll(state_);
        return;
    }

    if (dragKind_ == DragKind::OcrWordRange) {
        int targetIdx = hitTestOcrWord(globalPt, 10);
        if (targetIdx < 0) targetIdx = findNearestOcrWord(globalPt);
        if (targetIdx >= 0 && ocrAnchorWordIdx_ >= 0) {
            selectOcrWordRange(ocrAnchorWordIdx_, targetIdx);
            renderer_.renderAll(state_);
        }
        return;
    }

    if (dragKind_ == DragKind::OcrMarquee) {
        state_.ocrDragRect = Rect{ dragStartPt_.x, dragStartPt_.y, globalPt.x, globalPt.y }.normalized();
        selectOcrWordsInRect(state_.ocrDragRect);
        renderer_.renderAll(state_);
        return;
    }

    if (dragKind_ == DragKind::MarkupDraw && hasActiveStroke_) {
        const PointF p{ static_cast<float>(globalPt.x), static_cast<float>(globalPt.y) };
        if (activeStroke_.tool == MarkupTool::Pen || activeStroke_.tool == MarkupTool::Highlighter) {
            const int dxMove = std::abs(globalPt.x - holdAnchorPt_.x);
            const int dyMove = std::abs(globalPt.y - holdAnchorPt_.y);
            if (dxMove > 4 || dyMove > 4) {
                lastMoveTick_ = GetTickCount64();
                holdAnchorPt_ = globalPt;
                if (drawHoldSnapped_) {
                    activeStroke_.snappedKind = SnappedShapeKind::None;
                    drawHoldSnapped_ = false;
                }
            }
            const PointF& last = activeStroke_.points.back();
            if (std::hypot(p.x - last.x, p.y - last.y) >= 1.5f) {
                activeStroke_.points.push_back(p);
            }
        } else if (activeStroke_.tool == MarkupTool::Arrow) {
            if (activeStroke_.points.size() < 2) activeStroke_.points.push_back(p);
            else activeStroke_.points.back() = p;
        } else {
            activeStroke_.bounds = {
                static_cast<float>(dragStartPt_.x),
                static_cast<float>(dragStartPt_.y),
                p.x,
                p.y,
            };
        }
        (void)hwnd;
        renderer_.renderAll(state_);
        return;
    }

    if (dragKind_ == DragKind::NewRect) {
        Rect r{ dragStartPt_.x, dragStartPt_.y, globalPt.x, globalPt.y };
        state_.activeRect = r.normalized().clampTo(snapshot_.virtualBounds);
        syncViewState();
        renderer_.renderAll(state_);
        return;
    }

    if (dragKind_ == DragKind::FreeformDraw) {
        const Point& last = freeformPoints_.back();
        if (std::abs(globalPt.x - last.x) >= 2 || std::abs(globalPt.y - last.y) >= 2) {
            freeformPoints_.push_back(globalPt);
        }
        renderer_.renderAll(state_);
        return;
    }

    if (dragKind_ == DragKind::MoveOrResize) {
        const Point delta{ globalPt.x - dragStartPt_.x, globalPt.y - dragStartPt_.y };
        state_.activeRect = ApplyResize(dragStartRect_, activeHandle_, delta, snapshot_.virtualBounds);
        syncViewState();
        renderer_.renderAll(state_);
        return;
    }

    updateHover(globalPt);
    syncViewState();
    renderer_.renderAll(state_);
}

void OverlaySession::onMouseUp(HWND hwnd, Point globalPt) {
    const DragKind kind = dragKind_;
    dragKind_ = DragKind::None;
    if (GetCapture() != nullptr) {
        ReleaseCapture();
    }

    if (kind == DragKind::ButtonPress) {
        const OverlayControlId releasedOver = hitTestControls(globalPt);
        const OverlayControlId clicked = (releasedOver == pressedBtn_) ? pressedBtn_ : OverlayControlId::None;
        pressedBtn_ = OverlayControlId::None;
        state_.pressedControl = OverlayControlId::None;
        if (clicked != OverlayControlId::None) {
            handleControlClick(clicked);
        } else {
            renderer_.renderAll(state_);
        }
        return;
    }

    if (kind == DragKind::OcrWordRange) {
        renderer_.renderAll(state_);
        return;
    }

    if (kind == DragKind::OcrMarquee) {
        const Rect dragR = state_.ocrDragRect.normalized().clampTo(snapshot_.virtualBounds);
        state_.ocrDraggingBox = false;
        state_.ocrDragRect = {};
        if (!dragR.empty() && dragR.width() >= 20 && dragR.height() >= 12 && !hasSelectedOcrWords()) {
            // Targeted re-OCR fallback for small/faint regions not caught in full-screen scan.
            std::vector<uint8_t> cropBgra = snapshot_.cropBgra(dragR);
            if (!cropBgra.empty()) {
                const OcrOutcome targeted = ExtractTextFromBgra(cropBgra.data(), dragR.width(), dragR.height(), { dragR.left, dragR.top });
                if (targeted.status == OcrStatus::Success && !targeted.text.empty()) {
                    const std::wstring formatted = FormatOcrWords(targeted.lines, nullptr, state_.ocrRemoveLineBreaks);
                    finishWithTextCopy(formatted.empty() ? targeted.text : formatted);
                    return;
                }
                state_.toastMessage = targeted.message;
            }
        }
        renderer_.renderAll(state_);
        return;
    }

    if (kind == DragKind::MarkupDraw) {
        KillTimer(hwnd, kTimerDrawHoldId);
        if (hasActiveStroke_) {
            const bool validStroke =
                (activeStroke_.tool == MarkupTool::Pen || activeStroke_.tool == MarkupTool::Highlighter || activeStroke_.tool == MarkupTool::Arrow)
                ? !activeStroke_.points.empty()
                : !activeStroke_.bounds.normalized().empty();
            if (validStroke) {
                markupStack_.push(std::move(activeStroke_));
            }
            hasActiveStroke_ = false;
        }
        syncViewState();
        renderer_.renderAll(state_);
        return;
    }

    if (kind == DragKind::NewRect) {
        state_.isDragging = false;
        const Rect norm = state_.activeRect.normalized().clampTo(snapshot_.virtualBounds);
        if (norm.width() >= 4 && norm.height() >= 4) {
            state_.activeRect = norm;
            state_.hasSelection = true;
            if (state_.textExtractMode) {
                enterTextExtractorMode(true);
                renderer_.renderAll(state_);
                return;
            }
            if (config_.instantCopyOnRelease && !state_.markupActive && !state_.recordMode) {
                finishWithExport(config_.copyToClipboard, config_.autoSaveToDisk);
                return;
            }
        } else {
            state_.activeRect = {};
            state_.hasSelection = false;
        }
        syncViewState();
        renderer_.renderAll(state_);
        return;
    }

    if (kind == DragKind::FreeformDraw) {
        state_.isDragging = false;
        if (freeformPoints_.size() >= 3) {
            const Rect bounds = ComputePolygonBounds(freeformPoints_).clampTo(snapshot_.virtualBounds);
            if (bounds.width() >= 4 && bounds.height() >= 4) {
                state_.freeformClosed = true;
                state_.activeRect = bounds;
                state_.hasSelection = true;
                if (state_.textExtractMode) {
                    enterTextExtractorMode(true);
                    renderer_.renderAll(state_);
                    return;
                }
                if (config_.instantCopyOnRelease && !state_.markupActive) {
                    finishWithExport(config_.copyToClipboard, config_.autoSaveToDisk);
                    return;
                }
            } else {
                freeformPoints_.clear();
                state_.freeformClosed = false;
            }
        } else {
            freeformPoints_.clear();
            state_.freeformClosed = false;
        }
        syncViewState();
        renderer_.renderAll(state_);
        return;
    }

    if (kind == DragKind::MoveOrResize) {
        activeHandle_ = HandleHit::None;
        state_.isDragging = false;
        syncViewState();
        renderer_.renderAll(state_);
    }
}

void OverlaySession::onMouseWheel(short delta) {
    const int steps = delta / WHEEL_DELTA;
    if (steps == 0) return;

    if (state_.mode == CaptureMode::ColorPicker || state_.showLoupe) {
        state_.loupeZoom = std::clamp(state_.loupeZoom + steps, 1, 8);
        renderer_.renderAll(state_);
        return;
    }

    if (state_.markupActive) {
        markupStrokeWidth_ = std::clamp(markupStrokeWidth_ + static_cast<float>(steps) * 1.5f, 1.5f, 24.0f);
        wchar_t msg[48]{};
        swprintf_s(msg, L"Stroke size: %.1f px", markupStrokeWidth_);
        state_.toastMessage = msg;
        renderer_.renderAll(state_);
    }
}

void OverlaySession::onTimer(HWND hwnd, UINT_PTR timerId) {
    if (timerId == kTimerDrawHoldId) {
        if (dragKind_ == DragKind::MarkupDraw && hasActiveStroke_ && !drawHoldSnapped_) {
            const ULONGLONG elapsed = GetTickCount64() - lastMoveTick_;
            if (elapsed >= 400) {
                if (TryRecognizeDrawAndHoldShape(activeStroke_.points, activeStroke_)) {
                    drawHoldSnapped_ = true;
                    renderer_.renderAll(state_);
                }
            }
        } else {
            KillTimer(hwnd, kTimerDrawHoldId);
        }
    } else if (timerId == kTimerTextCaretId) {
        if (editingText_) {
            state_.showTextCaret = !state_.showTextCaret;
            renderer_.renderAll(state_);
        } else {
            KillTimer(hwnd, kTimerTextCaretId);
        }
    } else if (timerId == kTimerUiAnimId) {
        const ULONGLONG now = GetTickCount64();
        const float dtSec = (lastUiAnimTick_ > 0 && now > lastUiAnimTick_)
            ? std::clamp(static_cast<float>(now - lastUiAnimTick_) / 1000.0f, 0.001f, 0.05f)
            : 0.016f;
        lastUiAnimTick_ = now;

        const bool redrawAllMonitors = textExtractAnim_.active || ocrResultsAnim_.active;

        bool anyChanged = false;
        anyChanged |= StepScalarAnim(dropdownAnim_, now, state_.formDropdownProgress);
        anyChanged |= StepScalarAnim(markupAnim_, now, state_.markupBarProgress);
        anyChanged |= StepScalarAnim(textExtractAnim_, now, state_.textExtractProgress);
        anyChanged |= StepScalarAnim(ocrResultsAnim_, now, state_.ocrResultsProgress);
        anyChanged |= StepScalarAnim(loupeAnim_, now, state_.loupeProgress);

        if (state_.textExtractMode && state_.ocrScanning) {
            state_.ocrScanPulsePhase += dtSec * 5.2f;
            anyChanged = true;
        }

        bool loupeMoving = false;
        if (state_.hasLoupeDisplayPos && (state_.showLoupe || state_.loupeProgress > 0.005f)) {
            const float dx = loupeTargetPos_.x - state_.loupeDisplayPos.x;
            const float dy = loupeTargetPos_.y - state_.loupeDisplayPos.y;
            if (dx * dx + dy * dy <= 0.15f) {
                if (dx != 0.0f || dy != 0.0f) {
                    state_.loupeDisplayPos = loupeTargetPos_;
                    anyChanged = true;
                }
            } else {
                const float alpha = 1.0f - std::exp(-dtSec * 26.0f);
                state_.loupeDisplayPos.x += dx * alpha;
                state_.loupeDisplayPos.y += dy * alpha;
                anyChanged = true;
                loupeMoving = true;
            }
        }

        const bool stillActive =
            dropdownAnim_.active ||
            markupAnim_.active ||
            textExtractAnim_.active ||
            ocrResultsAnim_.active ||
            loupeAnim_.active ||
            (state_.textExtractMode && state_.ocrScanning) ||
            loupeMoving;

        if (!stillActive) {
            lastUiAnimTick_ = 0;
            KillTimer(hwnd, kTimerUiAnimId);
        }

        if (anyChanged) {
            if (redrawAllMonitors) {
                renderer_.renderAll(state_);
            } else {
                bool renderedActive = false;
                for (size_t i = 0; i < snapshot_.monitors.size() && i < hwnds_.size(); ++i) {
                    if (snapshot_.monitors[i].hmon == state_.activeMonitor) {
                        renderer_.renderMonitor(i, state_);
                        renderedActive = true;
                        break;
                    }
                }
                if (!renderedActive) {
                    renderer_.renderAll(state_);
                }
            }
        }
    }
}

void OverlaySession::onChar(wchar_t ch) {
    if (!editingText_ || !hasActiveStroke_) return;
    if (ch >= 0x20 && ch != 0x7F) {
        activeStroke_.text.push_back(ch);
        renderer_.renderAll(state_);
    }
}

void OverlaySession::onKeyDown(WPARAM vk) {
    const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

    if (editingText_) {
        if (vk == VK_BACK) {
            if (!activeStroke_.text.empty()) {
                activeStroke_.text.pop_back();
                renderer_.renderAll(state_);
            }
            return;
        }
        if (vk == VK_RETURN) {
            commitEditingText();
            renderer_.renderAll(state_);
            return;
        }
        if (vk == VK_ESCAPE) {
            cancelEditingText();
            renderer_.renderAll(state_);
            return;
        }
        return;
    }

    if (vk == VK_ESCAPE) {
        if (state_.formDropdownOpen) {
            setFormDropdownOpen(false);
            renderer_.renderAll(state_);
        } else if (state_.textExtractMode) {
            if (hasSelectedOcrWords()) {
                clearOcrWordSelection();
                renderer_.renderAll(state_);
            } else {
                cancelAndClose();
            }
        } else if (state_.hasSelection) {
            state_.hasSelection = false;
            state_.activeRect = {};
            state_.selectionLabel.clear();
            freeformPoints_.clear();
            state_.freeformClosed = false;
            markupStack_.clear();
            POINT pt{};
            GetCursorPos(&pt);
            updateHover({ pt.x, pt.y });
            syncViewState();
            renderer_.renderAll(state_);
        } else {
            cancelAndClose();
        }
        return;
    }

    if (state_.mode == CaptureMode::ColorPicker) {
        if (vk == VK_TAB) {
            state_.colorFormat = CycleColorFormat(state_.colorFormat);
            renderer_.renderAll(state_);
            return;
        }
        if (vk == VK_RETURN || (ctrlDown && vk == 'C')) {
            finishWithTextCopy(FormatColor(state_.sampledColor, state_.colorFormat));
            return;
        }
    }

    if (state_.textExtractMode) {
        if (ctrlDown && vk == 'A') {
            if (ocrTotalWords_ > 0) {
                selectOcrWordRange(0, ocrTotalWords_ - 1);
                renderer_.renderAll(state_);
            }
            return;
        }
        if (vk == VK_RETURN || (ctrlDown && vk == 'C')) {
            if (ocrTotalWords_ > 0) {
                const bool hasSel = hasSelectedOcrWords();
                const std::wstring text = FormatOcrWords(ocrLines_, hasSel ? &ocrWordSelected_ : nullptr, state_.ocrRemoveLineBreaks);
                if (!text.empty()) {
                    finishWithTextCopy(text);
                }
            }
            return;
        }
        return;
    }

    if (ctrlDown && vk == 'E') {
        toggleMarkup();
        renderer_.renderAll(state_);
        return;
    }

    if (ctrlDown && vk == 'Z') {
        if (markupStack_.undo()) {
            syncViewState();
            renderer_.renderAll(state_);
        }
        return;
    }

    if (ctrlDown && vk == 'Y') {
        if (markupStack_.redo()) {
            syncViewState();
            renderer_.renderAll(state_);
        }
        return;
    }

    if (ctrlDown && vk == 'T') {
        enterTextExtractorMode(state_.hasSelection);
        renderer_.renderAll(state_);
        return;
    }

    if (vk == VK_RETURN || (ctrlDown && vk == 'C')) {
        if (!state_.activeRect.normalized().empty()) {
            if (state_.recordMode) {
                finishWithRecording();
            } else {
                finishWithExport(true, config_.autoSaveToDisk);
            }
        }
        return;
    }

    if (ctrlDown && vk == 'S') {
        if (!state_.activeRect.normalized().empty()) {
            finishWithExport(shiftDown, true);
        }
        return;
    }

    if (!ctrlDown) {
        if (vk == 'R') {
            state_.recordMode = !state_.recordMode;
            setFormDropdownOpen(false);
            if (state_.recordMode) {
                setMarkupActive(false);
                state_.textExtractMode = false;
                if (state_.mode == CaptureMode::ColorPicker || state_.mode == CaptureMode::Freeform) {
                    setMode(CaptureMode::Rectangle);
                }
            }
            syncViewState();
            renderer_.renderAll(state_);
            return;
        }
        if (vk == '1' || vk == VK_NUMPAD1) { setMode(CaptureMode::Rectangle); renderer_.renderAll(state_); return; }
        if (vk == '2' || vk == VK_NUMPAD2) { setMode(CaptureMode::Window); renderer_.renderAll(state_); return; }
        if (vk == '3' || vk == VK_NUMPAD3) { setMode(CaptureMode::FullScreen); renderer_.renderAll(state_); return; }
        if (vk == '4' || vk == VK_NUMPAD4) { state_.recordMode = false; setMode(CaptureMode::Freeform); renderer_.renderAll(state_); return; }
        if (vk == '5' || vk == VK_NUMPAD5) { setMode(CaptureMode::ColorPicker); renderer_.renderAll(state_); return; }
    }

    if (state_.hasSelection && state_.mode != CaptureMode::Freeform) {
        const int step = shiftDown ? 10 : 1;
        Point delta{ 0, 0 };
        if (vk == VK_LEFT) delta.x = -step;
        else if (vk == VK_RIGHT) delta.x = step;
        else if (vk == VK_UP) delta.y = -step;
        else if (vk == VK_DOWN) delta.y = step;

        if (delta.x != 0 || delta.y != 0) {
            state_.activeRect = ApplyResize(state_.activeRect.normalized(), HandleHit::Body, delta, snapshot_.virtualBounds);
            renderer_.renderAll(state_);
        }
    }
}

void OverlaySession::handleControlClick(OverlayControlId id) {
    switch (id) {
    case OverlayControlId::ToggleSnip:
        state_.recordMode = false;
        setFormDropdownOpen(false);
        if (state_.mode == CaptureMode::ColorPicker) {
            setMode(state_.activeForm);
        }
        syncViewState();
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::ToggleVideo:
        state_.recordMode = true;
        setFormDropdownOpen(false);
        setMarkupActive(false);
        state_.textExtractMode = false;
        if (state_.mode == CaptureMode::ColorPicker || state_.mode == CaptureMode::Freeform) {
            setMode(CaptureMode::Rectangle);
        }
        syncViewState();
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::FormDropdown:
        setFormDropdownOpen(!state_.formDropdownOpen);
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::FormMenuRectangle:
        setMode(CaptureMode::Rectangle);
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::FormMenuWindow:
        setMode(CaptureMode::Window);
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::FormMenuFullScreen:
        setMode(CaptureMode::FullScreen);
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::FormMenuFreeform:
        state_.recordMode = false;
        setMode(CaptureMode::Freeform);
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::ModeColorPicker:
        setFormDropdownOpen(false);
        if (state_.mode == CaptureMode::ColorPicker) {
            setMode(state_.activeForm);
        } else {
            setMode(CaptureMode::ColorPicker);
        }
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::ToggleMarkup:
    case OverlayControlId::ActionMarkup:
        setFormDropdownOpen(false);
        state_.recordMode = false;
        state_.textExtractMode = false;
        if (state_.mode == CaptureMode::ColorPicker) {
            setMode(state_.activeForm);
        }
        toggleMarkup();
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::ToggleTextExtract:
        enterTextExtractorMode(state_.hasSelection);
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::TextBarBack:
        exitTextExtractorMode();
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::TextBarCopyAll:
        if (ocrTotalWords_ > 0) {
            const std::wstring text = FormatOcrWords(ocrLines_, nullptr, state_.ocrRemoveLineBreaks);
            if (!text.empty()) {
                finishWithTextCopy(text);
            }
        }
        break;
    case OverlayControlId::TextBarCopySelected:
        if (hasSelectedOcrWords()) {
            const std::wstring text = FormatOcrWords(ocrLines_, &ocrWordSelected_, state_.ocrRemoveLineBreaks);
            if (!text.empty()) {
                finishWithTextCopy(text);
            }
        }
        break;
    case OverlayControlId::TextBarRemoveLineBreaks:
        state_.ocrRemoveLineBreaks = !state_.ocrRemoveLineBreaks;
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::ActionRecord:
        finishWithRecording();
        break;
    case OverlayControlId::ToolbarClose:
    case OverlayControlId::ActionDiscard:
        cancelAndClose();
        break;
    case OverlayControlId::ActionCopy:
        finishWithExport(true, false);
        break;
    case OverlayControlId::ActionSave:
        finishWithExport(false, true);
        break;
    case OverlayControlId::ActionCopyAndSave:
        finishWithExport(true, true);
        break;
    case OverlayControlId::ActionOcr:
        enterTextExtractorMode(state_.hasSelection);
        renderer_.renderAll(state_);
        break;

    case OverlayControlId::MarkupPen: commitEditingText(); state_.markupTool = MarkupTool::Pen; renderer_.renderAll(state_); break;
    case OverlayControlId::MarkupHighlighter: commitEditingText(); state_.markupTool = MarkupTool::Highlighter; renderer_.renderAll(state_); break;
    case OverlayControlId::MarkupArrow: commitEditingText(); state_.markupTool = MarkupTool::Arrow; renderer_.renderAll(state_); break;
    case OverlayControlId::MarkupRect: commitEditingText(); state_.markupTool = MarkupTool::Rectangle; renderer_.renderAll(state_); break;
    case OverlayControlId::MarkupEllipse: commitEditingText(); state_.markupTool = MarkupTool::Ellipse; renderer_.renderAll(state_); break;
    case OverlayControlId::MarkupText: commitEditingText(); state_.markupTool = MarkupTool::Text; renderer_.renderAll(state_); break;
    case OverlayControlId::MarkupMosaic: commitEditingText(); state_.markupTool = MarkupTool::Mosaic; renderer_.renderAll(state_); break;
    case OverlayControlId::MarkupBlur: commitEditingText(); state_.markupTool = MarkupTool::Blur; renderer_.renderAll(state_); break;

    case OverlayControlId::MarkupUndo:
        if (markupStack_.undo()) { syncViewState(); renderer_.renderAll(state_); }
        break;
    case OverlayControlId::MarkupRedo:
        if (markupStack_.redo()) { syncViewState(); renderer_.renderAll(state_); }
        break;

    case OverlayControlId::MarkupColor0:
    case OverlayControlId::MarkupColor1:
    case OverlayControlId::MarkupColor2:
    case OverlayControlId::MarkupColor3:
    case OverlayControlId::MarkupColor4:
    case OverlayControlId::MarkupColor5:
        state_.selectedColorIndex = static_cast<int>(id) - static_cast<int>(OverlayControlId::MarkupColor0);
        if (editingText_ && hasActiveStroke_) {
            activeStroke_.color = kMarkupPalette[static_cast<size_t>(state_.selectedColorIndex)];
        }
        renderer_.renderAll(state_);
        break;

    case OverlayControlId::IfeoEnable:
        triggerIfeoInstall();
        break;
    case OverlayControlId::IfeoNotNow:
        state_.showIfeoCard = false;
        renderer_.renderAll(state_);
        break;
    case OverlayControlId::IfeoDismissForever:
        config_.ifeoPromptDismissed = true;
        SaveConfig(config_);
        state_.showIfeoCard = false;
        state_.toastMessage = L"Prompt dismissed. Enable anytime via --install-ifeo.";
        renderer_.renderAll(state_);
        break;
    default:
        break;
    }
}

void OverlaySession::triggerIfeoInstall() {
    const IfeoStatus pre = GetIfeoStatus();
    if (pre.usesMsScreenClipAppX) {
        const bool regOk = RegisterScreenClipProtocol();
        const IfeoStatus post = GetIfeoStatus();
        ifeoInstalled_ = post.isFullyInstalledForSelf();
        if (regOk && post.protocolActiveDefault) {
            state_.showIfeoCard = false;
            state_.toastMessage = L"Enabled! Win+Shift+S / R / T now launch KerkenezSnap.";
            renderer_.renderAll(state_);
            return;
        }
        if (regOk && OpenDefaultAppsForKerkenezSnap()) {
            cancelAndClose();
            return;
        }
        state_.toastMessage = L"Could not open Default Apps. Run KerkenezSnap.exe --install-ifeo.";
        renderer_.renderAll(state_);
        return;
    }

    RegisterScreenClipProtocol();
    showWindows(false);
    const bool ok = InstallIfeoElevated(nullptr);
    showWindows(true);

    ifeoInstalled_ = GetIfeoStatus().isFullyInstalledForSelf();
    if (ok && ifeoInstalled_) {
        state_.showIfeoCard = false;
        state_.toastMessage = L"Enabled! Win+Shift+S and PrtScn now launch KerkenezSnap.";
    } else if (ifeoInstalled_) {
        state_.showIfeoCard = false;
        state_.toastMessage = L"IFEO integration is enabled.";
    } else {
        state_.toastMessage = L"IFEO setup was canceled or requires administrator access.";
    }
    renderer_.renderAll(state_);
}

void OverlaySession::finishWithExport(bool copyClipboard, bool saveDisk) {
    commitEditingText();
    const Rect crop = state_.activeRect.normalized().clampTo(snapshot_.virtualBounds);
    if (crop.empty()) {
        cancelAndClose();
        return;
    }

    hasPendingExport_ = true;
    hasPendingRecord_ = false;
    pendingExport_ = { copyClipboard, saveDisk, crop };
    pendingTextCopy_.clear();
    finished_ = true;
    destroyWindows();
    PostQuitMessage(0);
}

void OverlaySession::finishWithRecording() {
    commitEditingText();
    const Rect crop = state_.activeRect.normalized().clampTo(snapshot_.virtualBounds);
    if (crop.empty()) {
        cancelAndClose();
        return;
    }

    hasPendingExport_ = false;
    hasPendingRecord_ = true;
    pendingRecordCrop_ = crop;
    pendingTextCopy_.clear();
    finished_ = true;
    destroyWindows();
    PostQuitMessage(0);
}

void OverlaySession::finishWithTextCopy(const std::wstring& text) {
    hasPendingExport_ = false;
    hasPendingRecord_ = false;
    pendingTextCopy_ = text;
    finished_ = true;
    destroyWindows();
    PostQuitMessage(0);
}

void OverlaySession::cancelAndClose() {
    hasPendingExport_ = false;
    hasPendingRecord_ = false;
    pendingTextCopy_.clear();
    finished_ = true;
    destroyWindows();
    PostQuitMessage(0);
}

void OverlaySession::showWindows(bool show) {
    for (HWND hwnd : hwnds_) {
        if (hwnd && IsWindow(hwnd)) {
            ShowWindow(hwnd, show ? SW_SHOWNA : SW_HIDE);
        }
    }
    if (show && !hwnds_.empty()) {
        HWND focusTarget = hwnds_.front();
        for (size_t i = 0; i < snapshot_.monitors.size() && i < hwnds_.size(); ++i) {
            if (snapshot_.monitors[i].hmon == state_.activeMonitor) {
                focusTarget = hwnds_[i];
                break;
            }
        }
        if (focusTarget && IsWindow(focusTarget)) {
            SetForegroundWindow(focusTarget);
            SetFocus(focusTarget);
        }
    }
}

void OverlaySession::destroyWindows() {
    joinOcrThread();
    renderer_.shutdown();
    for (HWND hwnd : hwnds_) {
        if (hwnd && IsWindow(hwnd)) {
            KillTimer(hwnd, kTimerDrawHoldId);
            KillTimer(hwnd, kTimerTextCaretId);
            KillTimer(hwnd, kTimerUiAnimId);
            auto* binding = reinterpret_cast<WindowBinding*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DestroyWindow(hwnd);
            delete binding;
        }
    }
    hwnds_.clear();
}

LRESULT OverlaySession::handleMessage(HWND hwnd, size_t monitorIndex, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        renderer_.presentMonitorToDc(monitorIndex, ps.hdc, state_);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SETCURSOR: {
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            updateCursorForPoint({ pt.x, pt.y });
            return TRUE;
        }
        break;
    }
    case WM_LBUTTONDOWN:
        SetFocus(hwnd);
        onMouseDown(hwnd, monitorIndex, toGlobalPoint(monitorIndex, lParam), false);
        return 0;
    case WM_LBUTTONDBLCLK:
        SetFocus(hwnd);
        onMouseDown(hwnd, monitorIndex, toGlobalPoint(monitorIndex, lParam), true);
        return 0;
    case WM_MOUSEMOVE:
        onMouseMove(hwnd, monitorIndex, toGlobalPoint(monitorIndex, lParam));
        return 0;
    case WM_LBUTTONUP:
        onMouseUp(hwnd, toGlobalPoint(monitorIndex, lParam));
        return 0;
    case WM_MOUSEWHEEL:
        onMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    case WM_RBUTTONUP:
        if (editingText_) {
            cancelEditingText();
            renderer_.renderAll(state_);
        } else if (state_.textExtractMode) {
            if (hasSelectedOcrWords()) {
                clearOcrWordSelection();
                renderer_.renderAll(state_);
            } else {
                exitTextExtractorMode();
                renderer_.renderAll(state_);
            }
        } else if (state_.hasSelection) {
            state_.hasSelection = false;
            state_.activeRect = {};
            state_.selectionLabel.clear();
            freeformPoints_.clear();
            state_.freeformClosed = false;
            markupStack_.clear();
            syncViewState();
            renderer_.renderAll(state_);
        } else {
            cancelAndClose();
        }
        return 0;
    case WM_TIMER:
        onTimer(hwnd, static_cast<UINT_PTR>(wParam));
        return 0;
    case WM_CHAR:
        onChar(static_cast<wchar_t>(wParam));
        return 0;
    case WM_KEYDOWN:
        onKeyDown(wParam);
        return 0;
    case kMsgOcrComplete:
        handleOcrScanComplete(static_cast<uint64_t>(wParam));
        return 0;
    case WM_CAPTURECHANGED:
        if (dragKind_ != DragKind::None) {
            dragKind_ = DragKind::None;
            pressedBtn_ = OverlayControlId::None;
            activeHandle_ = HandleHit::None;
            KillTimer(hwnd, kTimerDrawHoldId);
            state_.isDragging = false;
            state_.ocrDraggingBox = false;
            state_.pressedControl = OverlayControlId::None;
            syncViewState();
            renderer_.renderAll(state_);
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

OverlayOutcome OverlaySession::run() {
    OverlayOutcome outcome;
    if (snapshot_.monitors.empty()) {
        return outcome;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = OverlaySession::WindowProc;
    wc.hInstance = hInstance_;
    wc.hIcon = LoadIconW(hInstance_, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    wc.lpszClassName = kOverlayWindowClass;
    RegisterClassExW(&wc);

    hwnds_.reserve(snapshot_.monitors.size());
    for (size_t i = 0; i < snapshot_.monitors.size(); ++i) {
        const auto& mon = snapshot_.monitors[i];
        auto* binding = new WindowBinding{ this, i };
        HWND hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            kOverlayWindowClass,
            L"KerkenezSnap",
            WS_POPUP,
            mon.bounds.left,
            mon.bounds.top,
            mon.bounds.width(),
            mon.bounds.height(),
            nullptr,
            nullptr,
            hInstance_,
            binding);
        if (!hwnd) {
            delete binding;
            destroyWindows();
            return outcome;
        }
        hwnds_.push_back(hwnd);
    }

    if (!renderer_.initialize(snapshot_, hwnds_, theme_)) {
        destroyWindows();
        return outcome;
    }

    renderer_.renderAll(state_);
    showWindows(true);
    if (state_.textExtractMode) {
        enterTextExtractorMode(false);
    }

    MSG msg{};
    while (!finished_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    destroyWindows();

    if (state_.mode != CaptureMode::ColorPicker && config_.lastMode != state_.mode && initialMode_ != state_.mode) {
        config_.lastMode = state_.mode;
        SaveConfig(config_);
    }

    if (hasPendingRecord_) {
        const Point center{
            (pendingRecordCrop_.left + pendingRecordCrop_.right) / 2,
            (pendingRecordCrop_.top + pendingRecordCrop_.bottom) / 2,
        };
        const MonitorCapture* mon = snapshot_.findMonitorAt(center);
        if (!mon) mon = snapshot_.findPrimaryMonitor();
        if (mon) {
            outcome.startRecording = true;
            outcome.recordMonitor = mon->hmon;
            outcome.recordMonitorBounds = mon->bounds;
            outcome.recordCropRect = pendingRecordCrop_.intersect(mon->bounds);
        }
        return outcome;
    }

    if (!pendingTextCopy_.empty()) {
        outcome.captured = true;
        outcome.copiedToClipboard = CopyTextToClipboard(pendingTextCopy_);
        return outcome;
    }

    if (hasPendingExport_) {
        const Rect crop = pendingExport_.cropRect;
        std::vector<uint8_t> bgra = snapshot_.cropBgra(crop);
        if (!bgra.empty()) {
            if (!markupStack_.strokes().empty()) {
                FlattenMarkupOntoBgra(bgra, crop.width(), crop.height(), { crop.left, crop.top }, markupStack_.strokes());
            }
            if (state_.mode == CaptureMode::Freeform && state_.freeformClosed && freeformPoints_.size() >= 3) {
                ApplyPolygonAlphaMask(bgra, crop.width(), crop.height(), { crop.left, crop.top }, freeformPoints_);
            }

            std::vector<uint8_t> png;
            if (EncodePngWic(bgra.data(), crop.width(), crop.height(), png)) {
                outcome.captured = true;
                if (pendingExport_.copyClipboard) {
                    outcome.copiedToClipboard = CopyImageToClipboard(bgra.data(), crop.width(), crop.height(), png);
                }
                if (pendingExport_.saveDisk) {
                    const std::wstring dir = ResolveSaveDirectory(config_, true);
                    const std::wstring path = GenerateScreenshotPath(dir);
                    if (WriteFileFlushed(path, png)) {
                        outcome.savedPath = path;
                    }
                }
            }
        }
    }

    return outcome;
}

} // namespace ksnap
