#include "recording/recording_hud.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <d2d1.h>
#include <dwrite.h>
#include <vector>
#include <windowsx.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace ksnap {
namespace {

constexpr const wchar_t* kHudClass = L"KerkenezSnapRecordingHudWnd";
constexpr const wchar_t* kBorderClass = L"KerkenezSnapRecordingBorderWnd";
constexpr UINT_PTR kTimerHudRefresh = 201;

enum class HudControlId {
    None,
    DragHandle,
    PauseResume,
    SystemAudio,
    Microphone,
    Stop,
};

struct HudButtonRect {
    HudControlId id = HudControlId::None;
    RECT rect{};
};

int Scaled(int px, float s) noexcept {
    return static_cast<int>(std::lround(static_cast<float>(px) * s));
}

class RecordingHudController {
public:
    RecordingHudController(HINSTANCE hInst, ScreenRecorder& recorder, const OverlayTheme& theme, const RecordingRequest& req)
        : hInst_(hInst), recorder_(recorder), theme_(theme), request_(req) {}

    ~RecordingHudController() {
        cleanup();
    }

    RecordingOutcome run() {
        const Rect crop = recorder_.effectiveCropRect();
        const Rect monBounds = request_.monitorBounds;
        const bool showBorder = (crop != monBounds && !crop.empty());

        UINT dpiX = 96;
        if (HDC hdc = GetDC(nullptr)) {
            dpiX = static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSX));
            ReleaseDC(nullptr, hdc);
        }
        // Derive scale from monitor dimensions if high-DPI; fallback to 1.0f..2.0f cleanly.
        if (monBounds.width() >= 2400 && dpiX == 96) {
            dpiX = 144;
        }
        dpiScale_ = static_cast<float>(dpiX) / 96.0f;

        if (showBorder) {
            createBorderWindow(crop);
        }
        if (!createHudWindow(monBounds)) {
            return recorder_.stop();
        }

        SetTimer(hudHwnd_, kTimerHudRefresh, 150, nullptr);
        renderHud();

        MSG msg{};
        while (!stopRequested_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        savingState_ = true;
        renderHud();

        RecordingOutcome outcome = recorder_.stop();
        cleanup();
        return outcome;
    }

private:
    static LRESULT CALLBACK BorderProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            HBRUSH bgKey = CreateSolidBrush(RGB(0, 0, 0));
            FillRect(dc, &rc, bgKey);
            DeleteObject(bgKey);

