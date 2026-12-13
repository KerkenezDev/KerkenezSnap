#include "markup/markup_renderer.h"

#include <algorithm>
#include <cmath>
#include <wincodec.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace ksnap {
namespace {

D2D1_POINT_2F ToLocalPoint(PointF globalPt, Point origin) noexcept {
    return D2D1::Point2F(globalPt.x - static_cast<float>(origin.x), globalPt.y - static_cast<float>(origin.y));
}

D2D1_RECT_F ToLocalRect(const RectF& globalRect, Point origin) noexcept {
    const RectF n = globalRect.normalized();
    return D2D1::RectF(
        n.left - static_cast<float>(origin.x),
        n.top - static_cast<float>(origin.y),
        n.right - static_cast<float>(origin.x),
        n.bottom - static_cast<float>(origin.y));
}

void DrawArrow(
    ID2D1RenderTarget* rt,
    ID2D1Factory* factory,
    ID2D1Brush* brush,
    PointF startGlobal,
    PointF endGlobal,
    Point origin,
    float strokeWidth) {

    const D2D1_POINT_2F p1 = ToLocalPoint(startGlobal, origin);
    const D2D1_POINT_2F p2 = ToLocalPoint(endGlobal, origin);
    const float dx = p2.x - p1.x;
    const float dy = p2.y - p1.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 2.0f) return;

    const float ux = dx / len;
    const float uy = dy / len;
    const float headLen = (std::min)(len * 0.45f, (std::max)(12.0f, strokeWidth * 3.8f));
    const float headHalfW = headLen * 0.48f;

    const D2D1_POINT_2F shaftEnd{ p2.x - ux * (headLen * 0.65f), p2.y - uy * (headLen * 0.65f) };
    ComPtr<ID2D1StrokeStyle> roundStyle;
    factory->CreateStrokeStyle(
        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
        nullptr,
        0,
        &roundStyle);
    rt->DrawLine(p1, shaftEnd, brush, strokeWidth, roundStyle.Get());

    const D2D1_POINT_2F baseCenter{ p2.x - ux * headLen, p2.y - uy * headLen };
    const D2D1_POINT_2F leftWing{ baseCenter.x - uy * headHalfW, baseCenter.y + ux * headHalfW };
    const D2D1_POINT_2F rightWing{ baseCenter.x + uy * headHalfW, baseCenter.y - ux * headHalfW };

    ComPtr<ID2D1PathGeometry> tri;
    if (SUCCEEDED(factory->CreatePathGeometry(&tri)) && tri) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(tri->Open(&sink)) && sink) {
            sink->BeginFigure(p2, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(leftWing);
            sink->AddLine(rightWing);
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            rt->FillGeometry(tri.Get(), brush);
        }
    }
}

void DrawPolyline(
    ID2D1RenderTarget* rt,
    ID2D1Factory* factory,
    ID2D1Brush* brush,
    const std::vector<PointF>& pts,
    Point origin,
    float strokeWidth) {

    if (pts.empty()) return;
    if (pts.size() == 1) {
        const D2D1_POINT_2F p = ToLocalPoint(pts[0], origin);
        rt->FillEllipse(D2D1::Ellipse(p, strokeWidth * 0.5f, strokeWidth * 0.5f), brush);
        return;
    }

    ComPtr<ID2D1StrokeStyle> roundStyle;
    factory->CreateStrokeStyle(
        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
        nullptr,
        0,
        &roundStyle);

    ComPtr<ID2D1PathGeometry> path;
    if (SUCCEEDED(factory->CreatePathGeometry(&path)) && path) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(path->Open(&sink)) && sink) {
            sink->BeginFigure(ToLocalPoint(pts[0], origin), D2D1_FIGURE_BEGIN_HOLLOW);
            for (size_t i = 1; i < pts.size(); ++i) {
                sink->AddLine(ToLocalPoint(pts[i], origin));
            }
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            rt->DrawGeometry(path.Get(), brush, strokeWidth, roundStyle.Get());
        }
    }
}

