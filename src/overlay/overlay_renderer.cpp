#include "overlay/overlay_renderer.h"

#include "markup/markup_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace ksnap {
namespace {

// Verified Segoe Fluent Icons codepoints (C:\Windows\Fonts\SegoeIcons.ttf)
constexpr wchar_t kIconCamera            = L'\xE722';
constexpr wchar_t kIconVideo             = L'\xE714';
constexpr wchar_t kIconChevronDown       = L'\xE70D';
constexpr wchar_t kIconRectSnip          = L'\xF407';
constexpr wchar_t kIconWindowSnip        = L'\xF7ED';
constexpr wchar_t kIconFullScreenSnip    = L'\xE9A6';
constexpr wchar_t kIconFreeformSnip      = L'\xF408';
constexpr wchar_t kIconInkingTool        = L'\xE76D';
constexpr wchar_t kIconHighlight         = L'\xE7E6';
constexpr wchar_t kIconEyedropper        = L'\xEF3C';
constexpr wchar_t kIconChromeClose       = L'\xE8BB';
constexpr wchar_t kIconUndo              = L'\xE7A7';
constexpr wchar_t kIconRedo              = L'\xE7A6';
constexpr wchar_t kIconBack              = L'\xE72B';
constexpr wchar_t kIconCopy              = L'\xE8C8';

int Scaled(int basePx, float scale) noexcept {
    return static_cast<int>(std::lround(static_cast<float>(basePx) * scale));
}

D2D1_RECT_F ToLocalRectF(const Rect& globalRect, const MonitorCapture& mon) noexcept {
    return D2D1::RectF(
        static_cast<float>(globalRect.left - mon.bounds.left),
        static_cast<float>(globalRect.top - mon.bounds.top),
        static_cast<float>(globalRect.right - mon.bounds.left),
        static_cast<float>(globalRect.bottom - mon.bounds.top));
}

void DrawTextCentered(
    ID2D1RenderTarget* dc,
    IDWriteTextFormat* fmt,
    const std::wstring& text,
    const D2D1_RECT_F& rect,
    ID2D1Brush* brush) {
    if (!fmt || text.empty()) return;
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    dc->DrawText(
        text.c_str(),
        static_cast<UINT32>(text.size()),
        fmt,
        rect,
        brush,
        D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void DrawTextLeft(
    ID2D1RenderTarget* dc,
    IDWriteTextFormat* fmt,
    const std::wstring& text,
    const D2D1_RECT_F& rect,
    ID2D1Brush* brush) {
    if (!fmt || text.empty()) return;
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    dc->DrawText(
        text.c_str(),
        static_cast<UINT32>(text.size()),
        fmt,
        rect,
        brush,
        D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

bool FontFamilyExists(IDWriteFactory* dwrite, const wchar_t* familyName) {
    ComPtr<IDWriteFontCollection> collection;
    if (FAILED(dwrite->GetSystemFontCollection(&collection, FALSE)) || !collection) {
        return false;
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    return SUCCEEDED(collection->FindFamilyName(familyName, &index, &exists)) && exists != FALSE;
}

std::wstring ControlTooltipLabel(OverlayControlId id) {
    switch (id) {
    case OverlayControlId::ToggleSnip: return L"Snip";
    case OverlayControlId::ToggleVideo: return L"Record (R)";
    case OverlayControlId::FormDropdown: return L"Snipping mode";
    case OverlayControlId::ToggleMarkup: return L"Quick markup (Ctrl+E)";
    case OverlayControlId::ModeColorPicker: return L"Color picker (5)";
    case OverlayControlId::ToggleTextExtract: return L"Text extractor (Ctrl+T)";
    case OverlayControlId::ToolbarClose: return L"Close (Esc)";
    case OverlayControlId::MarkupPen: return L"Pen";
    case OverlayControlId::MarkupHighlighter: return L"Highlighter";
    case OverlayControlId::MarkupArrow: return L"Arrow";
    case OverlayControlId::MarkupRect: return L"Rectangle";
    case OverlayControlId::MarkupEllipse: return L"Ellipse";
    case OverlayControlId::MarkupText: return L"Text";
    case OverlayControlId::MarkupMosaic: return L"Mosaic redact";
    case OverlayControlId::MarkupBlur: return L"Blur redact";
    case OverlayControlId::MarkupUndo: return L"Undo (Ctrl+Z)";
    case OverlayControlId::MarkupRedo: return L"Redo (Ctrl+Y)";
    case OverlayControlId::TextBarBack: return L"Back to capture";
    default: return {};
    }
}

bool IsColorSwatchId(OverlayControlId id, int& outIndex) noexcept {
    if (id >= OverlayControlId::MarkupColor0 && id <= OverlayControlId::MarkupColor5) {
        outIndex = static_cast<int>(id) - static_cast<int>(OverlayControlId::MarkupColor0);
        return true;
    }
    return false;
}

bool IsMarkupToolMatch(OverlayControlId id, MarkupTool tool) noexcept {
    return (id == OverlayControlId::MarkupPen && tool == MarkupTool::Pen) ||
           (id == OverlayControlId::MarkupHighlighter && tool == MarkupTool::Highlighter) ||
           (id == OverlayControlId::MarkupArrow && tool == MarkupTool::Arrow) ||
           (id == OverlayControlId::MarkupRect && tool == MarkupTool::Rectangle) ||
           (id == OverlayControlId::MarkupEllipse && tool == MarkupTool::Ellipse) ||
           (id == OverlayControlId::MarkupText && tool == MarkupTool::Text) ||
           (id == OverlayControlId::MarkupMosaic && tool == MarkupTool::Mosaic) ||
           (id == OverlayControlId::MarkupBlur && tool == MarkupTool::Blur);
}

wchar_t FormGlyphForMode(CaptureMode form) noexcept {
    switch (form) {
    case CaptureMode::Rectangle: return kIconRectSnip;
    case CaptureMode::Window: return kIconWindowSnip;
    case CaptureMode::FullScreen: return kIconFullScreenSnip;
    case CaptureMode::Freeform: return kIconFreeformSnip;
    default: return kIconRectSnip;
    }
}

std::vector<uint8_t> CreateBlurredBgraQuarterRes(
    const uint8_t* srcBgra,
    int srcW,
    int srcH,
    int& outW,
    int& outH) {

    if (!srcBgra || srcW <= 0 || srcH <= 0) {
        outW = 0;
        outH = 0;
        return {};
    }

    constexpr int kScale = 4;
    outW = (std::max)(1, srcW / kScale);
    outH = (std::max)(1, srcH / kScale);
    std::vector<uint8_t> buf(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4, 255);

    // 4x box downsample (32bpp BGRA).
    for (int y = 0; y < outH; ++y) {
        const int sy0 = y * kScale;
        const int sy1 = (std::min)(srcH, sy0 + kScale);
        for (int x = 0; x < outW; ++x) {
            const int sx0 = x * kScale;
            const int sx1 = (std::min)(srcW, sx0 + kScale);
            uint32_t sumB = 0, sumG = 0, sumR = 0, count = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const uint8_t* row = srcBgra + (static_cast<size_t>(sy) * srcW + sx0) * 4;
                for (int sx = sx0; sx < sx1; ++sx) {
                    sumB += row[0];
                    sumG += row[1];
                    sumR += row[2];
                    row += 4;
                    ++count;
                }
            }
            if (count > 0) {
                uint8_t* dst = buf.data() + (static_cast<size_t>(y) * outW + x) * 4;
                dst[0] = static_cast<uint8_t>(sumB / count);
                dst[1] = static_cast<uint8_t>(sumG / count);
                dst[2] = static_cast<uint8_t>(sumR / count);
                dst[3] = 255;
            }
        }
    }

    // 3-pass separable box blur at quarter resolution (~radius 4 => ~16-18px Gaussian look).
    std::vector<uint8_t> tmp(buf.size(), 255);
    constexpr int kRad = 4;
    for (int pass = 0; pass < 3; ++pass) {
        // Horizontal pass: buf -> tmp
        for (int y = 0; y < outH; ++y) {
            uint8_t* dstRow = tmp.data() + static_cast<size_t>(y) * outW * 4;
            const uint8_t* srcRow = buf.data() + static_cast<size_t>(y) * outW * 4;
            for (int x = 0; x < outW; ++x) {
                const int x0 = (std::max)(0, x - kRad);
                const int x1 = (std::min)(outW - 1, x + kRad);
                uint32_t sb = 0, sg = 0, sr = 0;
                for (int kx = x0; kx <= x1; ++kx) {
                    const uint8_t* p = srcRow + static_cast<size_t>(kx) * 4;
                    sb += p[0];
                    sg += p[1];
                    sr += p[2];
                }
                const uint32_t cnt = static_cast<uint32_t>(x1 - x0 + 1);
                uint8_t* d = dstRow + static_cast<size_t>(x) * 4;
                d[0] = static_cast<uint8_t>(sb / cnt);
                d[1] = static_cast<uint8_t>(sg / cnt);
                d[2] = static_cast<uint8_t>(sr / cnt);
                d[3] = 255;
            }
        }
        // Vertical pass: tmp -> buf
        for (int y = 0; y < outH; ++y) {
            const int y0 = (std::max)(0, y - kRad);
            const int y1 = (std::min)(outH - 1, y + kRad);
            const uint32_t cnt = static_cast<uint32_t>(y1 - y0 + 1);
            uint8_t* dstRow = buf.data() + static_cast<size_t>(y) * outW * 4;
            for (int x = 0; x < outW; ++x) {
                uint32_t sb = 0, sg = 0, sr = 0;
                for (int ky = y0; ky <= y1; ++ky) {
                    const uint8_t* p = tmp.data() + (static_cast<size_t>(ky) * outW + x) * 4;
                    sb += p[0];
                    sg += p[1];
                    sr += p[2];
                }
                uint8_t* d = dstRow + static_cast<size_t>(x) * 4;
                d[0] = static_cast<uint8_t>(sb / cnt);
                d[1] = static_cast<uint8_t>(sg / cnt);
                d[2] = static_cast<uint8_t>(sr / cnt);
                d[3] = 255;
            }
        }
    }

    return buf;
}

} // namespace

ToolbarLayout ComputeToolbarLayout(const MonitorCapture& mon) {
    const float s = static_cast<float>(mon.dpiX) / 96.0f;
    const int padX = Scaled(6, s);
    const int padY = Scaled(5, s);
    const int segPad = Scaled(2, s);
    const int segBtnW = Scaled(32, s);
    const int segBtnH = Scaled(30, s);
    const int segGap = Scaled(2, s);
    const int formW = Scaled(48, s);
    const int btnW = Scaled(34, s);
    const int btnH = Scaled(34, s);
    const int gap = Scaled(4, s);
    const int dividerGap = Scaled(10, s);

    const int segTrackW = segPad * 2 + segBtnW * 2 + segGap;
    const int segTrackH = segPad * 2 + segBtnH;

    // [Snip|Video]  [Form v]  [Markup] [Picker] [Text] | [Close]
    const int pillW = padX * 2 + segTrackW + Scaled(6, s) + formW + gap + btnW * 3 + gap * 2 + dividerGap + btnW;
    const int pillH = padY * 2 + btnH;

    const int pillLeft = mon.bounds.left + (mon.bounds.width() - pillW) / 2;
    const int pillTop = mon.bounds.top + Scaled(12, s);

    ToolbarLayout layout;
    layout.pillRect = { pillLeft, pillTop, pillLeft + pillW, pillTop + pillH };

    const int trackLeft = pillLeft + padX;
    const int trackTop = pillTop + (pillH - segTrackH) / 2;
    layout.segmentTrackRect = { trackLeft, trackTop, trackLeft + segTrackW, trackTop + segTrackH };

    const int segY = trackTop + segPad;
    int x = trackLeft + segPad;
    layout.buttons.push_back({ OverlayControlId::ToggleSnip, { x, segY, x + segBtnW, segY + segBtnH } });
    x += segBtnW + segGap;
    layout.buttons.push_back({ OverlayControlId::ToggleVideo, { x, segY, x + segBtnW, segY + segBtnH } });

    const int btnY = pillTop + padY;
    x = layout.segmentTrackRect.right + Scaled(6, s);
    layout.buttons.push_back({ OverlayControlId::FormDropdown, { x, btnY, x + formW, btnY + btnH } });
    x += formW + gap;
    layout.buttons.push_back({ OverlayControlId::ToggleMarkup, { x, btnY, x + btnW, btnY + btnH } });
    x += btnW + gap;
    layout.buttons.push_back({ OverlayControlId::ModeColorPicker, { x, btnY, x + btnW, btnY + btnH } });
    x += btnW + gap;
    layout.buttons.push_back({ OverlayControlId::ToggleTextExtract, { x, btnY, x + btnW, btnY + btnH } });
    x += btnW + dividerGap;
    layout.buttons.push_back({ OverlayControlId::ToolbarClose, { x, btnY, x + btnW, btnY + btnH } });

    return layout;
}

FormDropdownLayout ComputeFormDropdownLayout(const MonitorCapture& mon) {
    const float s = static_cast<float>(mon.dpiX) / 96.0f;
    const ToolbarLayout tb = ComputeToolbarLayout(mon);

    int anchorLeft = tb.pillRect.left;
    for (const auto& btn : tb.buttons) {
        if (btn.id == OverlayControlId::FormDropdown) {
            anchorLeft = btn.rect.left;
            break;
        }
    }

    const int menuW = Scaled(164, s);
    const int itemH = Scaled(32, s);
    const int padX = Scaled(5, s);
    const int padY = Scaled(5, s);
    const int itemGap = Scaled(2, s);
    const int menuH = padY * 2 + itemH * 4 + itemGap * 3;

    const int menuLeft = std::clamp(anchorLeft, mon.bounds.left + Scaled(8, s), (std::max)(mon.bounds.left + Scaled(8, s), mon.bounds.right - menuW - Scaled(8, s)));
    const int menuTop = tb.pillRect.bottom + Scaled(6, s);

    FormDropdownLayout layout;
    layout.menuRect = { menuLeft, menuTop, menuLeft + menuW, menuTop + menuH };

    const OverlayControlId order[] = {
        OverlayControlId::FormMenuRectangle,
        OverlayControlId::FormMenuWindow,
        OverlayControlId::FormMenuFullScreen,
        OverlayControlId::FormMenuFreeform,
    };

    int y = menuTop + padY;
    for (size_t i = 0; i < std::size(order); ++i) {
        layout.items.push_back({ order[i], { menuLeft + padX, y, menuLeft + menuW - padX, y + itemH } });
        y += itemH + itemGap;
    }
    return layout;
}

TextExtractBarLayout ComputeTextExtractBarLayout(const MonitorCapture& mon) {
    const float s = static_cast<float>(mon.dpiX) / 96.0f;
    const int backW = Scaled(34, s);
    const int copyAllW = Scaled(124, s);
    const int copySelW = Scaled(106, s);
    const int lineBreakW = Scaled(138, s);
    const int closeW = Scaled(34, s);
    const int btnH = Scaled(34, s);
    const int padX = Scaled(6, s);
    const int padY = Scaled(5, s);
    const int gap = Scaled(5, s);
    const int dividerGap = Scaled(10, s);

    // [Back] | [Copy all text] [Copy selected] [Remove line breaks] | [Close]
    const int barW = padX * 2 + backW + dividerGap + copyAllW + gap + copySelW + gap + lineBreakW + dividerGap + closeW;
    const int barH = padY * 2 + btnH;

    const int barLeft = mon.bounds.left + (mon.bounds.width() - barW) / 2;
    const int barTop = mon.bounds.top + Scaled(12, s);

    TextExtractBarLayout layout;
    layout.barRect = { barLeft, barTop, barLeft + barW, barTop + barH };

    int x = barLeft + padX;
    const int y = barTop + padY;
    layout.buttons.push_back({ OverlayControlId::TextBarBack, { x, y, x + backW, y + btnH } });
    x += backW + dividerGap;
    layout.buttons.push_back({ OverlayControlId::TextBarCopyAll, { x, y, x + copyAllW, y + btnH } });
    x += copyAllW + gap;
    layout.buttons.push_back({ OverlayControlId::TextBarCopySelected, { x, y, x + copySelW, y + btnH } });
    x += copySelW + gap;
    layout.buttons.push_back({ OverlayControlId::TextBarRemoveLineBreaks, { x, y, x + lineBreakW, y + btnH } });
    x += lineBreakW + dividerGap;
    layout.buttons.push_back({ OverlayControlId::ToolbarClose, { x, y, x + closeW, y + btnH } });

    return layout;
}

MarkupBarLayout ComputeMarkupBarLayout(const MonitorCapture& mon) {
    const float s = static_cast<float>(mon.dpiX) / 96.0f;
    const ToolbarLayout tb = ComputeToolbarLayout(mon);

    const int btnW = Scaled(28, s);
    const int btnH = Scaled(28, s);
    const int swatchW = Scaled(20, s);
    const int padX = Scaled(6, s);
    const int padY = Scaled(4, s);
    const int gap = Scaled(3, s);
    const int dividerGap = Scaled(9, s);

    const int barW = padX * 2 + btnW * 8 + gap * 7 + dividerGap + swatchW * 6 + gap * 5 + dividerGap + btnW * 2 + gap;
    const int barH = padY * 2 + btnH;

    const int barLeft = mon.bounds.left + (mon.bounds.width() - barW) / 2;
    const int barTop = tb.pillRect.bottom + Scaled(6, s);

    MarkupBarLayout layout;
    layout.barRect = { barLeft, barTop, barLeft + barW, barTop + barH };

    int x = barLeft + padX;
    const int y = barTop + padY;
    const OverlayControlId tools[] = {
        OverlayControlId::MarkupPen,
        OverlayControlId::MarkupHighlighter,
        OverlayControlId::MarkupArrow,
        OverlayControlId::MarkupRect,
        OverlayControlId::MarkupEllipse,
        OverlayControlId::MarkupText,
        OverlayControlId::MarkupMosaic,
        OverlayControlId::MarkupBlur,
    };
    for (size_t i = 0; i < std::size(tools); ++i) {
        layout.buttons.push_back({ tools[i], { x, y, x + btnW, y + btnH } });
        x += btnW + (i + 1 < std::size(tools) ? gap : dividerGap);
    }

    const OverlayControlId colors[] = {
        OverlayControlId::MarkupColor0,
        OverlayControlId::MarkupColor1,
        OverlayControlId::MarkupColor2,
        OverlayControlId::MarkupColor3,
        OverlayControlId::MarkupColor4,
        OverlayControlId::MarkupColor5,
    };
    for (size_t i = 0; i < std::size(colors); ++i) {
        layout.buttons.push_back({ colors[i], { x, y + Scaled(3, s), x + swatchW, y + btnH - Scaled(3, s) } });
        x += swatchW + (i + 1 < std::size(colors) ? gap : dividerGap);
    }

    layout.buttons.push_back({ OverlayControlId::MarkupUndo, { x, y, x + btnW, y + btnH } });
    x += btnW + gap;
    layout.buttons.push_back({ OverlayControlId::MarkupRedo, { x, y, x + btnW, y + btnH } });

    return layout;
}

ActionBarLayout ComputeActionBarLayout(const Rect& sel, const MonitorCapture& mon, bool recordMode) {
    const float s = static_cast<float>(mon.dpiX) / 96.0f;
    const int btnH = Scaled(29, s);
    const int padX = Scaled(6, s);
    const int padY = Scaled(5, s);
    const int gap = Scaled(5, s);
    const int margin = Scaled(10, s);

    if (recordMode) {
        const int recW = Scaled(112, s);
        const int cancelW = Scaled(30, s);
        const int barW = padX * 2 + recW + cancelW + gap;
        const int barH = padY * 2 + btnH;

        const Rect localSel = sel.intersect(mon.bounds);
        const Rect anchor = localSel.empty() ? mon.bounds : localSel;
        int barLeft = anchor.right - barW;
        barLeft = std::clamp(barLeft, mon.bounds.left + margin, (std::max)(mon.bounds.left + margin, mon.bounds.right - barW - margin));
        int barTop = anchor.bottom + margin;
        if (barTop + barH > mon.bounds.bottom - margin) {
            barTop = (anchor.top - margin - barH >= mon.bounds.top + Scaled(68, s))
                ? (anchor.top - margin - barH)
                : (std::max)(mon.bounds.top + margin, mon.bounds.bottom - barH - margin);
        }

        ActionBarLayout layout;
        layout.barRect = { barLeft, barTop, barLeft + barW, barTop + barH };
        int x = barLeft + padX;
        const int y = barTop + padY;
        layout.buttons.push_back({ OverlayControlId::ActionRecord, { x, y, x + recW, y + btnH } });
        x += recW + gap;
        layout.buttons.push_back({ OverlayControlId::ActionDiscard, { x, y, x + cancelW, y + btnH } });
        return layout;
    }

    const int copyW = Scaled(72, s);
    const int saveW = Scaled(64, s);
    const int bothW = Scaled(92, s);
    const int markupW = Scaled(74, s);
    const int ocrW = Scaled(92, s);
    const int cancelW = Scaled(30, s);

    const int barW = padX * 2 + copyW + saveW + bothW + markupW + ocrW + cancelW + gap * 5;
    const int barH = padY * 2 + btnH;

    const Rect localSel = sel.intersect(mon.bounds);
    const Rect anchor = localSel.empty() ? mon.bounds : localSel;

    int barLeft = anchor.right - barW;
    barLeft = std::clamp(barLeft, mon.bounds.left + margin, (std::max)(mon.bounds.left + margin, mon.bounds.right - barW - margin));

    int barTop = anchor.bottom + margin;
    if (barTop + barH > mon.bounds.bottom - margin) {
        if (anchor.top - margin - barH >= mon.bounds.top + Scaled(98, s)) {
            barTop = anchor.top - margin - barH;
        } else {
            barTop = (std::max)(mon.bounds.top + margin, mon.bounds.bottom - barH - margin);
        }
    }

    ActionBarLayout layout;
    layout.barRect = { barLeft, barTop, barLeft + barW, barTop + barH };

    int x = barLeft + padX;
    const int y = barTop + padY;
    layout.buttons.push_back({ OverlayControlId::ActionCopy, { x, y, x + copyW, y + btnH } });
    x += copyW + gap;
    layout.buttons.push_back({ OverlayControlId::ActionSave, { x, y, x + saveW, y + btnH } });
    x += saveW + gap;
    layout.buttons.push_back({ OverlayControlId::ActionCopyAndSave, { x, y, x + bothW, y + btnH } });
    x += bothW + gap;
    layout.buttons.push_back({ OverlayControlId::ActionMarkup, { x, y, x + markupW, y + btnH } });
    x += markupW + gap;
    layout.buttons.push_back({ OverlayControlId::ActionOcr, { x, y, x + ocrW, y + btnH } });
    x += ocrW + gap;
    layout.buttons.push_back({ OverlayControlId::ActionDiscard, { x, y, x + cancelW, y + btnH } });

    return layout;
}

IfeoCardLayout ComputeIfeoCardLayout(const MonitorCapture& mon) {
    const float s = static_cast<float>(mon.dpiX) / 96.0f;
    const int cardW = Scaled(312, s);
    const int cardH = Scaled(120, s);
    const int margin = Scaled(16, s);
    const int pad = Scaled(14, s);

    const int cardRight = mon.bounds.right - margin;
    const int cardLeft = cardRight - cardW;
    const int cardTop = mon.bounds.top + Scaled(68, s);
    const int cardBottom = cardTop + cardH;

    IfeoCardLayout layout;
    layout.cardRect = { cardLeft, cardTop, cardRight, cardBottom };

    const int closeSz = Scaled(24, s);
    layout.buttons.push_back({
        OverlayControlId::IfeoDismissForever,
        { cardRight - pad - closeSz, cardTop + Scaled(10, s), cardRight - pad, cardTop + Scaled(10, s) + closeSz }
    });

    const int btnH = Scaled(28, s);
    const int btnY = cardBottom - pad - btnH;
    const int enableW = Scaled(138, s);
    const int notNowW = Scaled(88, s);
    const int gap = Scaled(8, s);

    layout.buttons.push_back({
        OverlayControlId::IfeoEnable,
        { cardLeft + pad, btnY, cardLeft + pad + enableW, btnY + btnH }
    });
    layout.buttons.push_back({
        OverlayControlId::IfeoNotNow,
        { cardLeft + pad + enableW + gap, btnY, cardLeft + pad + enableW + gap + notNowW, btnY + btnH }
    });

    return layout;
}

RectF ComputeLoupeBoxRect(Point cursorPos, const MonitorCapture& mon, bool isColorPickerMode) {
    const float s = static_cast<float>(mon.dpiX) / 96.0f;
    constexpr int kGridN = 11;

    const float cellSz = 10.0f * s;
    const float gridSz = cellSz * kGridN;
    const float pad = 8.0f * s;
    const float infoH = isColorPickerMode ? 52.0f * s : 26.0f * s;
    const float boxW = (std::max)(gridSz + pad * 2.0f, 168.0f * s);
    const float boxH = pad + gridSz + 8.0f * s + infoH + pad;

    const float cursorLocalX = static_cast<float>(cursorPos.x - mon.bounds.left);
    const float cursorLocalY = static_cast<float>(cursorPos.y - mon.bounds.top);
    const float monW = static_cast<float>(mon.bounds.width());
    const float monH = static_cast<float>(mon.bounds.height());

    float bx = cursorLocalX + 22.0f * s;
    float by = cursorLocalY + 22.0f * s;
    if (bx + boxW > monW - 10.0f * s) bx = cursorLocalX - boxW - 22.0f * s;
    if (by + boxH > monH - 10.0f * s) by = cursorLocalY - boxH - 22.0f * s;
    bx = std::clamp(bx, 10.0f * s, (std::max)(10.0f * s, monW - boxW - 10.0f * s));
    by = std::clamp(by, 10.0f * s, (std::max)(10.0f * s, monH - boxH - 10.0f * s));

    return {
        static_cast<float>(mon.bounds.left) + bx,
        static_cast<float>(mon.bounds.top) + by,
        static_cast<float>(mon.bounds.left) + bx + boxW,
        static_cast<float>(mon.bounds.top) + by + boxH,
    };
}

OverlayRenderer::MonitorTarget::~MonitorTarget() {
    animLayer.Reset();
    panelLayer.Reset();
    blurredBitmap.Reset();
    frozenBitmap.Reset();
    dc.Reset();
    if (memDc) {
        if (oldBitmap) {
            SelectObject(memDc, oldBitmap);
            oldBitmap = nullptr;
        }
        DeleteDC(memDc);
        memDc = nullptr;
    }
    if (dibBitmap) {
        DeleteObject(dibBitmap);
        dibBitmap = nullptr;
    }
    dibBits = nullptr;
}

OverlayRenderer::~OverlayRenderer() {
    shutdown();
}

bool OverlayRenderer::initialize(
    const DesktopSnapshot& snapshot,
    const std::vector<HWND>& monitorWindows,
    const OverlayTheme& theme) {

    shutdown();
    snapshot_ = &snapshot;
    theme_ = theme;

    if (snapshot.monitors.size() != monitorWindows.size() || snapshot.monitors.empty()) {
        return false;
    }

    if (!createDeviceResources()) {
        return false;
    }

    targets_.reserve(snapshot.monitors.size());
    for (size_t i = 0; i < snapshot.monitors.size(); ++i) {
        auto mt = std::make_unique<MonitorTarget>();
        if (!createMonitorTarget(snapshot.monitors[i], monitorWindows[i], *mt)) {
            shutdown();
            return false;
        }
        targets_.push_back(std::move(mt));
    }
    return true;
}

void OverlayRenderer::setTheme(const OverlayTheme& theme) {
    theme_ = theme;
}

void OverlayRenderer::shutdown() {
    targets_.clear();
    snapshot_ = nullptr;
    iconMenuFormat_.Reset();
    iconSmallFormat_.Reset();
    iconFormat_.Reset();
    textBadge_.Reset();
    textSmall_.Reset();
    textSemibold_.Reset();
    textRegular_.Reset();
    dwriteFactory_.Reset();
    d2dFactory_.Reset();
}

bool OverlayRenderer::createDeviceResources() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory_.GetAddressOf())) || !d2dFactory_) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwriteFactory_)) || !dwriteFactory_) {
        return false;
    }

    const wchar_t* uiFont = FontFamilyExists(dwriteFactory_.Get(), L"Segoe UI Variable Text")
        ? L"Segoe UI Variable Text"
        : L"Segoe UI";

    dwriteFactory_->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"", &textRegular_);
    dwriteFactory_->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"", &textSemibold_);
    dwriteFactory_->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"", &textSmall_);
    dwriteFactory_->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"", &textBadge_);

    const wchar_t* iconFont = nullptr;
    if (FontFamilyExists(dwriteFactory_.Get(), L"Segoe Fluent Icons")) {
        iconFont = L"Segoe Fluent Icons";
    } else if (FontFamilyExists(dwriteFactory_.Get(), L"Segoe MDL2 Assets")) {
        iconFont = L"Segoe MDL2 Assets";
    }
    hasFluentIconFont_ = (iconFont != nullptr);
    if (hasFluentIconFont_) {
        dwriteFactory_->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 15.0f, L"", &iconFormat_);
        dwriteFactory_->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 9.5f, L"", &iconSmallFormat_);
        dwriteFactory_->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"", &iconMenuFormat_);
    }

    return textRegular_ && textSemibold_ && textSmall_ && textBadge_;
}