            HPEN pen = CreatePen(PS_SOLID, 2, RGB(235, 64, 64));
            HGDIOBJ oldPen = SelectObject(dc, pen);
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1);
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(pen);
            EndPaint(hwnd, &ps);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    static LRESULT CALLBACK HudProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<RecordingHudController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) {
            return self->handleHudMessage(hwnd, msg, wParam, lParam);
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void createBorderWindow(const Rect& crop) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = BorderProc;
        wc.hInstance = hInst_;
        wc.lpszClassName = kBorderClass;
        RegisterClassExW(&wc);

        constexpr int pad = 3;
        borderHwnd_ = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kBorderClass,
            L"",
            WS_POPUP,
            crop.left - pad,
            crop.top - pad,
            crop.width() + pad * 2,
            crop.height() + pad * 2,
            nullptr,
            nullptr,
            hInst_,
            nullptr);
        if (borderHwnd_) {
            SetWindowDisplayAffinity(borderHwnd_, WDA_EXCLUDEFROMCAPTURE);
            SetLayeredWindowAttributes(borderHwnd_, RGB(0, 0, 0), 255, LWA_COLORKEY);
            ShowWindow(borderHwnd_, SW_SHOWNA);
        }
    }

    bool createHudWindow(const Rect& monBounds) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = HudProc;
        wc.hInstance = hInst_;
        wc.hIcon = LoadIconW(hInst_, MAKEINTRESOURCEW(1));
        wc.hIconSm = wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kHudClass;
        RegisterClassExW(&wc);

        const int w = Scaled(306, dpiScale_);
        const int h = Scaled(42, dpiScale_);
        const int x = monBounds.left + (monBounds.width() - w) / 2;
        const int y = monBounds.top + Scaled(12, dpiScale_);

        hudHwnd_ = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            kHudClass,
            L"KerkenezSnap Recording",
            WS_POPUP,
            x, y, w, h,
            nullptr,
            nullptr,
            hInst_,
            this);
        if (!hudHwnd_) return false;

        SetWindowDisplayAffinity(hudHwnd_, WDA_EXCLUDEFROMCAPTURE);

        // Round window region cleanly so corners have zero square artifacts.
        const int rad = Scaled(16, dpiScale_);
        HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, rad, rad);
        SetWindowRgn(hudHwnd_, rgn, TRUE);

        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory_.GetAddressOf());
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwriteFactory_);
        if (dwriteFactory_) {
            ComPtr<IDWriteFontCollection> coll;
            auto hasFont = [&](const wchar_t* name) {
                if (!coll && FAILED(dwriteFactory_->GetSystemFontCollection(&coll, FALSE))) return false;
                UINT32 idx = 0;
                BOOL exists = FALSE;
                return coll && SUCCEEDED(coll->FindFamilyName(name, &idx, &exists)) && exists != FALSE;
            };
            const wchar_t* uiFont = hasFont(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
            dwriteFactory_->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"", &textFormat_);
            if (hasFont(L"Segoe Fluent Icons")) {
                dwriteFactory_->CreateTextFormat(L"Segoe Fluent Icons", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"", &iconFormat_);
            } else if (hasFont(L"Segoe MDL2 Assets")) {
                dwriteFactory_->CreateTextFormat(L"Segoe MDL2 Assets", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"", &iconFormat_);
            }
        }

        if (d2dFactory_) {
            const D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE);
            const D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(
                hudHwnd_,
                D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)));
            d2dFactory_->CreateHwndRenderTarget(rtProps, hwndProps, &renderTarget_);
            if (renderTarget_) {
                renderTarget_->SetDpi(96.0f, 96.0f);
            }
        }

        buildLayout(w, h);
        ShowWindow(hudHwnd_, SW_SHOWNA);
        return renderTarget_ != nullptr;
    }

    void buildLayout(int w, int h) {
        buttons_.clear();
        const float s = dpiScale_;
        const int padX = Scaled(10, s);
        const int btnSz = Scaled(30, s);
        const int stopW = Scaled(64, s);
        const int gap = Scaled(6, s);
        const int btnY = (h - btnSz) / 2;

        const int timerW = Scaled(86, s);
        buttons_.push_back({ HudControlId::DragHandle, { padX, btnY, padX + timerW, btnY + btnSz } });

        int x = w - padX - stopW;
        buttons_.push_back({ HudControlId::Stop, { x, btnY, x + stopW, btnY + btnSz } });
        x -= (gap + btnSz);
        buttons_.push_back({ HudControlId::Microphone, { x, btnY, x + btnSz, btnY + btnSz } });
        x -= (gap + btnSz);
        buttons_.push_back({ HudControlId::SystemAudio, { x, btnY, x + btnSz, btnY + btnSz } });
        x -= (gap + btnSz);
        buttons_.push_back({ HudControlId::PauseResume, { x, btnY, x + btnSz, btnY + btnSz } });
    }

    HudControlId hitTest(int x, int y) const {
        const POINT pt{ x, y };
        for (const auto& b : buttons_) {
            if (PtInRect(&b.rect, pt)) return b.id;
        }
        return HudControlId::DragHandle;
    }

    void renderHud() {
        if (!renderTarget_) return;
        const float s = dpiScale_;
        const D2D1_SIZE_F sz = renderTarget_->GetSize();

        renderTarget_->BeginDraw();
        D2D1_COLOR_F bg = theme_.panelSurface;
        bg.a = 1.0f;
        renderTarget_->Clear(bg);

        ComPtr<ID2D1SolidColorBrush> borderBrush;
        ComPtr<ID2D1SolidColorBrush> textBrush;
        ComPtr<ID2D1SolidColorBrush> mutedBrush;
        ComPtr<ID2D1SolidColorBrush> dotBrush;
        ComPtr<ID2D1SolidColorBrush> stopBrush;
        renderTarget_->CreateSolidColorBrush(theme_.panelBorder, &borderBrush);
        renderTarget_->CreateSolidColorBrush(theme_.textPrimary, &textBrush);
        renderTarget_->CreateSolidColorBrush(theme_.textSecondary, &mutedBrush);
        renderTarget_->CreateSolidColorBrush(
            recorder_.isPaused() ? D2D1::ColorF(0xF5 / 255.0f, 0x9E / 255.0f, 0x0B / 255.0f, 1.0f)
                                 : D2D1::ColorF(0xE8 / 255.0f, 0x3B / 255.0f, 0x3B / 255.0f, 1.0f),
            &dotBrush);
        renderTarget_->CreateSolidColorBrush(D2D1::ColorF(0xC4 / 255.0f, 0x2B / 255.0f, 0x1C / 255.0f, 1.0f), &stopBrush);

        if (borderBrush) {
            renderTarget_->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f), 8.0f * s, 8.0f * s),
                borderBrush.Get(),
                1.0f * s);
        }

        // Timer dot & elapsed MM:SS
        const int totalSec = static_cast<int>(recorder_.elapsedSeconds());
        wchar_t timeBuf[32]{};
        if (savingState_) {
            wcscpy_s(timeBuf, L"Saving...");
        } else {
            swprintf_s(timeBuf, L"%02d:%02d", totalSec / 60, totalSec % 60);
        }

        if (dotBrush) {
            renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(18.0f * s, sz.height * 0.5f), 4.5f * s, 4.5f * s), dotBrush.Get());
        }
        if (textBrush && textFormat_) {
            textFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            textFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            renderTarget_->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(28.0f * s, 0.0f)));
            renderTarget_->DrawText(timeBuf, static_cast<UINT32>(wcslen(timeBuf)), textFormat_.Get(),
                D2D1::RectF(28.0f * s, 0.0f, 28.0f * s + 76.0f, sz.height / s), textBrush.Get());
            renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
        }

        // Action buttons
        for (const auto& b : buttons_) {
            if (b.id == HudControlId::DragHandle) continue;
            const D2D1_RECT_F r = D2D1::RectF(
                static_cast<float>(b.rect.left),
                static_cast<float>(b.rect.top),
                static_cast<float>(b.rect.right),
                static_cast<float>(b.rect.bottom));
            const bool hovered = (hovered_ == b.id);

            if (b.id == HudControlId::Stop) {
                ComPtr<ID2D1SolidColorBrush> sb;
                renderTarget_->CreateSolidColorBrush(
                    hovered ? D2D1::ColorF(0xDC / 255.0f, 0x3A / 255.0f, 0x2B / 255.0f, 1.0f)
                            : D2D1::ColorF(0xC4 / 255.0f, 0x2B / 255.0f, 0x1C / 255.0f, 1.0f),
                    &sb);
                if (sb) {
                    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(r, 5.0f * s, 5.0f * s), sb.Get());
                }
                ComPtr<ID2D1SolidColorBrush> whiteBrush;
                renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &whiteBrush);
                if (whiteBrush && textFormat_) {
                    textFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    textFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    renderTarget_->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(r.left, r.top)));
                    renderTarget_->DrawText(L"Stop", 4, textFormat_.Get(),
                        D2D1::RectF(r.left, r.top, r.left + (r.right - r.left) / s, r.top + (r.bottom - r.top) / s),
                        whiteBrush.Get());
                    renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
                }
                continue;
            }

            const bool isActiveToggle =
                (b.id == HudControlId::SystemAudio && recorder_.isSystemAudioEnabled()) ||
                (b.id == HudControlId::Microphone && recorder_.isMicrophoneEnabled());
            const bool isMutedToggle =
                (b.id == HudControlId::SystemAudio && !recorder_.isSystemAudioEnabled()) ||
                (b.id == HudControlId::Microphone && !recorder_.isMicrophoneEnabled());

            D2D1_COLOR_F btnBg = hovered ? theme_.buttonHover : (isActiveToggle ? theme_.buttonActiveBg : theme_.buttonIdle);
            ComPtr<ID2D1SolidColorBrush> bgBrush;
            renderTarget_->CreateSolidColorBrush(btnBg, &bgBrush);
            if (bgBrush) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(r, 5.0f * s, 5.0f * s), bgBrush.Get());
            }

            ID2D1Brush* fg = isMutedToggle ? mutedBrush.Get() : textBrush.Get();
            if (iconFormat_) {
                wchar_t glyph = 0;
                if (b.id == HudControlId::PauseResume) glyph = recorder_.isPaused() ? L'\xE768' : L'\xE769';
                else if (b.id == HudControlId::SystemAudio) glyph = recorder_.isSystemAudioEnabled() ? L'\xE767' : L'\xE74F';
                else if (b.id == HudControlId::Microphone) glyph = recorder_.isMicrophoneEnabled() ? L'\xE720' : L'\xEC54';
                if (glyph != 0) {
                    const wchar_t str[2] = { glyph, L'\0' };
                    iconFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    iconFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    renderTarget_->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(r.left, r.top)));
                    renderTarget_->DrawText(str, 1, iconFormat_.Get(),
                        D2D1::RectF(r.left, r.top, r.left + (r.right - r.left) / s, r.top + (r.bottom - r.top) / s),
                        fg);
                    renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
                }
                continue;
            }
            const float cx = (r.left + r.right) * 0.5f;
            const float cy = (r.top + r.bottom) * 0.5f;
            const float stroke = 1.5f * s;

            if (b.id == HudControlId::PauseResume) {
                if (recorder_.isPaused()) {
                    // Play triangle
                    ComPtr<ID2D1PathGeometry> tri;
                    if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&tri)) && tri) {
                        ComPtr<ID2D1GeometrySink> sink;
                        if (SUCCEEDED(tri->Open(&sink)) && sink) {
                            sink->BeginFigure(D2D1::Point2F(cx - 3.5f * s, cy - 5.0f * s), D2D1_FIGURE_BEGIN_FILLED);
                            sink->AddLine(D2D1::Point2F(cx + 5.0f * s, cy));
                            sink->AddLine(D2D1::Point2F(cx - 3.5f * s, cy + 5.0f * s));
                            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                            sink->Close();
                            renderTarget_->FillGeometry(tri.Get(), fg);
                        }
                    }
                } else {
                    renderTarget_->FillRectangle(D2D1::RectF(cx - 4.0f * s, cy - 5.0f * s, cx - 1.5f * s, cy + 5.0f * s), fg);
                    renderTarget_->FillRectangle(D2D1::RectF(cx + 1.5f * s, cy - 5.0f * s, cx + 4.0f * s, cy + 5.0f * s), fg);
                }
            } else if (b.id == HudControlId::SystemAudio) {
                // Speaker icon + optional slash when muted
                renderTarget_->FillRectangle(D2D1::RectF(cx - 5.5f * s, cy - 2.5f * s, cx - 2.0f * s, cy + 2.5f * s), fg);
                renderTarget_->DrawLine(D2D1::Point2F(cx - 2.0f * s, cy - 2.5f * s), D2D1::Point2F(cx + 2.0f * s, cy - 5.0f * s), fg, stroke);
                renderTarget_->DrawLine(D2D1::Point2F(cx + 2.0f * s, cy - 5.0f * s), D2D1::Point2F(cx + 2.0f * s, cy + 5.0f * s), fg, stroke);
                renderTarget_->DrawLine(D2D1::Point2F(cx + 2.0f * s, cy + 5.0f * s), D2D1::Point2F(cx - 2.0f * s, cy + 2.5f * s), fg, stroke);
                if (!recorder_.isSystemAudioEnabled()) {
                    renderTarget_->DrawLine(D2D1::Point2F(cx - 6.0f * s, cy + 6.0f * s), D2D1::Point2F(cx + 6.0f * s, cy - 6.0f * s), stopBrush.Get(), stroke);
                }
            } else if (b.id == HudControlId::Microphone) {
                renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 2.5f * s, cy - 6.0f * s, cx + 2.5f * s, cy + 1.5f * s), 2.5f * s, 2.5f * s), fg, stroke);
                renderTarget_->DrawLine(D2D1::Point2F(cx, cy + 1.5f * s), D2D1::Point2F(cx, cy + 5.5f * s), fg, stroke);
                renderTarget_->DrawLine(D2D1::Point2F(cx - 3.5f * s, cy + 5.5f * s), D2D1::Point2F(cx + 3.5f * s, cy + 5.5f * s), fg, stroke);
                if (!recorder_.isMicrophoneEnabled()) {
                    renderTarget_->DrawLine(D2D1::Point2F(cx - 6.0f * s, cy + 6.0f * s), D2D1::Point2F(cx + 6.0f * s, cy - 6.0f * s), stopBrush.Get(), stroke);
                }
            }
        }

        renderTarget_->EndDraw();
    }

    LRESULT handleHudMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            renderHud();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_TIMER:
            if (wParam == kTimerHudRefresh) {
                renderHud();
            }
            return 0;
        case WM_MOUSEMOVE: {
            const int x = GET_X_LPARAM(lParam);
            const int y = GET_Y_LPARAM(lParam);
            if (dragging_) {
                POINT pt{ x, y };
                ClientToScreen(hwnd, &pt);
                SetWindowPos(hwnd, HWND_TOPMOST, pt.x - dragOffset_.x, pt.y - dragOffset_.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                return 0;
            }
            const HudControlId over = hitTest(x, y);
            if (over != hovered_) {
                hovered_ = over;
                renderHud();
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            const int x = GET_X_LPARAM(lParam);
            const int y = GET_Y_LPARAM(lParam);
            const HudControlId id = hitTest(x, y);
            if (id == HudControlId::DragHandle) {
                dragging_ = true;
                dragOffset_ = { x, y };
                SetCapture(hwnd);
            } else if (id == HudControlId::PauseResume) {
                recorder_.setPaused(!recorder_.isPaused());
                renderHud();
            } else if (id == HudControlId::SystemAudio) {
                recorder_.setSystemAudioEnabled(!recorder_.isSystemAudioEnabled());
                renderHud();
            } else if (id == HudControlId::Microphone) {
                recorder_.setMicrophoneEnabled(!recorder_.isMicrophoneEnabled());
                renderHud();
            } else if (id == HudControlId::Stop) {
                stopRequested_ = true;
                PostQuitMessage(0);
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (dragging_) {
                dragging_ = false;
                ReleaseCapture();
            }
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_SPACE) {
                recorder_.setPaused(!recorder_.isPaused());
                renderHud();
            } else if (wParam == VK_ESCAPE) {
                stopRequested_ = true;
                PostQuitMessage(0);
            }
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void cleanup() {
        renderTarget_.Reset();
        iconFormat_.Reset();
        textFormat_.Reset();
        dwriteFactory_.Reset();
        d2dFactory_.Reset();

        if (hudHwnd_ && IsWindow(hudHwnd_)) {
            KillTimer(hudHwnd_, kTimerHudRefresh);
            SetWindowLongPtrW(hudHwnd_, GWLP_USERDATA, 0);
            DestroyWindow(hudHwnd_);
            hudHwnd_ = nullptr;
        }
        if (borderHwnd_ && IsWindow(borderHwnd_)) {
            DestroyWindow(borderHwnd_);
            borderHwnd_ = nullptr;
        }
    }

    HINSTANCE hInst_;
    ScreenRecorder& recorder_;
    const OverlayTheme& theme_;
    const RecordingRequest& request_;
    float dpiScale_ = 1.0f;

    HWND hudHwnd_ = nullptr;
    HWND borderHwnd_ = nullptr;
    std::vector<HudButtonRect> buttons_;
    HudControlId hovered_ = HudControlId::None;
    bool dragging_ = false;
    POINT dragOffset_{};
    bool stopRequested_ = false;
    bool savingState_ = false;

    ComPtr<ID2D1Factory> d2dFactory_;
    ComPtr<IDWriteFactory> dwriteFactory_;
    ComPtr<IDWriteTextFormat> textFormat_;
    ComPtr<IDWriteTextFormat> iconFormat_;
    ComPtr<ID2D1HwndRenderTarget> renderTarget_;
};

} // namespace

RecordingOutcome RunRecordingHudSession(
    HINSTANCE hInstance,
    const RecordingRequest& request,
    const OverlayTheme& theme) {

    ScreenRecorder recorder;
    if (!recorder.start(request)) {
        RecordingOutcome fail;
        fail.outputPath = request.outputPath;
        fail.errorMessage = recorder.lastError();
        return fail;
    }

    RecordingHudController controller(hInstance, recorder, theme, request);
    return controller.run();
}

} // namespace ksnap