void DrawVectorStroke(
    ID2D1RenderTarget* rt,
    ID2D1Factory* factory,
    IDWriteFactory* dwriteFactory,
    IDWriteTextFormat* baseTextFormat,
    const MarkupStroke& st,
    Point origin,
    bool showTextCaret) {

    D2D1_COLOR_F color = st.color;
    float width = st.strokeWidth;
    if (st.tool == MarkupTool::Highlighter) {
        color.a = 0.38f;
        width = (std::max)(14.0f, st.strokeWidth * 4.2f);
    }

    ComPtr<ID2D1SolidColorBrush> brush;
    rt->CreateSolidColorBrush(color, &brush);
    if (!brush) return;

    if (st.snappedKind != SnappedShapeKind::None) {
        if (st.snappedKind == SnappedShapeKind::Line) {
            ComPtr<ID2D1StrokeStyle> roundStyle;
            factory->CreateStrokeStyle(
                D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                nullptr, 0, &roundStyle);
            rt->DrawLine(ToLocalPoint(st.snapStart, origin), ToLocalPoint(st.snapEnd, origin), brush.Get(), width, roundStyle.Get());
            return;
        }
        if (st.snappedKind == SnappedShapeKind::Arrow) {
            DrawArrow(rt, factory, brush.Get(), st.snapStart, st.snapEnd, origin, width);
            return;
        }
        if (st.snappedKind == SnappedShapeKind::Rectangle) {
            rt->DrawRectangle(ToLocalRect(st.bounds, origin), brush.Get(), width);
            return;
        }
        if (st.snappedKind == SnappedShapeKind::Ellipse) {
            const D2D1_RECT_F r = ToLocalRect(st.bounds, origin);
            const D2D1_ELLIPSE ell = D2D1::Ellipse(
                D2D1::Point2F((r.left + r.right) * 0.5f, (r.top + r.bottom) * 0.5f),
                (r.right - r.left) * 0.5f,
                (r.bottom - r.top) * 0.5f);
            rt->DrawEllipse(ell, brush.Get(), width);
            return;
        }
    }

    switch (st.tool) {
    case MarkupTool::Pen:
    case MarkupTool::Highlighter:
        DrawPolyline(rt, factory, brush.Get(), st.points, origin, width);
        break;
    case MarkupTool::Arrow:
        if (st.points.size() >= 2) {
            DrawArrow(rt, factory, brush.Get(), st.points.front(), st.points.back(), origin, width);
        }
        break;
    case MarkupTool::Rectangle:
        rt->DrawRectangle(ToLocalRect(st.bounds, origin), brush.Get(), width);
        break;
    case MarkupTool::Ellipse: {
        const D2D1_RECT_F r = ToLocalRect(st.bounds, origin);
        const D2D1_ELLIPSE ell = D2D1::Ellipse(
            D2D1::Point2F((r.left + r.right) * 0.5f, (r.top + r.bottom) * 0.5f),
            (r.right - r.left) * 0.5f,
            (r.bottom - r.top) * 0.5f);
        rt->DrawEllipse(ell, brush.Get(), width);
        break;
    }
    case MarkupTool::Text: {
        const float fontSize = (std::max)(14.0f, st.strokeWidth * 4.5f);
        ComPtr<IDWriteTextFormat> fmt;
        if (dwriteFactory) {
            dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontSize, L"", &fmt);
        }
        IDWriteTextFormat* useFmt = fmt ? fmt.Get() : baseTextFormat;
        if (!useFmt) break;

        const D2D1_POINT_2F pos = ToLocalPoint({ st.bounds.left, st.bounds.top }, origin);
        const std::wstring displayText = showTextCaret ? (st.text + L"|") : st.text;
        if (!displayText.empty()) {
            const D2D1_RECT_F layoutRect = D2D1::RectF(pos.x, pos.y, pos.x + 2000.0f, pos.y + 800.0f);
            // Subtle dark shadow behind text for contrast on bright backgrounds.
            ComPtr<ID2D1SolidColorBrush> shadowBrush;
            rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.55f), &shadowBrush);
            if (shadowBrush) {
                rt->DrawText(displayText.c_str(), static_cast<UINT32>(displayText.size()), useFmt,
                    D2D1::RectF(layoutRect.left + 1.0f, layoutRect.top + 1.0f, layoutRect.right + 1.0f, layoutRect.bottom + 1.0f),
                    shadowBrush.Get());
            }
            rt->DrawText(displayText.c_str(), static_cast<UINT32>(displayText.size()), useFmt, layoutRect, brush.Get());
        }
        break;
    }
    default:
        break;
    }
}