bool OverlayRenderer::createMonitorTarget(const MonitorCapture& mon, HWND hwnd, MonitorTarget& out) {
    out.capture = &mon;
    out.hwnd = hwnd;
    out.dpiScale = static_cast<float>(mon.dpiX) / 96.0f;
    out.width = mon.bounds.width();
    out.height = mon.bounds.height();
    if (out.width <= 0 || out.height <= 0) {
        return false;
    }

    out.memDc = CreateCompatibleDC(nullptr);
    if (!out.memDc) {
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = out.width;
    bmi.bmiHeader.biHeight = -out.height; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    out.dibBitmap = CreateDIBSection(out.memDc, &bmi, DIB_RGB_COLORS, &out.dibBits, nullptr, 0);
    if (!out.dibBitmap || !out.dibBits) {
        return false;
    }
    out.oldBitmap = SelectObject(out.memDc, out.dibBitmap);

    const D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f,
        96.0f);
    if (FAILED(d2dFactory_->CreateDCRenderTarget(&rtProps, &out.dc)) || !out.dc) {
        return false;
    }

    RECT bindRect{ 0, 0, out.width, out.height };
    if (FAILED(out.dc->BindDC(out.memDc, &bindRect))) {
        return false;
    }

    out.dc->CreateLayer(nullptr, &out.panelLayer);
    out.dc->CreateLayer(nullptr, &out.animLayer);

    const D2D1_BITMAP_PROPERTIES opaqueProps = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f,
        96.0f);
    const D2D1_SIZE_U sz = D2D1::SizeU(static_cast<UINT32>(out.width), static_cast<UINT32>(out.height));
    if (FAILED(out.dc->CreateBitmap(sz, mon.bgra.data(), static_cast<UINT32>(out.width * 4), &opaqueProps, &out.frozenBitmap)) || !out.frozenBitmap) {
        return false;
    }

    int blurW = 0;
    int blurH = 0;
    const std::vector<uint8_t> blurred = CreateBlurredBgraQuarterRes(mon.bgra.data(), out.width, out.height, blurW, blurH);
    if (!blurred.empty() && blurW > 0 && blurH > 0) {
        const D2D1_SIZE_U bSz = D2D1::SizeU(static_cast<UINT32>(blurW), static_cast<UINT32>(blurH));
        out.dc->CreateBitmap(bSz, blurred.data(), static_cast<UINT32>(blurW * 4), &opaqueProps, &out.blurredBitmap);
    }

    return true;
}