void DrawLiveRedaction(
    ID2D1RenderTarget* dc,
    const MonitorCapture& mon,
    ID2D1Bitmap* blurredBitmap,
    const DesktopSnapshot& snapshot,
    const MarkupStroke& st) {

    const Rect globalR{
        static_cast<int>(std::floor((std::min)(st.bounds.left, st.bounds.right))),
        static_cast<int>(std::floor((std::min)(st.bounds.top, st.bounds.bottom))),
        static_cast<int>(std::ceil((std::max)(st.bounds.left, st.bounds.right))),
        static_cast<int>(std::ceil((std::max)(st.bounds.top, st.bounds.bottom))),
    };
    const Rect onMon = globalR.intersect(mon.bounds);
    if (onMon.empty()) return;

    const D2D1_RECT_F localR = D2D1::RectF(
        static_cast<float>(onMon.left - mon.bounds.left),
        static_cast<float>(onMon.top - mon.bounds.top),
        static_cast<float>(onMon.right - mon.bounds.left),
        static_cast<float>(onMon.bottom - mon.bounds.top));

    if (st.tool == MarkupTool::Blur && blurredBitmap) {
        dc->PushAxisAlignedClip(localR, D2D1_ANTIALIAS_MODE_ALIASED);
        dc->DrawBitmap(
            blurredBitmap,
            D2D1::RectF(0.0f, 0.0f, static_cast<float>(mon.bounds.width()), static_cast<float>(mon.bounds.height())),
            1.0f,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        dc->PopAxisAlignedClip();
    } else if (st.tool == MarkupTool::Mosaic) {
        constexpr int kBlock = 12;
        ComPtr<ID2D1SolidColorBrush> cellBrush;
        dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &cellBrush);
        if (!cellBrush) return;
        for (int by = onMon.top; by < onMon.bottom; by += kBlock) {
            const int yEnd = (std::min)(by + kBlock, onMon.bottom);
            for (int bx = onMon.left; bx < onMon.right; bx += kBlock) {
                const int xEnd = (std::min)(bx + kBlock, onMon.right);
                uint8_t r = 0, g = 0, b = 0;
                snapshot.samplePixelRgb({ (bx + xEnd) / 2, (by + yEnd) / 2 }, r, g, b);
                cellBrush->SetColor(D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f));
                dc->FillRectangle(
                    D2D1::RectF(
                        static_cast<float>(bx - mon.bounds.left),
                        static_cast<float>(by - mon.bounds.top),
                        static_cast<float>(xEnd - mon.bounds.left),
                        static_cast<float>(yEnd - mon.bounds.top)),
                    cellBrush.Get());
            }
        }
    }
}

void ApplyMultiplyPixel(uint8_t* px, uint8_t sr, uint8_t sg, uint8_t sb, float alpha) noexcept {
    const float invA = 1.0f - alpha;
    const float mr = (static_cast<float>(px[2]) * static_cast<float>(sr)) / 255.0f;
    const float mg = (static_cast<float>(px[1]) * static_cast<float>(sg)) / 255.0f;
    const float mb = (static_cast<float>(px[0]) * static_cast<float>(sb)) / 255.0f;
    px[2] = static_cast<uint8_t>(std::clamp(std::lround(px[2] * invA + mr * alpha), 0L, 255L));
    px[1] = static_cast<uint8_t>(std::clamp(std::lround(px[1] * invA + mg * alpha), 0L, 255L));
    px[0] = static_cast<uint8_t>(std::clamp(std::lround(px[0] * invA + mb * alpha), 0L, 255L));
}

void ApplyMultiplyHighlighterToBgra(
    uint8_t* bgra,
    int width,
    int height,
    Point origin,
    const MarkupStroke& st) {

    const float radius = (std::max)(7.0f, st.strokeWidth * 2.1f);
    const uint8_t sr = static_cast<uint8_t>(std::clamp(std::lround(st.color.r * 255.0f), 0L, 255L));
    const uint8_t sg = static_cast<uint8_t>(std::clamp(std::lround(st.color.g * 255.0f), 0L, 255L));
    const uint8_t sb = static_cast<uint8_t>(std::clamp(std::lround(st.color.b * 255.0f), 0L, 255L));
    constexpr float kAlpha = 0.42f;

    std::vector<uint8_t> mask(static_cast<size_t>(width) * static_cast<size_t>(height), 0);

    auto markCapsule = [&](PointF aGlobal, PointF bGlobal) {
        const float ax = aGlobal.x - static_cast<float>(origin.x);
        const float ay = aGlobal.y - static_cast<float>(origin.y);
        const float bx = bGlobal.x - static_cast<float>(origin.x);
        const float by = bGlobal.y - static_cast<float>(origin.y);

        const int x0 = (std::max)(0, static_cast<int>(std::floor((std::min)(ax, bx) - radius)));
        const int y0 = (std::max)(0, static_cast<int>(std::floor((std::min)(ay, by) - radius)));
        const int x1 = (std::min)(width - 1, static_cast<int>(std::ceil((std::max)(ax, bx) + radius)));
        const int y1 = (std::min)(height - 1, static_cast<int>(std::ceil((std::max)(ay, by) + radius)));

        const float vx = bx - ax;
        const float vy = by - ay;
        const float lenSq = vx * vx + vy * vy;
        const float rSq = radius * radius;

        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const float px = static_cast<float>(x) + 0.5f;
                const float py = static_cast<float>(y) + 0.5f;
                float t = 0.0f;
                if (lenSq > 1e-6f) {
                    t = std::clamp(((px - ax) * vx + (py - ay) * vy) / lenSq, 0.0f, 1.0f);
                }
                const float dx = px - (ax + t * vx);
                const float dy = py - (ay + t * vy);
                if (dx * dx + dy * dy <= rSq) {
                    mask[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] = 1;
                }
            }
        }
    };

    if (st.snappedKind == SnappedShapeKind::Line) {
        markCapsule(st.snapStart, st.snapEnd);
    } else if (st.snappedKind == SnappedShapeKind::Rectangle) {
        const RectF r = st.bounds.normalized();
        markCapsule({ r.left, r.top }, { r.right, r.top });
        markCapsule({ r.right, r.top }, { r.right, r.bottom });
        markCapsule({ r.right, r.bottom }, { r.left, r.bottom });
        markCapsule({ r.left, r.bottom }, { r.left, r.top });
    } else if (st.points.size() == 1) {
        markCapsule(st.points[0], st.points[0]);
    } else {
        for (size_t i = 1; i < st.points.size(); ++i) {
            markCapsule(st.points[i - 1], st.points[i]);
        }
    }

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (mask[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)]) {
                uint8_t* px = bgra + (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
                ApplyMultiplyPixel(px, sr, sg, sb, kAlpha);
            }
        }
    }
}

} // namespace

void RenderMarkupLive(
    ID2D1RenderTarget* dc,
    ID2D1Factory* d2dFactory,
    IDWriteTextFormat* textFormat,
    const MonitorCapture& mon,
    ID2D1Bitmap* blurredBitmap,
    const DesktopSnapshot& snapshot,
    const std::vector<MarkupStroke>& strokes,
    const MarkupStroke* activeStroke,
    bool showTextCaret,
    const Rect& clipRect) {

    if (!dc || !d2dFactory) return;
    const Rect monClip = clipRect.normalized().intersect(mon.bounds);
    if (monClip.empty()) return;

    const D2D1_RECT_F localClip = D2D1::RectF(
        static_cast<float>(monClip.left - mon.bounds.left),
        static_cast<float>(monClip.top - mon.bounds.top),
        static_cast<float>(monClip.right - mon.bounds.left),
        static_cast<float>(monClip.bottom - mon.bounds.top));

    ComPtr<IDWriteFactory> dwFactory;
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwFactory);

    dc->PushAxisAlignedClip(localClip, D2D1_ANTIALIAS_MODE_ALIASED);

    const Point origin{ mon.bounds.left, mon.bounds.top };
    for (const auto& st : strokes) {
        if (st.tool == MarkupTool::Mosaic || st.tool == MarkupTool::Blur) {
            DrawLiveRedaction(dc, mon, blurredBitmap, snapshot, st);
        } else {
            DrawVectorStroke(dc, d2dFactory, dwFactory.Get(), textFormat, st, origin, false);
        }
    }

    if (activeStroke) {
        if (activeStroke->tool == MarkupTool::Mosaic || activeStroke->tool == MarkupTool::Blur) {
            DrawLiveRedaction(dc, mon, blurredBitmap, snapshot, *activeStroke);
        } else {
            DrawVectorStroke(dc, d2dFactory, dwFactory.Get(), textFormat, *activeStroke, origin, showTextCaret);
        }
    }

    dc->PopAxisAlignedClip();
}