void OverlayRenderer::drawPanelShadow(ID2D1RenderTarget* dc, const D2D1_ROUNDED_RECT& rrect, float s) {
    const float baseAlpha = theme_.shadowColor.a;
    for (int layer = 4; layer >= 1; --layer) {
        const float expand = static_cast<float>(layer) * 1.4f * s;
        const float dy = static_cast<float>(layer) * 0.9f * s;
        const float alpha = baseAlpha * (0.28f / static_cast<float>(layer));

        ComPtr<ID2D1SolidColorBrush> shBrush;
        dc->CreateSolidColorBrush(
            D2D1::ColorF(theme_.shadowColor.r, theme_.shadowColor.g, theme_.shadowColor.b, alpha),
            &shBrush);
        if (!shBrush) continue;

        D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(
            D2D1::RectF(
                rrect.rect.left - expand,
                rrect.rect.top - expand * 0.6f + dy,
                rrect.rect.right + expand,
                rrect.rect.bottom + expand + dy),
            rrect.radiusX + expand * 0.5f,
            rrect.radiusY + expand * 0.5f);
        dc->FillRoundedRectangle(sr, shBrush.Get());
    }
}

void OverlayRenderer::drawFluentPanel(
    MonitorTarget& mt,
    const D2D1_ROUNDED_RECT& rrect,
    const D2D1_COLOR_F& tint,
    const D2D1_COLOR_F& border,
    float borderWidth,
    bool withShadow) {

    ID2D1RenderTarget* dc = mt.dc.Get();
    if (withShadow) {
        drawPanelShadow(dc, rrect, mt.dpiScale);
    }

    ComPtr<ID2D1SolidColorBrush> tintBrush;
    ComPtr<ID2D1SolidColorBrush> borderBrush;
    dc->CreateSolidColorBrush(tint, &tintBrush);
    dc->CreateSolidColorBrush(border, &borderBrush);

    if (theme_.enableTransparency && mt.blurredBitmap && mt.panelLayer) {
        ComPtr<ID2D1RoundedRectangleGeometry> geo;
        if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(rrect, &geo)) && geo) {
            dc->PushLayer(D2D1::LayerParameters(rrect.rect, geo.Get()), mt.panelLayer.Get());
            dc->DrawBitmap(
                mt.blurredBitmap.Get(),
                D2D1::RectF(0.0f, 0.0f, static_cast<float>(mt.width), static_cast<float>(mt.height)),
                1.0f,
                D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (tintBrush) {
                dc->FillRoundedRectangle(rrect, tintBrush.Get());
            }
            dc->PopLayer();
        } else if (tintBrush) {
            dc->FillRoundedRectangle(rrect, tintBrush.Get());
        }
    } else if (tintBrush) {
        dc->FillRoundedRectangle(rrect, tintBrush.Get());
    }

    if (borderBrush && borderWidth > 0.0f) {
        dc->DrawRoundedRectangle(rrect, borderBrush.Get(), borderWidth);
    }
}

void OverlayRenderer::drawFreeformOverlay(MonitorTarget& mt, const OverlayViewState& state) {
    ID2D1RenderTarget* dc = mt.dc.Get();
    const MonitorCapture& mon = *mt.capture;
    const float w = static_cast<float>(mon.bounds.width());
    const float h = static_cast<float>(mon.bounds.height());

    ComPtr<ID2D1SolidColorBrush> dimBrush;
    dc->CreateSolidColorBrush(theme_.backdropDim, &dimBrush);
    if (!dimBrush) return;

    const auto* pts = state.freeformPoints;
    if (!pts || pts->size() < 2) {
        dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), dimBrush.Get());
        return;
    }

    ComPtr<ID2D1PathGeometry> polyGeo;
    if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&polyGeo)) && polyGeo) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(polyGeo->Open(&sink)) && sink) {
            sink->BeginFigure(
                D2D1::Point2F(static_cast<float>((*pts)[0].x - mon.bounds.left), static_cast<float>((*pts)[0].y - mon.bounds.top)),
                state.freeformClosed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
            for (size_t i = 1; i < pts->size(); ++i) {
                sink->AddLine(D2D1::Point2F(
                    static_cast<float>((*pts)[i].x - mon.bounds.left),
                    static_cast<float>((*pts)[i].y - mon.bounds.top)));
            }
            sink->EndFigure(state.freeformClosed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
            sink->Close();
        }
    }

    if (state.freeformClosed && polyGeo && pts->size() >= 3) {
        ComPtr<ID2D1RectangleGeometry> fullMonGeo;
        ComPtr<ID2D1PathGeometry> outsideGeo;
        if (SUCCEEDED(d2dFactory_->CreateRectangleGeometry(D2D1::RectF(0.0f, 0.0f, w, h), &fullMonGeo)) &&
            SUCCEEDED(d2dFactory_->CreatePathGeometry(&outsideGeo)) && fullMonGeo && outsideGeo) {
            ComPtr<ID2D1GeometrySink> outSink;
            if (SUCCEEDED(outsideGeo->Open(&outSink)) && outSink) {
                fullMonGeo->CombineWithGeometry(polyGeo.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, outSink.Get());
                outSink->Close();
                dc->FillGeometry(outsideGeo.Get(), dimBrush.Get());
            }
        }
    } else {
        dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), dimBrush.Get());
    }

    if (polyGeo) {
        ComPtr<ID2D1SolidColorBrush> outerBrush;
        ComPtr<ID2D1SolidColorBrush> innerBrush;
        dc->CreateSolidColorBrush(theme_.selectionOuterShadow, &outerBrush);
        dc->CreateSolidColorBrush(theme_.selectionInnerLine, &innerBrush);
        if (outerBrush) dc->DrawGeometry(polyGeo.Get(), outerBrush.Get(), 3.0f * mt.dpiScale);
        if (innerBrush) dc->DrawGeometry(polyGeo.Get(), innerBrush.Get(), 1.6f * mt.dpiScale);
    }
}

void OverlayRenderer::drawSelectionOverlay(MonitorTarget& mt, const OverlayViewState& state) {
    if (state.isColorPickerMode) {
        return;
    }

    if (state.mode == CaptureMode::Freeform) {
        drawFreeformOverlay(mt, state);
        if (!state.hasSelection) {
            return;
        }
    }

    ID2D1RenderTarget* dc = mt.dc.Get();
    const MonitorCapture& mon = *mt.capture;
    const float w = static_cast<float>(mon.bounds.width());
    const float h = static_cast<float>(mon.bounds.height());

    const Rect selOnMon = state.activeRect.normalized().intersect(mon.bounds);

    if (state.mode != CaptureMode::Freeform) {
        ComPtr<ID2D1SolidColorBrush> dimBrush;
        dc->CreateSolidColorBrush(theme_.backdropDim, &dimBrush);
        if (!dimBrush) return;

        if (selOnMon.empty()) {
            dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), dimBrush.Get());
            return;
        }

        const D2D1_RECT_F local = ToLocalRectF(selOnMon, mon);

        if (local.top > 0.0f) {
            dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, local.top), dimBrush.Get());
        }
        if (local.bottom < h) {
            dc->FillRectangle(D2D1::RectF(0.0f, local.bottom, w, h), dimBrush.Get());
        }
        if (local.left > 0.0f) {
            dc->FillRectangle(D2D1::RectF(0.0f, local.top, local.left, local.bottom), dimBrush.Get());
        }
        if (local.right < w) {
            dc->FillRectangle(D2D1::RectF(local.right, local.top, w, local.bottom), dimBrush.Get());
        }

        const bool previewHighlight = (state.mode == CaptureMode::Window || state.mode == CaptureMode::FullScreen) && !state.hasSelection;
        ComPtr<ID2D1SolidColorBrush> outerShadowBrush;
        ComPtr<ID2D1SolidColorBrush> innerBrush;
        dc->CreateSolidColorBrush(theme_.selectionOuterShadow, &outerShadowBrush);
        dc->CreateSolidColorBrush(previewHighlight ? theme_.accent : theme_.selectionInnerLine, &innerBrush);

        if (outerShadowBrush && !previewHighlight) {
            dc->DrawRectangle(local, outerShadowBrush.Get(), 2.6f * mt.dpiScale);
        }
        if (innerBrush) {
            dc->DrawRectangle(local, innerBrush.Get(), (previewHighlight ? 2.2f : 1.4f) * mt.dpiScale);
        }
    }

    if (selOnMon.empty()) {
        return;
    }

    if (snapshot_ && state.committedStrokes && (!state.committedStrokes->empty() || state.activeStroke != nullptr)) {
        RenderMarkupLive(
            dc,
            d2dFactory_.Get(),
            textRegular_.Get(),
            mon,
            mt.blurredBitmap.Get(),
            *snapshot_,
            *state.committedStrokes,
            state.activeStroke,
            state.showTextCaret,
            state.activeRect);
    }

    if (state.showHandles && state.mode != CaptureMode::Freeform) {
        const Rect fullSel = state.activeRect.normalized();
        const float r = 4.5f * mt.dpiScale;
        const Point handles[] = {
            { fullSel.left, fullSel.top },
            { (fullSel.left + fullSel.right) / 2, fullSel.top },
            { fullSel.right, fullSel.top },
            { fullSel.right, (fullSel.top + fullSel.bottom) / 2 },
            { fullSel.right, fullSel.bottom },
            { (fullSel.left + fullSel.right) / 2, fullSel.bottom },
            { fullSel.left, fullSel.bottom },
            { fullSel.left, (fullSel.top + fullSel.bottom) / 2 },
        };

        ComPtr<ID2D1SolidColorBrush> fillBrush;
        ComPtr<ID2D1SolidColorBrush> ringBrush;
        dc->CreateSolidColorBrush(theme_.handleFill, &fillBrush);
        dc->CreateSolidColorBrush(theme_.handleBorder, &ringBrush);
        if (fillBrush && ringBrush) {
            for (size_t idx = 0; idx < std::size(handles); ++idx) {
                if ((idx == 1 || idx == 5) && fullSel.width() < Scaled(24, mt.dpiScale)) continue;
                if ((idx == 3 || idx == 7) && fullSel.height() < Scaled(24, mt.dpiScale)) continue;

                const float lx = static_cast<float>(handles[idx].x - mon.bounds.left);
                const float ly = static_cast<float>(handles[idx].y - mon.bounds.top);
                if (lx < -r || lx > w + r || ly < -r || ly > h + r) continue;

                const D2D1_ELLIPSE ell = D2D1::Ellipse(D2D1::Point2F(lx, ly), r, r);
                dc->FillEllipse(ell, fillBrush.Get());
                dc->DrawEllipse(ell, ringBrush.Get(), 1.5f * mt.dpiScale);
            }
        }
    }

    if (state.showDimensionBadge) {
        const Rect fullSel = state.activeRect.normalized();
        const D2D1_RECT_F local = ToLocalRectF(selOnMon, mon);
        if (mon.bounds.contains({ fullSel.left, fullSel.top }) || selOnMon.width() >= Scaled(80, mt.dpiScale)) {
            wchar_t badgeBuf[64]{};
            swprintf_s(badgeBuf, L"%d \u00D7 %d", fullSel.width(), fullSel.height());
            std::wstring badgeText = badgeBuf;
            if (!state.selectionLabel.empty() && state.mode == CaptureMode::Window) {
                std::wstring shortTitle = state.selectionLabel;
                if (shortTitle.size() > 24) {
                    shortTitle = shortTitle.substr(0, 23) + L"\u2026";
                }
                badgeText += L"  \u2022  " + shortTitle;
            }

            const float s = mt.dpiScale;
            const float charW = 6.9f * s;
            const float padX = 10.0f * s;
            const float badgeW = (std::min)(static_cast<float>(mon.bounds.width()) - 20.0f * s, padX * 2.0f + static_cast<float>(badgeText.size()) * charW);
            const float badgeH = 25.0f * s;

            float bx = local.left;
            float by = local.top - badgeH - 7.0f * s;
            if (by < 8.0f * s) {
                by = local.top + 8.0f * s;
            }
            bx = std::clamp(bx, 8.0f * s, (std::max)(8.0f * s, w - badgeW - 8.0f * s));

            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(bx, by, bx + badgeW, by + badgeH), 6.0f * s, 6.0f * s);
            drawFluentPanel(mt, rr, theme_.panelSurface, theme_.panelBorder, 1.0f * s, true);

            ComPtr<ID2D1SolidColorBrush> textBrush;
            dc->CreateSolidColorBrush(theme_.textPrimary, &textBrush);
            if (textBrush) {
                dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(bx, by)));
                const D2D1_RECT_F scaledRect = D2D1::RectF(bx, by, bx + badgeW / s, by + badgeH / s);
                DrawTextCentered(dc, textBadge_.Get(), badgeText, scaledRect, textBrush.Get());
                dc->SetTransform(D2D1::Matrix3x2F::Identity());
            }
        }
    }
}

void OverlayRenderer::drawFluentIconGlyph(
    ID2D1RenderTarget* dc,
    wchar_t ch,
    IDWriteTextFormat* fmt,
    const D2D1_RECT_F& rect,
    ID2D1Brush* brush,
    float s) {

    if (!fmt || !brush) return;
    const wchar_t str[2] = { ch, L'\0' };
    dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(rect.left, rect.top)));
    const D2D1_RECT_F scaled = D2D1::RectF(
        rect.left,
        rect.top,
        rect.left + (rect.right - rect.left) / s,
        rect.top + (rect.bottom - rect.top) / s);
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    dc->DrawText(str, 1, fmt, scaled, brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

void OverlayRenderer::drawTextExtractGlyph(ID2D1RenderTarget* dc, const D2D1_RECT_F& iconRect, ID2D1Brush* brush, float s) {
    // Win11 Snipping Tool "Text actions / Text extractor" icon:
    // Four rounded scan corner brackets enclosing 3 horizontal text lines.
    const float stroke = 1.45f * s;
    const float l = iconRect.left;
    const float t = iconRect.top;
    const float r = iconRect.right;
    const float b = iconRect.bottom;
    const float arm = 3.6f * s;

    // Top-left bracket
    dc->DrawLine(D2D1::Point2F(l, t + arm), D2D1::Point2F(l, t), brush, stroke);
    dc->DrawLine(D2D1::Point2F(l, t), D2D1::Point2F(l + arm, t), brush, stroke);
    // Top-right bracket
    dc->DrawLine(D2D1::Point2F(r - arm, t), D2D1::Point2F(r, t), brush, stroke);
    dc->DrawLine(D2D1::Point2F(r, t), D2D1::Point2F(r, t + arm), brush, stroke);
    // Bottom-left bracket
    dc->DrawLine(D2D1::Point2F(l, b - arm), D2D1::Point2F(l, b), brush, stroke);
    dc->DrawLine(D2D1::Point2F(l, b), D2D1::Point2F(l + arm, b), brush, stroke);
    // Bottom-right bracket
    dc->DrawLine(D2D1::Point2F(r - arm, b), D2D1::Point2F(r, b), brush, stroke);
    dc->DrawLine(D2D1::Point2F(r, b), D2D1::Point2F(r, b - arm), brush, stroke);

    // 3 crisp text lines inside the scan box
    const float padX = 3.2f * s;
    const float midY = (t + b) * 0.5f;
    dc->DrawLine(D2D1::Point2F(l + padX, midY - 3.2f * s), D2D1::Point2F(r - padX, midY - 3.2f * s), brush, stroke);
    dc->DrawLine(D2D1::Point2F(l + padX, midY), D2D1::Point2F(r - padX, midY), brush, stroke);
    dc->DrawLine(D2D1::Point2F(l + padX, midY + 3.2f * s), D2D1::Point2F(r - padX - 2.4f * s, midY + 3.2f * s), brush, stroke);
}

void OverlayRenderer::drawModeGlyph(
    ID2D1RenderTarget* dc,
    OverlayControlId id,
    const D2D1_RECT_F& iconRect,
    ID2D1Brush* brush,
    float s,
    CaptureMode activeForm) {

    if (hasFluentIconFont_ && iconFormat_) {
        wchar_t glyph = 0;
        switch (id) {
        case OverlayControlId::ToggleSnip: glyph = kIconCamera; break;
        case OverlayControlId::ToggleVideo: glyph = kIconVideo; break;
        case OverlayControlId::FormMenuRectangle: glyph = kIconRectSnip; break;
        case OverlayControlId::FormMenuWindow: glyph = kIconWindowSnip; break;
        case OverlayControlId::FormMenuFullScreen: glyph = kIconFullScreenSnip; break;
        case OverlayControlId::FormMenuFreeform: glyph = kIconFreeformSnip; break;
        case OverlayControlId::ToggleMarkup:
        case OverlayControlId::MarkupPen: glyph = kIconInkingTool; break;
        case OverlayControlId::MarkupHighlighter: glyph = kIconHighlight; break;
        case OverlayControlId::ModeColorPicker: glyph = kIconEyedropper; break;
        case OverlayControlId::ToolbarClose: glyph = kIconChromeClose; break;
        case OverlayControlId::MarkupUndo: glyph = kIconUndo; break;
        case OverlayControlId::MarkupRedo: glyph = kIconRedo; break;
        case OverlayControlId::TextBarBack: glyph = kIconBack; break;
        case OverlayControlId::TextBarCopyAll: glyph = kIconCopy; break;
        default: break;
        }
        if (glyph != 0) {
            drawFluentIconGlyph(dc, glyph, iconFormat_.Get(), iconRect, brush, s);
            return;
        }
        if (id == OverlayControlId::FormDropdown) {
            // Left: active form icon, Right: ChevronDown
            const D2D1_RECT_F leftR = D2D1::RectF(iconRect.left + 2.0f * s, iconRect.top, iconRect.right - 14.0f * s, iconRect.bottom);
            const D2D1_RECT_F chevR = D2D1::RectF(iconRect.right - 16.0f * s, iconRect.top + 1.0f * s, iconRect.right - 2.0f * s, iconRect.bottom);
            drawFluentIconGlyph(dc, FormGlyphForMode(activeForm), iconFormat_.Get(), leftR, brush, s);
            drawFluentIconGlyph(dc, kIconChevronDown, iconSmallFormat_.Get(), chevR, brush, s);
            return;
        }
    }

    if (id == OverlayControlId::ToggleTextExtract) {
        drawTextExtractGlyph(dc, iconRect, brush, s);
        return;
    }

    // Vector shapes for Markup geometry / redaction tools and fallback glyphs.
    const float stroke = 1.5f * s;
    const float l = iconRect.left;
    const float t = iconRect.top;
    const float r = iconRect.right;
    const float b = iconRect.bottom;
    const float cx = (l + r) * 0.5f;
    const float cy = (t + b) * 0.5f;

    if (id == OverlayControlId::MarkupArrow) {
        dc->DrawLine(D2D1::Point2F(l + 1.5f * s, b - 1.5f * s), D2D1::Point2F(r - 1.5f * s, t + 1.5f * s), brush, stroke);
        dc->DrawLine(D2D1::Point2F(r - 6.0f * s, t + 1.5f * s), D2D1::Point2F(r - 1.5f * s, t + 1.5f * s), brush, stroke);
        dc->DrawLine(D2D1::Point2F(r - 1.5f * s, t + 1.5f * s), D2D1::Point2F(r - 1.5f * s, t + 6.0f * s), brush, stroke);
    } else if (id == OverlayControlId::MarkupRect) {
        dc->DrawRectangle(D2D1::RectF(l + 1.5f * s, t + 2.0f * s, r - 1.5f * s, b - 2.0f * s), brush, stroke);
    } else if (id == OverlayControlId::MarkupEllipse) {
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), (r - l) * 0.42f, (b - t) * 0.36f), brush, stroke);
    } else if (id == OverlayControlId::MarkupText) {
        dc->DrawLine(D2D1::Point2F(l + 2.0f * s, t + 2.0f * s), D2D1::Point2F(r - 2.0f * s, t + 2.0f * s), brush, stroke);
        dc->DrawLine(D2D1::Point2F(cx, t + 2.0f * s), D2D1::Point2F(cx, b - 1.5f * s), brush, stroke);
    } else if (id == OverlayControlId::MarkupMosaic) {
        dc->FillRectangle(D2D1::RectF(l + 1.5f * s, t + 1.5f * s, cx - 0.5f * s, cy - 0.5f * s), brush);
        dc->FillRectangle(D2D1::RectF(cx + 0.5f * s, cy + 0.5f * s, r - 1.5f * s, b - 1.5f * s), brush);
        dc->DrawRectangle(D2D1::RectF(cx + 0.5f * s, t + 1.5f * s, r - 1.5f * s, cy - 0.5f * s), brush, 1.0f * s);
        dc->DrawRectangle(D2D1::RectF(l + 1.5f * s, cy + 0.5f * s, cx - 0.5f * s, b - 1.5f * s), brush, 1.0f * s);
    } else if (id == OverlayControlId::MarkupBlur) {
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 4.8f * s, 4.8f * s), brush, 1.2f * s);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.0f * s, 2.0f * s), brush);
    } else if (id == OverlayControlId::ActionDiscard || id == OverlayControlId::IfeoDismissForever || id == OverlayControlId::ToolbarClose) {
        dc->DrawLine(D2D1::Point2F(l, t), D2D1::Point2F(r, b), brush, stroke);
        dc->DrawLine(D2D1::Point2F(r, t), D2D1::Point2F(l, b), brush, stroke);
    }
}

void OverlayRenderer::drawControlTooltip(
    MonitorTarget& mt,
    const Rect& anchorBar,
    const std::vector<ControlHitRect>& buttons,
    OverlayControlId hovered) {

    const std::wstring tip = ControlTooltipLabel(hovered);
    if (tip.empty()) return;

    const Rect* btnGlobal = nullptr;
    for (const auto& btn : buttons) {
        if (btn.id == hovered) {
            btnGlobal = &btn.rect;
            break;
        }
    }
    if (!btnGlobal) return;

    const MonitorCapture& mon = *mt.capture;
    ID2D1RenderTarget* dc = mt.dc.Get();
    const float s = mt.dpiScale;
    const D2D1_RECT_F br = ToLocalRectF(*btnGlobal, mon);

    const float tipW = (std::max)(58.0f * s, static_cast<float>(tip.size()) * 6.3f * s + 18.0f * s);
    const float tipH = 24.0f * s;
    float tipX = (br.left + br.right - tipW) * 0.5f;
    tipX = std::clamp(tipX, 8.0f * s, (std::max)(8.0f * s, static_cast<float>(mon.bounds.width()) - tipW - 8.0f * s));
    const float tipY = static_cast<float>(anchorBar.bottom - mon.bounds.top) + 7.0f * s;

    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(tipX, tipY, tipX + tipW, tipY + tipH), 6.0f * s, 6.0f * s);
    drawFluentPanel(mt, rr, theme_.tooltipSurface, theme_.panelBorder, 1.0f * s, true);

    ComPtr<ID2D1SolidColorBrush> textBrush;
    dc->CreateSolidColorBrush(theme_.textPrimary, &textBrush);
    if (textBrush) {
        dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(tipX, tipY)));
        DrawTextCentered(dc, textSmall_.Get(), tip, D2D1::RectF(tipX, tipY, tipX + tipW / s, tipY + tipH / s), textBrush.Get());
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }
}