bool FlattenMarkupOntoBgra(
    std::vector<uint8_t>& bgra,
    int width,
    int height,
    Point cropOrigin,
    const std::vector<MarkupStroke>& strokes) {

    if (strokes.empty()) {
        return true;
    }
    if (width <= 0 || height <= 0 || bgra.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 4) {
        return false;
    }

    // 1. Destructive redactions + multiply-blended highlighters in crop-local pixels.
    std::vector<const MarkupStroke*> vectorStrokes;
    for (const auto& st : strokes) {
        if (st.tool == MarkupTool::Mosaic || st.tool == MarkupTool::Blur) {
            const RectF n = st.bounds.normalized();
            const Rect localR{
                static_cast<int>(std::floor(n.left)) - cropOrigin.x,
                static_cast<int>(std::floor(n.top)) - cropOrigin.y,
                static_cast<int>(std::ceil(n.right)) - cropOrigin.x,
                static_cast<int>(std::ceil(n.bottom)) - cropOrigin.y,
            };
            if (st.tool == MarkupTool::Mosaic) {
                ApplyMosaicToBgra(bgra.data(), width, height, localR, 12);
            } else {
                ApplyBoxBlurToBgra(bgra.data(), width, height, localR, 8);
            }
        } else if (st.tool == MarkupTool::Highlighter && st.snappedKind != SnappedShapeKind::Ellipse) {
            ApplyMultiplyHighlighterToBgra(bgra.data(), width, height, cropOrigin, st);
        } else {
            vectorStrokes.push_back(&st);
        }
    }

    if (vectorStrokes.empty()) {
        return true;
    }

    // 2. Flatten remaining vector strokes & DirectWrite text at 1:1 native DPI via WIC + D2D.
    ComPtr<IWICImagingFactory> wicFactory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory))) || !wicFactory) {
        return false;
    }

    const UINT stride = static_cast<UINT>(width) * 4u;
    ComPtr<IWICBitmap> wicMem;
    if (FAILED(wicFactory->CreateBitmapFromMemory(
            static_cast<UINT>(width),
            static_cast<UINT>(height),
            GUID_WICPixelFormat32bppPBGRA,
            stride,
            static_cast<UINT>(bgra.size()),
            bgra.data(),
            &wicMem)) || !wicMem) {
        return false;
    }

    ComPtr<IWICBitmap> wicTarget;
    if (FAILED(wicFactory->CreateBitmapFromSource(wicMem.Get(), WICBitmapCacheOnLoad, &wicTarget)) || !wicTarget) {
        return false;
    }

    ComPtr<ID2D1Factory> d2dFactory;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf())) || !d2dFactory) {
        return false;
    }

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f,
        96.0f);

    ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(d2dFactory->CreateWicBitmapRenderTarget(wicTarget.Get(), &rtProps, &rt)) || !rt) {
        return false;
    }

    ComPtr<IDWriteFactory> dwFactory;
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwFactory);

    rt->BeginDraw();
    for (const MarkupStroke* st : vectorStrokes) {
        DrawVectorStroke(rt.Get(), d2dFactory.Get(), dwFactory.Get(), nullptr, *st, cropOrigin, false);
    }
    if (FAILED(rt->EndDraw())) {
        return false;
    }

    if (FAILED(wicTarget->CopyPixels(nullptr, stride, static_cast<UINT>(bgra.size()), bgra.data()))) {
        return false;
    }
    for (size_t i = 3; i < bgra.size(); i += 4) {
        bgra[i] = 255;
    }
    return true;
}

} // namespace ksnap