void OverlayRenderer::drawTextExtractorOverlay(MonitorTarget& mt, const OverlayViewState& state) {
    ID2D1RenderTarget* dc = mt.dc.Get();
    const MonitorCapture& mon = *mt.capture;
    const float w = static_cast<float>(mon.bounds.width());
    const float h = static_cast<float>(mon.bounds.height());
    const float s = mt.dpiScale;
    const float uiP = std::clamp(state.textExtractProgress, 0.0f, 1.0f);
    const float resP = std::clamp(state.ocrResultsProgress, 0.0f, 1.0f);

    // Subtle scrim keeps screen text sharp and readable while signaling Text Extractor mode.
    const float scrimAlpha = (theme_.isLight ? 0.18f : 0.28f) * uiP;
    ComPtr<ID2D1SolidColorBrush> scrimBrush;
    dc->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, scrimAlpha), &scrimBrush);

    const Rect scopeOnMon = state.ocrScopeRect.empty() ? Rect{} : state.ocrScopeRect.normalized().intersect(mon.bounds);
    if (!state.ocrScopeRect.empty()) {
        ComPtr<ID2D1SolidColorBrush> outerDimBrush;
        D2D1_COLOR_F dimColor = theme_.backdropDim;
        dimColor.a *= uiP;
        dc->CreateSolidColorBrush(dimColor, &outerDimBrush);
        if (scopeOnMon.empty()) {
            if (outerDimBrush) dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), outerDimBrush.Get());
        } else {
            const D2D1_RECT_F local = ToLocalRectF(scopeOnMon, mon);
            if (outerDimBrush) {
                if (local.top > 0.0f) dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, local.top), outerDimBrush.Get());
                if (local.bottom < h) dc->FillRectangle(D2D1::RectF(0.0f, local.bottom, w, h), outerDimBrush.Get());
                if (local.left > 0.0f) dc->FillRectangle(D2D1::RectF(0.0f, local.top, local.left, local.bottom), outerDimBrush.Get());
                if (local.right < w) dc->FillRectangle(D2D1::RectF(local.right, local.top, w, local.bottom), outerDimBrush.Get());
            }
            if (scrimBrush) dc->FillRectangle(local, scrimBrush.Get());
            ComPtr<ID2D1SolidColorBrush> accentOutline;
            dc->CreateSolidColorBrush(D2D1::ColorF(theme_.accent.r, theme_.accent.g, theme_.accent.b, theme_.accent.a * uiP), &accentOutline);
            if (accentOutline) dc->DrawRectangle(local, accentOutline.Get(), 1.5f * s);
        }
    } else if (scrimBrush) {
        dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), scrimBrush.Get());
    }

    // Render detected word highlights across this monitor with smooth fade-in.
    if (state.ocrLines && !state.ocrLines->empty() && resP > 0.005f) {
        ComPtr<ID2D1SolidColorBrush> idleWordFill;
        ComPtr<ID2D1SolidColorBrush> hoverWordFill;
        ComPtr<ID2D1SolidColorBrush> hoverWordBorder;
        ComPtr<ID2D1SolidColorBrush> selWordFill;
        ComPtr<ID2D1SolidColorBrush> selWordBorder;

        dc->CreateSolidColorBrush(
            theme_.isLight ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.11f * resP) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f * resP),
            &idleWordFill);
        dc->CreateSolidColorBrush(
            theme_.isLight ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f * resP) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.30f * resP),
            &hoverWordFill);
        dc->CreateSolidColorBrush(
            D2D1::ColorF(theme_.panelBorder.r, theme_.panelBorder.g, theme_.panelBorder.b, theme_.panelBorder.a * resP),
            &hoverWordBorder);
        dc->CreateSolidColorBrush(D2D1::ColorF(theme_.accent.r, theme_.accent.g, theme_.accent.b, 0.42f * resP), &selWordFill);
        dc->CreateSolidColorBrush(
            D2D1::ColorF(theme_.accent.r, theme_.accent.g, theme_.accent.b, theme_.accent.a * resP),
            &selWordBorder);

        int flatIdx = 0;
        for (const auto& line : *state.ocrLines) {
            for (const auto& word : line.words) {
                const int curIdx = flatIdx++;
                const Rect wb = word.bounds.intersect(mon.bounds);
                if (wb.empty()) continue;

                const bool isSelected = state.ocrWordSelected &&
                    curIdx >= 0 &&
                    static_cast<size_t>(curIdx) < state.ocrWordSelected->size() &&
                    (*state.ocrWordSelected)[static_cast<size_t>(curIdx)];
                const bool isHovered = (state.ocrHoveredWordFlatIndex == curIdx);

                D2D1_RECT_F wr = ToLocalRectF(wb, mon);
                wr.left -= 1.5f;
                wr.top -= 1.0f;
                wr.right += 1.5f;
                wr.bottom += 1.0f;
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(wr, 3.0f, 3.0f);

                if (isSelected) {
                    if (selWordFill) dc->FillRoundedRectangle(rr, selWordFill.Get());
                    if (selWordBorder) dc->DrawRoundedRectangle(rr, selWordBorder.Get(), 1.1f * s);
                } else if (isHovered) {
                    if (hoverWordFill) dc->FillRoundedRectangle(rr, hoverWordFill.Get());
                    if (hoverWordBorder) dc->DrawRoundedRectangle(rr, hoverWordBorder.Get(), 1.0f * s);
                } else if (idleWordFill) {
                    dc->FillRoundedRectangle(rr, idleWordFill.Get());
                }
            }
        }
    }

    // Marquee selection box when dragging in empty space.
    if (state.ocrDraggingBox) {
        const Rect dragOnMon = state.ocrDragRect.normalized().intersect(mon.bounds);
        if (!dragOnMon.empty()) {
            const D2D1_RECT_F dr = ToLocalRectF(dragOnMon, mon);
            ComPtr<ID2D1SolidColorBrush> fillB;
            ComPtr<ID2D1SolidColorBrush> lineB;
            dc->CreateSolidColorBrush(D2D1::ColorF(theme_.accent.r, theme_.accent.g, theme_.accent.b, 0.16f), &fillB);
            dc->CreateSolidColorBrush(theme_.accent, &lineB);
            if (fillB) dc->FillRectangle(dr, fillB.Get());
            if (lineB) dc->DrawRectangle(dr, lineB.Get(), 1.5f * s);
        }
    }
}

void OverlayRenderer::drawTextExtractBar(MonitorTarget& mt, const OverlayViewState& state) {
    const MonitorCapture& mon = *mt.capture;
    if (state.activeMonitor != mon.hmon) {
        return;
    }

    ID2D1RenderTarget* dc = mt.dc.Get();
    const float s = mt.dpiScale;
    const float p = std::clamp(state.textExtractProgress, 0.0f, 1.0f);
    if (p <= 0.005f) {
        return;
    }

    const TextExtractBarLayout layout = ComputeTextExtractBarLayout(mon);
    D2D1_RECT_F barLocal = ToLocalRectF(layout.barRect, mon);
    const float offsetY = -(1.0f - p) * 8.0f * s;
    barLocal.top += offsetY;
    barLocal.bottom += offsetY;

    bool pushedAnimLayer = false;
    if (mt.animLayer && p < 0.999f) {
        const float pad = 12.0f * s;
        const D2D1_RECT_F layerBounds = D2D1::RectF(
            barLocal.left - pad,
            barLocal.top - pad,
            barLocal.right + pad,
            barLocal.bottom + pad + 42.0f * s);
        dc->PushLayer(
            D2D1::LayerParameters(layerBounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), p),
            mt.animLayer.Get());
        pushedAnimLayer = true;
    }

    drawFluentPanel(mt, D2D1::RoundedRect(barLocal, 8.0f * s, 8.0f * s), theme_.panelSurface, theme_.panelBorder, 1.0f * s, true);

    bool hasAnyWords = false;
    if (state.ocrLines) {
        for (const auto& l : *state.ocrLines) {
            if (!l.words.empty()) { hasAnyWords = true; break; }
        }
    }
    bool hasSelectedWords = false;
    if (state.ocrWordSelected) {
        for (bool sel : *state.ocrWordSelected) {
            if (sel) { hasSelectedWords = true; break; }
        }
    }

    ComPtr<ID2D1SolidColorBrush> primaryBrush;
    ComPtr<ID2D1SolidColorBrush> secondaryBrush;
    ComPtr<ID2D1SolidColorBrush> mutedBrush;
    ComPtr<ID2D1SolidColorBrush> dividerBrush;
    ComPtr<ID2D1SolidColorBrush> accentBrush;
    ComPtr<ID2D1SolidColorBrush> accentTextBrush;
    ComPtr<ID2D1SolidColorBrush> activeBorderBrush;
    ComPtr<ID2D1SolidColorBrush> closeFgBrush;
    dc->CreateSolidColorBrush(theme_.textPrimary, &primaryBrush);
    dc->CreateSolidColorBrush(theme_.textSecondary, &secondaryBrush);
    dc->CreateSolidColorBrush(D2D1::ColorF(theme_.textSecondary.r, theme_.textSecondary.g, theme_.textSecondary.b, 0.42f), &mutedBrush);
    dc->CreateSolidColorBrush(theme_.divider, &dividerBrush);
    dc->CreateSolidColorBrush(theme_.accent, &accentBrush);
    dc->CreateSolidColorBrush(theme_.accentText, &accentTextBrush);
    dc->CreateSolidColorBrush(theme_.buttonActiveBorder, &activeBorderBrush);
    dc->CreateSolidColorBrush(theme_.closeHoverFg, &closeFgBrush);

    for (const auto& btn : layout.buttons) {
        D2D1_RECT_F br = ToLocalRectF(btn.rect, mon);
        br.top += offsetY;
        br.bottom += offsetY;
        const bool hovered = (state.hoveredControl == btn.id);
        const bool pressed = (state.pressedControl == btn.id);
        const bool isDisabled =
            (btn.id == OverlayControlId::TextBarCopyAll && !hasAnyWords) ||
            (btn.id == OverlayControlId::TextBarCopySelected && !hasSelectedWords);

        const bool isActiveToggle = (btn.id == OverlayControlId::TextBarRemoveLineBreaks && state.ocrRemoveLineBreaks);

        D2D1_COLOR_F bg = theme_.buttonIdle;
        if (btn.id == OverlayControlId::ToolbarClose) {
            bg = (pressed || hovered) ? theme_.closeHoverBg : D2D1::ColorF(0, 0, 0, 0);
        } else if (btn.id == OverlayControlId::TextBarBack) {
            bg = pressed ? theme_.buttonPressed : (hovered ? theme_.buttonHover : D2D1::ColorF(0, 0, 0, 0));
        } else if (btn.id == OverlayControlId::TextBarCopyAll) {
            if (isDisabled) bg = theme_.buttonIdle;
            else bg = pressed ? theme_.accentPressed : (hovered ? theme_.accentHover : theme_.accent);
        } else if (isDisabled) {
            bg = D2D1::ColorF(0, 0, 0, 0);
        } else if (isActiveToggle) {
            bg = hovered ? theme_.buttonHover : theme_.buttonActiveBg;
        } else {
            bg = pressed ? theme_.buttonPressed : (hovered ? theme_.buttonHover : theme_.buttonIdle);
        }

        if (bg.a > 0.0f) {
            ComPtr<ID2D1SolidColorBrush> bgBrush;
            dc->CreateSolidColorBrush(bg, &bgBrush);
            if (bgBrush) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(br, 5.0f * s, 5.0f * s), bgBrush.Get());
            }
        }
        if (isActiveToggle && activeBorderBrush) {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(br, 5.0f * s, 5.0f * s), activeBorderBrush.Get(), 1.0f * s);
            if (accentBrush) {
                const float indW = 16.0f * s;
                const float indH = 2.4f * s;
                dc->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF((br.left + br.right - indW) * 0.5f, br.bottom - indH - 1.0f * s, (br.left + br.right + indW) * 0.5f, br.bottom - 1.0f * s), indH * 0.5f, indH * 0.5f),
                    accentBrush.Get());
            }
        }

        if ((btn.id == OverlayControlId::TextBarBack || btn.id == OverlayControlId::TextBarRemoveLineBreaks) && dividerBrush) {
            const float dx = br.right + 5.0f * s;
            dc->DrawLine(D2D1::Point2F(dx, br.top + 6.0f * s), D2D1::Point2F(dx, br.bottom - 6.0f * s), dividerBrush.Get(), 1.0f * s);
        }

        if (btn.id == OverlayControlId::TextBarBack || btn.id == OverlayControlId::ToolbarClose) {
            ID2D1Brush* fg = (btn.id == OverlayControlId::ToolbarClose && (hovered || pressed)) ? closeFgBrush.Get() : primaryBrush.Get();
            drawModeGlyph(dc, btn.id, br, fg, s);
            continue;
        }

        ID2D1Brush* fg = primaryBrush.Get();
        if (isDisabled) fg = mutedBrush.Get();
        else if (btn.id == OverlayControlId::TextBarCopyAll) fg = accentTextBrush.Get();

        std::wstring label;
        if (btn.id == OverlayControlId::TextBarCopyAll) label = L"Copy all text";
        else if (btn.id == OverlayControlId::TextBarCopySelected) label = L"Copy selected";
        else if (btn.id == OverlayControlId::TextBarRemoveLineBreaks) label = L"Remove line breaks";

        float textLeft = br.left;
        if (btn.id == OverlayControlId::TextBarCopyAll && hasFluentIconFont_ && iconFormat_) {
            const D2D1_RECT_F iconR = D2D1::RectF(br.left + 8.0f * s, br.top, br.left + 28.0f * s, br.bottom);
            drawFluentIconGlyph(dc, kIconCopy, iconFormat_.Get(), iconR, fg, s);
            textLeft = br.left + 26.0f * s;
        }

        dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(textLeft, br.top)));
        DrawTextCentered(
            dc,
            (btn.id == OverlayControlId::TextBarCopyAll) ? textSemibold_.Get() : textRegular_.Get(),
            label,
            D2D1::RectF(textLeft, br.top, textLeft + (br.right - textLeft - 4.0f * s) / s, br.top + (br.bottom - br.top) / s),
            fg);
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }

    if (state.ocrScanning) {
        const float pillW = 166.0f * s;
        const float pillH = 26.0f * s;
        const float px = (barLocal.left + barLocal.right - pillW) * 0.5f;
        const float py = barLocal.bottom + 8.0f * s;
        const float pulse = 0.40f + 0.60f * (0.5f + 0.5f * std::sin(state.ocrScanPulsePhase));
        drawFluentPanel(
            mt,
            D2D1::RoundedRect(D2D1::RectF(px, py, px + pillW, py + pillH), 6.0f * s, 6.0f * s),
            theme_.tooltipSurface,
            D2D1::ColorF(theme_.accent.r, theme_.accent.g, theme_.accent.b, 0.35f + 0.50f * pulse),
            1.0f * s,
            true);
        ComPtr<ID2D1SolidColorBrush> dotBrush;
        dc->CreateSolidColorBrush(D2D1::ColorF(theme_.accent.r, theme_.accent.g, theme_.accent.b, pulse), &dotBrush);
        if (dotBrush) {
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px + 13.0f * s, py + pillH * 0.5f), 3.4f * s, 3.4f * s), dotBrush.Get());
        }
        if (primaryBrush) {
            const float textX = px + 14.0f * s;
            dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(textX, py)));
            DrawTextCentered(dc, textSmall_.Get(), L"Scanning screen text\u2026", D2D1::RectF(textX, py, textX + (pillW - 18.0f * s) / s, py + pillH / s), primaryBrush.Get());
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
    } else if (p >= 0.95f) {
        drawControlTooltip(mt, layout.barRect, layout.buttons, state.hoveredControl);
    }

    if (pushedAnimLayer) {
        dc->PopLayer();
    }
}

void OverlayRenderer::drawToolbar(MonitorTarget& mt, const OverlayViewState& state) {
    const MonitorCapture& mon = *mt.capture;
    if (state.activeMonitor != mon.hmon) {
        return;
    }
    if (state.textExtractMode) {
        drawTextExtractBar(mt, state);
        return;
    }

    ID2D1RenderTarget* dc = mt.dc.Get();
    const float s = mt.dpiScale;
    const ToolbarLayout layout = ComputeToolbarLayout(mon);
    const D2D1_RECT_F pillLocal = ToLocalRectF(layout.pillRect, mon);
    const float outerRadius = 8.0f * s;

    drawFluentPanel(mt, D2D1::RoundedRect(pillLocal, outerRadius, outerRadius), theme_.panelSurface, theme_.panelBorder, 1.0f * s, true);

    // Recessed Snip | Video segmented toggle track
    const D2D1_RECT_F segTrackLocal = ToLocalRectF(layout.segmentTrackRect, mon);
    ComPtr<ID2D1SolidColorBrush> segBgBrush;
    ComPtr<ID2D1SolidColorBrush> segBorderBrush;
    dc->CreateSolidColorBrush(theme_.segmentTrackBg, &segBgBrush);
    dc->CreateSolidColorBrush(theme_.segmentTrackBorder, &segBorderBrush);
    if (segBgBrush) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(segTrackLocal, 6.0f * s, 6.0f * s), segBgBrush.Get());
    }
    if (segBorderBrush) {
        dc->DrawRoundedRectangle(D2D1::RoundedRect(segTrackLocal, 6.0f * s, 6.0f * s), segBorderBrush.Get(), 1.0f * s);
    }

    ComPtr<ID2D1SolidColorBrush> primaryBrush;
    ComPtr<ID2D1SolidColorBrush> secondaryBrush;
    ComPtr<ID2D1SolidColorBrush> dividerBrush;
    ComPtr<ID2D1SolidColorBrush> accentBrush;
    ComPtr<ID2D1SolidColorBrush> activeBorderBrush;
    ComPtr<ID2D1SolidColorBrush> segSelBorderBrush;
    ComPtr<ID2D1SolidColorBrush> closeFgBrush;
    dc->CreateSolidColorBrush(theme_.textPrimary, &primaryBrush);
    dc->CreateSolidColorBrush(theme_.textSecondary, &secondaryBrush);
    dc->CreateSolidColorBrush(theme_.divider, &dividerBrush);
    dc->CreateSolidColorBrush(theme_.accent, &accentBrush);
    dc->CreateSolidColorBrush(theme_.buttonActiveBorder, &activeBorderBrush);
    dc->CreateSolidColorBrush(theme_.segmentSelectedBorder, &segSelBorderBrush);
    dc->CreateSolidColorBrush(theme_.closeHoverFg, &closeFgBrush);

    for (const auto& btn : layout.buttons) {
        const D2D1_RECT_F br = ToLocalRectF(btn.rect, mon);
        const bool hovered = (state.hoveredControl == btn.id);
        const bool pressed = (state.pressedControl == btn.id);

        const bool isSegmentBtn = (btn.id == OverlayControlId::ToggleSnip || btn.id == OverlayControlId::ToggleVideo);
        const bool isSegmentActive =
            (btn.id == OverlayControlId::ToggleSnip && !state.recordMode) ||
            (btn.id == OverlayControlId::ToggleVideo && state.recordMode);

        const bool isToolActive =
            (btn.id == OverlayControlId::FormDropdown && state.formDropdownOpen) ||
            (btn.id == OverlayControlId::ToggleMarkup && state.markupActive) ||
            (btn.id == OverlayControlId::ModeColorPicker && state.mode == CaptureMode::ColorPicker) ||
            (btn.id == OverlayControlId::ToggleTextExtract && state.textExtractMode);

        D2D1_COLOR_F bg = D2D1::ColorF(0, 0, 0, 0);
        if (btn.id == OverlayControlId::ToolbarClose) {
            if (pressed || hovered) bg = theme_.closeHoverBg;
        } else if (isSegmentBtn) {
            if (isSegmentActive) bg = theme_.segmentSelectedBg;
            else if (pressed) bg = theme_.buttonPressed;
            else if (hovered) bg = theme_.buttonHover;
        } else if (pressed) {
            bg = theme_.buttonPressed;
        } else if (isToolActive) {
            bg = hovered ? theme_.buttonHover : theme_.buttonActiveBg;
        } else if (hovered) {
            bg = theme_.buttonHover;
        }

        const float btnRadius = isSegmentBtn ? 4.5f * s : 5.0f * s;
        if (bg.a > 0.0f) {
            ComPtr<ID2D1SolidColorBrush> btnFill;
            dc->CreateSolidColorBrush(bg, &btnFill);
            if (btnFill) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(br, btnRadius, btnRadius), btnFill.Get());
            }
        }

        if (isSegmentBtn && isSegmentActive && segSelBorderBrush) {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(br, btnRadius, btnRadius), segSelBorderBrush.Get(), 1.0f * s);
        } else if (isToolActive && activeBorderBrush) {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(br, btnRadius, btnRadius), activeBorderBrush.Get(), 1.0f * s);
            if (accentBrush && btn.id != OverlayControlId::FormDropdown) {
                const float indW = 14.0f * s;
                const float indH = 2.5f * s;
                const float indX = (br.left + br.right - indW) * 0.5f;
                const float indY = br.bottom - indH - 1.2f * s;
                dc->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(indX, indY, indX + indW, indY + indH), indH * 0.5f, indH * 0.5f),
                    accentBrush.Get());
            }
        }

        // Subtle divider before Close button
        if (btn.id == OverlayControlId::ToggleTextExtract && dividerBrush) {
            const float dx = br.right + 5.0f * s;
            dc->DrawLine(D2D1::Point2F(dx, br.top + 6.0f * s), D2D1::Point2F(dx, br.bottom - 6.0f * s), dividerBrush.Get(), 1.0f * s);
        }

        ID2D1Brush* fg = primaryBrush.Get();
        if (btn.id == OverlayControlId::ToolbarClose && (hovered || pressed)) {
            fg = closeFgBrush.Get();
        } else if (isSegmentBtn) {
            fg = (isSegmentActive || hovered) ? primaryBrush.Get() : secondaryBrush.Get();
        } else if (!isToolActive && !hovered && btn.id != OverlayControlId::FormDropdown) {
            fg = secondaryBrush.Get();
        }

        if (btn.id == OverlayControlId::FormDropdown) {
            drawModeGlyph(dc, btn.id, br, fg, s, state.activeForm);
        } else if (btn.id == OverlayControlId::ToggleTextExtract) {
            const float iconSize = 14.0f * s;
            const float cx = (br.left + br.right) * 0.5f;
            const float cy = (br.top + br.bottom) * 0.5f;
            drawModeGlyph(dc, btn.id, D2D1::RectF(cx - iconSize * 0.5f, cy - iconSize * 0.5f, cx + iconSize * 0.5f, cy + iconSize * 0.5f), fg, s);
        } else if (hasFluentIconFont_) {
            drawModeGlyph(dc, btn.id, br, fg, s, state.activeForm);
        } else {
            const float iconSize = 13.0f * s;
            const float cx = (br.left + br.right) * 0.5f;
            const float cy = (br.top + br.bottom) * 0.5f;
            drawModeGlyph(dc, btn.id, D2D1::RectF(cx - iconSize * 0.5f, cy - iconSize * 0.5f, cx + iconSize * 0.5f, cy + iconSize * 0.5f), fg, s, state.activeForm);
        }
    }

    if (state.formDropdownProgress > 0.005f) {
        drawFormDropdown(mt, state);
    } else if (!state.markupActive) {
        drawControlTooltip(mt, layout.pillRect, layout.buttons, state.hoveredControl);
    }
}

void OverlayRenderer::drawFormDropdown(MonitorTarget& mt, const OverlayViewState& state) {
    const float p = std::clamp(state.formDropdownProgress, 0.0f, 1.0f);
    if (p <= 0.005f) {
        return;
    }

    const MonitorCapture& mon = *mt.capture;
    ID2D1RenderTarget* dc = mt.dc.Get();
    const float s = mt.dpiScale;
    const FormDropdownLayout layout = ComputeFormDropdownLayout(mon);
    const D2D1_RECT_F menuLocal = ToLocalRectF(layout.menuRect, mon);

    const float fullH = menuLocal.bottom - menuLocal.top;
    const float revealH = fullH * (0.45f + 0.55f * p);
    const float offsetY = -(1.0f - p) * 10.0f * s;
    const D2D1_RECT_F animMenu = D2D1::RectF(
        menuLocal.left,
        menuLocal.top + offsetY,
        menuLocal.right,
        menuLocal.top + offsetY + revealH);

    bool pushedFadeLayer = false;
    if (mt.animLayer && p < 0.999f) {
        const float pad = 12.0f * s;
        const D2D1_RECT_F layerBounds = D2D1::RectF(
            animMenu.left - pad,
            animMenu.top - pad,
            animMenu.right + pad,
            animMenu.bottom + pad);
        dc->PushLayer(
            D2D1::LayerParameters(layerBounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), p),
            mt.animLayer.Get());
        pushedFadeLayer = true;
    }

    drawFluentPanel(mt, D2D1::RoundedRect(animMenu, 8.0f * s, 8.0f * s), theme_.menuSurface, theme_.panelBorder, 1.0f * s, true);

    dc->PushAxisAlignedClip(animMenu, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    ComPtr<ID2D1SolidColorBrush> primaryBrush;
    ComPtr<ID2D1SolidColorBrush> secondaryBrush;
    ComPtr<ID2D1SolidColorBrush> accentBrush;
    dc->CreateSolidColorBrush(theme_.textPrimary, &primaryBrush);
    dc->CreateSolidColorBrush(theme_.textSecondary, &secondaryBrush);
    dc->CreateSolidColorBrush(theme_.accent, &accentBrush);

    for (const auto& item : layout.items) {
        D2D1_RECT_F ir = ToLocalRectF(item.rect, mon);
        ir.top += offsetY;
        ir.bottom += offsetY;
        const bool isActive =
            (item.id == OverlayControlId::FormMenuRectangle && state.activeForm == CaptureMode::Rectangle) ||
            (item.id == OverlayControlId::FormMenuWindow && state.activeForm == CaptureMode::Window) ||
            (item.id == OverlayControlId::FormMenuFullScreen && state.activeForm == CaptureMode::FullScreen) ||
            (item.id == OverlayControlId::FormMenuFreeform && state.activeForm == CaptureMode::Freeform);

        const bool hovered = (state.hoveredControl == item.id);
        const bool pressed = (state.pressedControl == item.id);

        if (pressed || hovered || isActive) {
            D2D1_COLOR_F bg = pressed ? theme_.buttonPressed : (hovered ? theme_.buttonHover : theme_.buttonActiveBg);
            ComPtr<ID2D1SolidColorBrush> bgBrush;
            dc->CreateSolidColorBrush(bg, &bgBrush);
            if (bgBrush) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(ir, 5.0f * s, 5.0f * s), bgBrush.Get());
            }
        }

        if (isActive && accentBrush) {
            const float indW = 3.0f * s;
            const float indH = 16.0f * s;
            const float indX = ir.left + 2.5f * s;
            const float indY = (ir.top + ir.bottom - indH) * 0.5f;
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(indX, indY, indX + indW, indY + indH), indW * 0.5f, indW * 0.5f),
                accentBrush.Get());
        }

        const D2D1_RECT_F iconR = D2D1::RectF(ir.left + 10.0f * s, ir.top, ir.left + 32.0f * s, ir.bottom);
        ID2D1Brush* fg = (isActive || hovered) ? primaryBrush.Get() : secondaryBrush.Get();
        if (hasFluentIconFont_ && iconMenuFormat_) {
            wchar_t glyph = kIconRectSnip;
            if (item.id == OverlayControlId::FormMenuWindow) glyph = kIconWindowSnip;
            else if (item.id == OverlayControlId::FormMenuFullScreen) glyph = kIconFullScreenSnip;
            else if (item.id == OverlayControlId::FormMenuFreeform) glyph = kIconFreeformSnip;
            drawFluentIconGlyph(dc, glyph, iconMenuFormat_.Get(), iconR, fg, s);
        }

        std::wstring label;
        if (item.id == OverlayControlId::FormMenuRectangle) label = L"Rectangle";
        else if (item.id == OverlayControlId::FormMenuWindow) label = L"Window";
        else if (item.id == OverlayControlId::FormMenuFullScreen) label = L"Full screen";
        else if (item.id == OverlayControlId::FormMenuFreeform) label = L"Freeform";

        const float textX = ir.left + 38.0f * s;
        const float textTop = ir.top;
        if (primaryBrush) {
            dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(textX, textTop)));
            IDWriteTextFormat* fmt = isActive ? textSemibold_.Get() : textRegular_.Get();
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            dc->DrawText(
                label.c_str(),
                static_cast<UINT32>(label.size()),
                fmt,
                D2D1::RectF(textX, textTop, textX + (ir.right - textX - 8.0f * s) / s, textTop + (ir.bottom - ir.top) / s),
                primaryBrush.Get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP);
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
    }

    dc->PopAxisAlignedClip();
    if (pushedFadeLayer) {
        dc->PopLayer();
    }
}

void OverlayRenderer::drawMarkupBar(MonitorTarget& mt, const OverlayViewState& state) {
    const MonitorCapture& mon = *mt.capture;
    const float p = std::clamp(state.markupBarProgress, 0.0f, 1.0f);
    if (p <= 0.005f || state.activeMonitor != mon.hmon) {
        return;
    }

    ID2D1RenderTarget* dc = mt.dc.Get();
    const float s = mt.dpiScale;
    const MarkupBarLayout layout = ComputeMarkupBarLayout(mon);
    const D2D1_RECT_F barLocal = ToLocalRectF(layout.barRect, mon);

    const float fullH = barLocal.bottom - barLocal.top;
    const float revealH = fullH * (0.50f + 0.50f * p);
    const float offsetY = -(1.0f - p) * 10.0f * s;
    const D2D1_RECT_F animBar = D2D1::RectF(
        barLocal.left,
        barLocal.top + offsetY,
        barLocal.right,
        barLocal.top + offsetY + revealH);

    bool pushedAnimLayer = false;
    if (mt.animLayer && p < 0.999f) {
        const float pad = 12.0f * s;
        const D2D1_RECT_F layerBounds = D2D1::RectF(
            animBar.left - pad,
            animBar.top - pad,
            animBar.right + pad,
            animBar.bottom + pad);
        dc->PushLayer(
            D2D1::LayerParameters(layerBounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), p),
            mt.animLayer.Get());
        pushedAnimLayer = true;
    }

    drawFluentPanel(mt, D2D1::RoundedRect(animBar, 8.0f * s, 8.0f * s), theme_.panelSurface, theme_.panelBorder, 1.0f * s, true);
    dc->PushAxisAlignedClip(animBar, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    ComPtr<ID2D1SolidColorBrush> primaryBrush;
    ComPtr<ID2D1SolidColorBrush> secondaryBrush;
    ComPtr<ID2D1SolidColorBrush> dividerBrush;
    ComPtr<ID2D1SolidColorBrush> accentBrush;
    ComPtr<ID2D1SolidColorBrush> mutedBrush;
    dc->CreateSolidColorBrush(theme_.textPrimary, &primaryBrush);
    dc->CreateSolidColorBrush(theme_.textSecondary, &secondaryBrush);
    dc->CreateSolidColorBrush(theme_.divider, &dividerBrush);
    dc->CreateSolidColorBrush(theme_.accent, &accentBrush);
    dc->CreateSolidColorBrush(D2D1::ColorF(theme_.textSecondary.r, theme_.textSecondary.g, theme_.textSecondary.b, 0.35f), &mutedBrush);

    for (const auto& btn : layout.buttons) {
        D2D1_RECT_F br = ToLocalRectF(btn.rect, mon);
        br.top += offsetY;
        br.bottom += offsetY;
        const bool hovered = (state.hoveredControl == btn.id);
        const bool pressed = (state.pressedControl == btn.id);

        int swatchIdx = 0;
        if (IsColorSwatchId(btn.id, swatchIdx)) {
            const float cx = (br.left + br.right) * 0.5f;
            const float cy = (br.top + br.bottom) * 0.5f;
            const float r = 7.0f * s;
            ComPtr<ID2D1SolidColorBrush> swatchBrush;
            dc->CreateSolidColorBrush(kMarkupPalette[static_cast<size_t>(swatchIdx)], &swatchBrush);
            if (swatchBrush) {
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), swatchBrush.Get());
            }
            if (swatchIdx == state.selectedColorIndex && primaryBrush) {
                dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r + 2.2f * s, r + 2.2f * s), primaryBrush.Get(), 1.6f * s);
            }
            if (btn.id == OverlayControlId::MarkupColor5 && dividerBrush) {
                const float dx = br.right + 4.5f * s;
                dc->DrawLine(D2D1::Point2F(dx, br.top + 2.0f * s), D2D1::Point2F(dx, br.bottom - 2.0f * s), dividerBrush.Get(), 1.0f * s);
            }
            continue;
        }

        const bool isActive = IsMarkupToolMatch(btn.id, state.markupTool);
        const bool disabled =
            (btn.id == OverlayControlId::MarkupUndo && !state.canUndo) ||
            (btn.id == OverlayControlId::MarkupRedo && !state.canRedo);

        D2D1_COLOR_F bg = D2D1::ColorF(0, 0, 0, 0);
        if (!disabled) {
            if (pressed) bg = theme_.buttonPressed;
            else if (isActive) bg = hovered ? theme_.buttonHover : theme_.buttonActiveBg;
            else if (hovered) bg = theme_.buttonHover;
        }
        if (bg.a > 0.0f) {
            ComPtr<ID2D1SolidColorBrush> btnFill;
            dc->CreateSolidColorBrush(bg, &btnFill);
            if (btnFill) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(br, 5.0f * s, 5.0f * s), btnFill.Get());
            }
        }
        if (isActive && accentBrush) {
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF((br.left + br.right) * 0.5f - 6.0f * s, br.bottom - 3.2f * s, (br.left + br.right) * 0.5f + 6.0f * s, br.bottom - 1.0f * s),
                    1.0f * s, 1.0f * s),
                accentBrush.Get());
        }

        if (btn.id == OverlayControlId::MarkupBlur && dividerBrush) {
            const float dx = br.right + 4.5f * s;
            dc->DrawLine(D2D1::Point2F(dx, br.top + 4.0f * s), D2D1::Point2F(dx, br.bottom - 4.0f * s), dividerBrush.Get(), 1.0f * s);
        }

        ID2D1Brush* fg = disabled ? mutedBrush.Get() : (isActive || hovered ? primaryBrush.Get() : secondaryBrush.Get());
        const bool usesFontIcon = hasFluentIconFont_ &&
            (btn.id == OverlayControlId::MarkupPen || btn.id == OverlayControlId::MarkupHighlighter ||
             btn.id == OverlayControlId::MarkupUndo || btn.id == OverlayControlId::MarkupRedo);
        if (usesFontIcon) {
            drawModeGlyph(dc, btn.id, br, fg, s);
        } else {
            const float iconSize = 13.0f * s;
            const float cx = (br.left + br.right) * 0.5f;
            const float cy = (br.top + br.bottom) * 0.5f;
            drawModeGlyph(dc, btn.id, D2D1::RectF(cx - iconSize * 0.5f, cy - iconSize * 0.5f, cx + iconSize * 0.5f, cy + iconSize * 0.5f), fg, s);
        }
    }

    dc->PopAxisAlignedClip();
    if (pushedAnimLayer) {
        dc->PopLayer();
    }

    if (p >= 0.95f && state.markupActive) {
        drawControlTooltip(mt, layout.barRect, layout.buttons, state.hoveredControl);
    }
}

void OverlayRenderer::drawActionBar(MonitorTarget& mt, const OverlayViewState& state) {
    if (!state.hasSelection || state.isDragging) {
        return;
    }

    const MonitorCapture& mon = *mt.capture;
    const Rect fullSel = state.activeRect.normalized();
    const Rect overlap = fullSel.intersect(mon.bounds);
    if (overlap.empty()) {
        return;
    }

    Point anchorPt{ fullSel.right - 1, fullSel.bottom - 1 };
    if (!mon.bounds.contains(anchorPt) && state.activeMonitor != mon.hmon) {
        return;
    }

    ID2D1RenderTarget* dc = mt.dc.Get();
    const float s = mt.dpiScale;
    const ActionBarLayout layout = ComputeActionBarLayout(fullSel, mon, state.recordMode);
    const D2D1_RECT_F barLocal = ToLocalRectF(layout.barRect, mon);

    drawFluentPanel(mt, D2D1::RoundedRect(barLocal, 8.0f * s, 8.0f * s), theme_.panelSurface, theme_.panelBorder, 1.0f * s, true);

    ComPtr<ID2D1SolidColorBrush> textBrush;
    ComPtr<ID2D1SolidColorBrush> accentTextBrush;
    ComPtr<ID2D1SolidColorBrush> closeFgBrush;
    ComPtr<ID2D1SolidColorBrush> accentBorderBrush;
    dc->CreateSolidColorBrush(theme_.textPrimary, &textBrush);
    dc->CreateSolidColorBrush(theme_.accentText, &accentTextBrush);
    dc->CreateSolidColorBrush(theme_.closeHoverFg, &closeFgBrush);
    dc->CreateSolidColorBrush(theme_.accent, &accentBorderBrush);

    for (const auto& btn : layout.buttons) {
        const D2D1_RECT_F br = ToLocalRectF(btn.rect, mon);
        const bool hovered = (state.hoveredControl == btn.id);
        const bool pressed = (state.pressedControl == btn.id);

        D2D1_COLOR_F bg = theme_.buttonIdle;
        if (btn.id == OverlayControlId::ActionCopy) {
            bg = pressed ? theme_.accentPressed : (hovered ? theme_.accentHover : theme_.accent);
        } else if (btn.id == OverlayControlId::ActionRecord) {
            bg = hovered ? D2D1::ColorF(0xDC / 255.0f, 0x3A / 255.0f, 0x2B / 255.0f, 1.0f)
                         : D2D1::ColorF(0xC4 / 255.0f, 0x2B / 255.0f, 0x1C / 255.0f, 1.0f);
        } else if (btn.id == OverlayControlId::ActionDiscard) {
            bg = (pressed || hovered) ? theme_.closeHoverBg : theme_.buttonIdle;
        } else if (btn.id == OverlayControlId::ActionMarkup && state.markupActive) {
            bg = hovered ? theme_.buttonHover : theme_.buttonActiveBg;
        } else {
            bg = pressed ? theme_.buttonPressed : (hovered ? theme_.buttonHover : theme_.buttonIdle);
        }

        ComPtr<ID2D1SolidColorBrush> btnBrush;
        dc->CreateSolidColorBrush(bg, &btnBrush);
        if (btnBrush) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(br, 5.0f * s, 5.0f * s), btnBrush.Get());
        }
        if (btn.id == OverlayControlId::ActionMarkup && state.markupActive && accentBorderBrush) {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(br, 5.0f * s, 5.0f * s), accentBorderBrush.Get(), 1.2f * s);
        }

        if (btn.id == OverlayControlId::ActionDiscard) {
            const float cx = (br.left + br.right) * 0.5f;
            const float cy = (br.top + br.bottom) * 0.5f;
            const float half = 4.5f * s;
            ID2D1Brush* fg = (hovered || pressed) ? closeFgBrush.Get() : textBrush.Get();
            drawModeGlyph(dc, btn.id, D2D1::RectF(cx - half, cy - half, cx + half, cy + half), fg, s);
            continue;
        }

        std::wstring label;
        if (btn.id == OverlayControlId::ActionCopy) label = L"Copy";
        else if (btn.id == OverlayControlId::ActionSave) label = L"Save";
        else if (btn.id == OverlayControlId::ActionCopyAndSave) label = L"Copy & Save";
        else if (btn.id == OverlayControlId::ActionMarkup) label = L"Markup";
        else if (btn.id == OverlayControlId::ActionOcr) label = L"Text Extract";
        else if (btn.id == OverlayControlId::ActionRecord) label = L"Record";

        ID2D1Brush* fg = (btn.id == OverlayControlId::ActionCopy)
            ? accentTextBrush.Get()
            : ((btn.id == OverlayControlId::ActionRecord) ? closeFgBrush.Get() : textBrush.Get());
        dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(br.left, br.top)));
        const D2D1_RECT_F scaledRect = D2D1::RectF(
            br.left,
            br.top,
            br.left + (br.right - br.left) / s,
            br.top + (br.bottom - br.top) / s);
        DrawTextCentered(
            dc,
            (btn.id == OverlayControlId::ActionCopy || btn.id == OverlayControlId::ActionRecord) ? textSemibold_.Get() : textRegular_.Get(),
            label,
            scaledRect,
            fg);
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }
}

void OverlayRenderer::drawMagnifierLoupe(MonitorTarget& mt, const OverlayViewState& state) {
    const float p = std::clamp(state.loupeProgress, 0.0f, 1.0f);
    if (p <= 0.005f || !snapshot_) {
        return;
    }

    const MonitorCapture& mon = *mt.capture;
    if (state.activeMonitor != mon.hmon) {
        return;
    }

    ID2D1RenderTarget* dc = mt.dc.Get();
    const float s = mt.dpiScale;
    constexpr int kGridN = 11;
    constexpr int kHalf = kGridN / 2;

    const float cellSz = 10.0f * s;
    const float gridSz = cellSz * kGridN;
    const float pad = 8.0f * s;
    const float infoH = state.isColorPickerMode ? 52.0f * s : 26.0f * s;
    const float boxW = (std::max)(gridSz + pad * 2.0f, 168.0f * s);
    const float boxH = pad + gridSz + 8.0f * s + infoH + pad;

    const RectF targetGlobal = ComputeLoupeBoxRect(state.cursorPos, mon, state.isColorPickerMode);
    const float baseGlobalX = state.hasLoupeDisplayPos ? state.loupeDisplayPos.x : targetGlobal.left;
    const float baseGlobalY = state.hasLoupeDisplayPos ? state.loupeDisplayPos.y : targetGlobal.top;
    const float offsetY = (1.0f - p) * 6.0f * s;

    const float monW = static_cast<float>(mon.bounds.width());
    const float monH = static_cast<float>(mon.bounds.height());
    const float bx = std::clamp(baseGlobalX - static_cast<float>(mon.bounds.left), 10.0f * s, (std::max)(10.0f * s, monW - boxW - 10.0f * s));
    const float by = std::clamp(baseGlobalY - static_cast<float>(mon.bounds.top), 10.0f * s, (std::max)(10.0f * s, monH - boxH - 10.0f * s)) + offsetY;

    bool pushedAnimLayer = false;
    if (mt.animLayer && p < 0.999f) {
        const float layerPad = 12.0f * s;
        const D2D1_RECT_F layerBounds = D2D1::RectF(
            bx - layerPad,
            by - layerPad,
            bx + boxW + layerPad,
            by + boxH + layerPad);
        dc->PushLayer(
            D2D1::LayerParameters(layerBounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), p),
            mt.animLayer.Get());
        pushedAnimLayer = true;
    }

    drawFluentPanel(mt, D2D1::RoundedRect(D2D1::RectF(bx, by, bx + boxW, by + boxH), 8.0f * s, 8.0f * s), theme_.panelSurface, theme_.panelBorder, 1.0f * s, true);

    const float gx = bx + (boxW - gridSz) * 0.5f;
    const float gy = by + pad;
    const int step = (std::max)(1, state.loupeZoom <= 2 ? 2 : 1);

    ComPtr<ID2D1SolidColorBrush> pxBrush;
    ComPtr<ID2D1SolidColorBrush> gridLineBrush;
    ComPtr<ID2D1SolidColorBrush> centerOuterBrush;
    ComPtr<ID2D1SolidColorBrush> centerInnerBrush;
    dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &pxBrush);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.5f, 0.5f, 0.5f, 0.25f), &gridLineBrush);
    dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.9f), &centerOuterBrush);
    dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.95f), &centerInnerBrush);

    if (pxBrush) {
        for (int row = 0; row < kGridN; ++row) {
            for (int col = 0; col < kGridN; ++col) {
                const Point samplePt{
                    state.cursorPos.x + (col - kHalf) * step,
                    state.cursorPos.y + (row - kHalf) * step,
                };
                uint8_t r = 0, g = 0, b = 0;
                snapshot_->samplePixelRgb(samplePt, r, g, b);
                pxBrush->SetColor(D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f));
                const D2D1_RECT_F cr = D2D1::RectF(gx + col * cellSz, gy + row * cellSz, gx + (col + 1) * cellSz, gy + (row + 1) * cellSz);
                dc->FillRectangle(cr, pxBrush.Get());
                if (gridLineBrush) {
                    dc->DrawRectangle(cr, gridLineBrush.Get(), 0.6f * s);
                }
            }
        }
    }

    const D2D1_RECT_F centerCell = D2D1::RectF(gx + kHalf * cellSz, gy + kHalf * cellSz, gx + (kHalf + 1) * cellSz, gy + (kHalf + 1) * cellSz);
    if (centerOuterBrush) dc->DrawRectangle(centerCell, centerOuterBrush.Get(), 2.2f * s);
    if (centerInnerBrush) dc->DrawRectangle(centerCell, centerInnerBrush.Get(), 1.2f * s);

    const float iy = gy + gridSz + 8.0f * s;
    const float swatchSz = 18.0f * s;
    ComPtr<ID2D1SolidColorBrush> swatchBrush;
    ComPtr<ID2D1SolidColorBrush> borderBrush;
    ComPtr<ID2D1SolidColorBrush> primaryBrush;
    ComPtr<ID2D1SolidColorBrush> secondaryBrush;
    dc->CreateSolidColorBrush(
        D2D1::ColorF(state.sampledColor.r / 255.0f, state.sampledColor.g / 255.0f, state.sampledColor.b / 255.0f, 1.0f),
        &swatchBrush);
    dc->CreateSolidColorBrush(theme_.panelBorder, &borderBrush);
    dc->CreateSolidColorBrush(theme_.textPrimary, &primaryBrush);
    dc->CreateSolidColorBrush(theme_.textSecondary, &secondaryBrush);

    if (swatchBrush) {
        const D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(D2D1::RectF(bx + pad, iy, bx + pad + swatchSz, iy + swatchSz), 4.0f * s, 4.0f * s);
        dc->FillRoundedRectangle(sr, swatchBrush.Get());
        if (borderBrush) dc->DrawRoundedRectangle(sr, borderBrush.Get(), 1.0f * s);
    }

    const std::wstring colorText = FormatColor(state.sampledColor, state.colorFormat);
    wchar_t zoomBuf[32]{};
    swprintf_s(zoomBuf, L"%dx", state.loupeZoom);

    const float tx = bx + pad + swatchSz + 8.0f * s;
    const float tw = boxW - pad * 2.0f - swatchSz - 8.0f * s;
    if (primaryBrush && secondaryBrush) {
        dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(tx, iy)));
        DrawTextLeft(dc, textSemibold_.Get(), colorText, D2D1::RectF(tx, iy, tx + tw / s, iy + 20.0f), primaryBrush.Get());
        if (state.isColorPickerMode) {
            wchar_t hintBuf[64]{};
            swprintf_s(hintBuf, L"%ls \u2022 Tab: format \u2022 %dx", ColorFormatLabel(state.colorFormat).c_str(), state.loupeZoom);
            DrawTextLeft(dc, textSmall_.Get(), hintBuf, D2D1::RectF(tx, iy + 20.0f, tx + (tw + swatchSz) / s, iy + 40.0f), secondaryBrush.Get());
        } else {
            wchar_t posBuf[64]{};
            swprintf_s(posBuf, L"(%d, %d) \u2022 %ls", state.cursorPos.x, state.cursorPos.y, zoomBuf);
            DrawTextLeft(dc, textSmall_.Get(), posBuf, D2D1::RectF(tx, iy + 18.0f, tx + tw / s, iy + 36.0f), secondaryBrush.Get());
        }
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }

    if (pushedAnimLayer) {
        dc->PopLayer();
    }
}

void OverlayRenderer::drawIfeoCard(MonitorTarget& mt, const OverlayViewState& state) {
    if (!state.showIfeoCard || state.ifeoCardMonitor != mt.capture->hmon) {
        return;
    }

    ID2D1RenderTarget* dc = mt.dc.Get();
    const MonitorCapture& mon = *mt.capture;
    const float s = mt.dpiScale;
    const IfeoCardLayout layout = ComputeIfeoCardLayout(mon);
    const D2D1_RECT_F cr = ToLocalRectF(layout.cardRect, mon);

    drawFluentPanel(mt, D2D1::RoundedRect(cr, 8.0f * s, 8.0f * s), theme_.panelSurface, theme_.panelBorder, 1.0f * s, true);

    ComPtr<ID2D1SolidColorBrush> primaryBrush;
    ComPtr<ID2D1SolidColorBrush> secondaryBrush;
    ComPtr<ID2D1SolidColorBrush> accentTextBrush;
    dc->CreateSolidColorBrush(theme_.textPrimary, &primaryBrush);
    dc->CreateSolidColorBrush(theme_.textSecondary, &secondaryBrush);
    dc->CreateSolidColorBrush(theme_.accentText, &accentTextBrush);

    const float pad = 14.0f * s;
    const float textX = cr.left + pad;
    const float textY = cr.top + 12.0f * s;
    const float textW = (cr.right - cr.left) - pad * 2.0f - 28.0f * s;

    const wchar_t* cardSubtitle = state.usesProtocolSetup
        ? L"Register for ms-screenclip & pick KerkenezSnap in Default Apps."
        : L"Optional Windows IFEO hook (UAC prompt). Easily reversible anytime.";

    dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(textX, textY)));
    DrawTextLeft(dc, textSemibold_.Get(), L"Use for Win+Shift+S / R / T?", D2D1::RectF(textX, textY, textX + textW / s, textY + 20.0f), primaryBrush.Get());
    DrawTextLeft(dc, textSmall_.Get(), cardSubtitle, D2D1::RectF(textX, textY + 21.0f, textX + (textW + 24.0f * s) / s, textY + 54.0f), secondaryBrush.Get());
    dc->SetTransform(D2D1::Matrix3x2F::Identity());

    for (const auto& btn : layout.buttons) {
        const D2D1_RECT_F br = ToLocalRectF(btn.rect, mon);
        const bool hovered = (state.hoveredControl == btn.id);
        const bool pressed = (state.pressedControl == btn.id);

        if (btn.id == OverlayControlId::IfeoDismissForever) {
            if (hovered || pressed) {
                ComPtr<ID2D1SolidColorBrush> bgBrush;
                dc->CreateSolidColorBrush(pressed ? theme_.buttonPressed : theme_.buttonHover, &bgBrush);
                if (bgBrush) {
                    dc->FillRoundedRectangle(D2D1::RoundedRect(br, 5.0f * s, 5.0f * s), bgBrush.Get());
                }
            }
            const float cx = (br.left + br.right) * 0.5f;
            const float cy = (br.top + br.bottom) * 0.5f;
            const float half = 4.0f * s;
            drawModeGlyph(dc, btn.id, D2D1::RectF(cx - half, cy - half, cx + half, cy + half), secondaryBrush.Get(), s);
            continue;
        }

        D2D1_COLOR_F bg = theme_.buttonIdle;
        if (btn.id == OverlayControlId::IfeoEnable) {
            bg = pressed ? theme_.accentPressed : (hovered ? theme_.accentHover : theme_.accent);
        } else {
            bg = pressed ? theme_.buttonPressed : (hovered ? theme_.buttonHover : theme_.buttonIdle);
        }

        ComPtr<ID2D1SolidColorBrush> btnBrush;
        dc->CreateSolidColorBrush(bg, &btnBrush);
        if (btnBrush) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(br, 5.0f * s, 5.0f * s), btnBrush.Get());
        }

        const std::wstring enableLabel = state.usesProtocolSetup ? L"Set as Default" : L"Enable Hook";
        const std::wstring label = (btn.id == OverlayControlId::IfeoEnable) ? enableLabel : L"Not now";
        ID2D1Brush* fg = (btn.id == OverlayControlId::IfeoEnable) ? accentTextBrush.Get() : primaryBrush.Get();
        dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(br.left, br.top)));
        DrawTextCentered(
            dc,
            btn.id == OverlayControlId::IfeoEnable ? textSemibold_.Get() : textRegular_.Get(),
            label,
            D2D1::RectF(br.left, br.top, br.left + (br.right - br.left) / s, br.top + (br.bottom - br.top) / s),
            fg);
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }
}

void OverlayRenderer::drawToast(MonitorTarget& mt, const OverlayViewState& state) {
    if (state.toastMessage.empty() || state.activeMonitor != mt.capture->hmon) {
        return;
    }

    ID2D1RenderTarget* dc = mt.dc.Get();
    const MonitorCapture& mon = *mt.capture;
    const float s = mt.dpiScale;
    const float w = static_cast<float>(mon.bounds.width());
    const float toastW = (std::min)(w - 32.0f * s, (std::max)(220.0f * s, static_cast<float>(state.toastMessage.size()) * 6.9f * s + 36.0f * s));
    const float toastH = 32.0f * s;
    const float left = (w - toastW) * 0.5f;
    const float top = static_cast<float>(mon.bounds.height()) - toastH - 22.0f * s;

    drawFluentPanel(
        mt,
        D2D1::RoundedRect(D2D1::RectF(left, top, left + toastW, top + toastH), 8.0f * s, 8.0f * s),
        theme_.panelSurface,
        theme_.panelBorder,
        1.0f * s,
        true);

    ComPtr<ID2D1SolidColorBrush> brush;
    dc->CreateSolidColorBrush(theme_.textPrimary, &brush);
    if (brush) {
        dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(left, top)));
        DrawTextCentered(
            dc,
            textRegular_.Get(),
            state.toastMessage,
            D2D1::RectF(left, top, left + toastW / s, top + toastH / s),
            brush.Get());
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }
}

void OverlayRenderer::renderMonitor(size_t monitorIndex, const OverlayViewState& state) {
    if (monitorIndex >= targets_.size() || !targets_[monitorIndex]) return;
    MonitorTarget& mt = *targets_[monitorIndex];
    ID2D1DCRenderTarget* dc = mt.dc.Get();
    if (!dc || !mt.frozenBitmap || !mt.memDc || mt.width <= 0 || mt.height <= 0) return;

    RECT bindRect{ 0, 0, mt.width, mt.height };
    if (FAILED(dc->BindDC(mt.memDc, &bindRect))) {
        return;
    }

    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->DrawBitmap(mt.frozenBitmap.Get());

    if (state.textExtractMode) {
        drawTextExtractorOverlay(mt, state);
        drawToolbar(mt, state);
        drawIfeoCard(mt, state);
        drawToast(mt, state);
    } else {
        drawSelectionOverlay(mt, state);
        drawToolbar(mt, state);
        drawMarkupBar(mt, state);
        drawActionBar(mt, state);
        drawMagnifierLoupe(mt, state);
        drawIfeoCard(mt, state);
        drawToast(mt, state);
    }

    dc->EndDraw();
    mt.hasRendered = true;

    if (mt.hwnd && IsWindow(mt.hwnd)) {
        if (HDC wndDc = GetDC(mt.hwnd)) {
            BitBlt(wndDc, 0, 0, mt.width, mt.height, mt.memDc, 0, 0, SRCCOPY);
            ReleaseDC(mt.hwnd, wndDc);
        }
    }
}

void OverlayRenderer::presentMonitorToDc(size_t monitorIndex, HDC targetDc, const OverlayViewState& state) {
    if (monitorIndex >= targets_.size() || !targets_[monitorIndex] || !targetDc) return;
    MonitorTarget& mt = *targets_[monitorIndex];
    if (!mt.hasRendered) {
        renderMonitor(monitorIndex, state);
    }
    if (mt.memDc && mt.width > 0 && mt.height > 0) {
        BitBlt(targetDc, 0, 0, mt.width, mt.height, mt.memDc, 0, 0, SRCCOPY);
    }
}

void OverlayRenderer::renderAll(const OverlayViewState& state) {
    for (size_t i = 0; i < targets_.size(); ++i) {
        renderMonitor(i, state);
    }
}

} // namespace ksnap
