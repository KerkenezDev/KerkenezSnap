#include "ocr/winrt_ocr.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>
#include <wincodec.h>
#include <wrl/client.h>

#pragma warning(push, 3)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#pragma warning(pop)

using Microsoft::WRL::ComPtr;

namespace ksnap {
namespace {

constexpr int kPadPx = 16;

void BuildPaddedPremulBuffer(
    const uint8_t* bgra,
    int width,
    int height,
    bool invertRgb,
    std::vector<uint8_t>& outPremul,
    int& outW,
    int& outH) {

    outW = width + kPadPx * 2;
    outH = height + kPadPx * 2;
    outPremul.resize(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4);

    for (int y = 0; y < outH; ++y) {
        const int sy = std::clamp(y - kPadPx, 0, height - 1);
        const uint8_t* srcRow = bgra + static_cast<size_t>(sy) * static_cast<size_t>(width) * 4;
        uint8_t* dstRow = outPremul.data() + static_cast<size_t>(y) * static_cast<size_t>(outW) * 4;

        for (int x = 0; x < outW; ++x) {
            const int sx = std::clamp(x - kPadPx, 0, width - 1);
            const uint8_t* sp = srcRow + static_cast<size_t>(sx) * 4;
            uint8_t* dp = dstRow + static_cast<size_t>(x) * 4;

            uint8_t b = sp[0];
            uint8_t g = sp[1];
            uint8_t r = sp[2];
            const uint8_t a = sp[3];
            if (invertRgb) {
                b = static_cast<uint8_t>(255u - b);
                g = static_cast<uint8_t>(255u - g);
                r = static_cast<uint8_t>(255u - r);
            }

            if (a == 255) {
                dp[0] = b;
                dp[1] = g;
                dp[2] = r;
                dp[3] = 255;
            } else if (a == 0) {
                dp[0] = dp[1] = dp[2] = dp[3] = 0;
            } else {
                dp[0] = static_cast<uint8_t>((static_cast<uint16_t>(b) * a + 127) / 255);
                dp[1] = static_cast<uint8_t>((static_cast<uint16_t>(g) * a + 127) / 255);
                dp[2] = static_cast<uint8_t>((static_cast<uint16_t>(r) * a + 127) / 255);
                dp[3] = a;
            }
        }
    }
}

bool ScalePremulWithWic(
    const std::vector<uint8_t>& src,
    int srcW,
    int srcH,
    float scale,
    std::vector<uint8_t>& dst,
    int& dstW,
    int& dstH) {

    if (std::fabs(scale - 1.0f) < 0.02f) {
        dst = src;
        dstW = srcW;
        dstH = srcH;
        return true;
    }

    dstW = (std::max)(1, static_cast<int>(std::lround(static_cast<float>(srcW) * scale)));
    dstH = (std::max)(1, static_cast<int>(std::lround(static_cast<float>(srcH) * scale)));

    ComPtr<IWICImagingFactory> wicFactory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory))) || !wicFactory) {
        return false;
    }

    ComPtr<IWICBitmap> srcBmp;
    if (FAILED(wicFactory->CreateBitmapFromMemory(
            static_cast<UINT>(srcW),
            static_cast<UINT>(srcH),
            GUID_WICPixelFormat32bppPBGRA,
            static_cast<UINT>(srcW) * 4u,
            static_cast<UINT>(src.size()),
            const_cast<BYTE*>(src.data()),
            &srcBmp)) || !srcBmp) {
        return false;
    }

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wicFactory->CreateBitmapScaler(&scaler)) || !scaler) {
        return false;
    }
    if (FAILED(scaler->Initialize(
            srcBmp.Get(),
            static_cast<UINT>(dstW),
            static_cast<UINT>(dstH),
            WICBitmapInterpolationModeHighQualityCubic))) {
        return false;
    }

    dst.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4);
    return SUCCEEDED(scaler->CopyPixels(nullptr, static_cast<UINT>(dstW) * 4u, static_cast<UINT>(dst.size()), dst.data()));
}

double ComputeMeanLuminance(const uint8_t* bgra, int width, int height) noexcept {
    const int stepX = (std::max)(1, width / 64);
    const int stepY = (std::max)(1, height / 64);
    double sum = 0.0;
    size_t count = 0;
    for (int y = 0; y < height; y += stepY) {
        const uint8_t* row = bgra + static_cast<size_t>(y) * static_cast<size_t>(width) * 4;
        for (int x = 0; x < width; x += stepX) {
            const uint8_t* px = row + static_cast<size_t>(x) * 4;
            sum += 0.114 * px[0] + 0.587 * px[1] + 0.299 * px[2];
            ++count;
        }
    }
    return count > 0 ? (sum / static_cast<double>(count)) : 128.0;
}

size_t CountNonSpaceChars(const std::vector<OcrLineBox>& lines) noexcept {
    size_t count = 0;
    for (const auto& line : lines) {
        for (wchar_t ch : line.text) {
            if (ch > L' ') ++count;
        }
    }
    return count;
}

OcrOutcome RunSingleOcrPass(
    winrt::Windows::Media::Ocr::OcrEngine const& engine,
    const uint8_t* bgra,
    int width,
    int height,
    Point origin,
    float scale,
    bool invertRgb) {

    OcrOutcome out;
    std::vector<uint8_t> padded;
    int paddedW = 0, paddedH = 0;
    BuildPaddedPremulBuffer(bgra, width, height, invertRgb, padded, paddedW, paddedH);

    std::vector<uint8_t> scaledBuf;
    int ocrW = 0, ocrH = 0;
    if (!ScalePremulWithWic(padded, paddedW, paddedH, scale, scaledBuf, ocrW, ocrH)) {
        scaledBuf = std::move(padded);
        ocrW = paddedW;
        ocrH = paddedH;
        scale = 1.0f;
    }

    using namespace winrt::Windows::Graphics::Imaging;
    using namespace winrt::Windows::Storage::Streams;

    DataWriter writer;
    writer.WriteBytes(winrt::array_view<const uint8_t>(scaledBuf));
    IBuffer buf = writer.DetachBuffer();

    SoftwareBitmap bmp = SoftwareBitmap::CreateCopyFromBuffer(
        buf,
        BitmapPixelFormat::Bgra8,
        ocrW,
        ocrH,
        BitmapAlphaMode::Premultiplied);

    auto result = engine.RecognizeAsync(bmp).get();
    const auto lines = result.Lines();
    out.lines.reserve(lines.Size());

    const float padScaled = static_cast<float>(kPadPx) * scale;
    const Rect clipBounds{ origin.x, origin.y, origin.x + width, origin.y + height };

    for (uint32_t li = 0; li < lines.Size(); ++li) {
        const auto line = lines.GetAt(li);
        OcrLineBox lineBox;
        lineBox.text = line.Text().c_str();

        const auto words = line.Words();
        lineBox.words.reserve(words.Size());

        for (uint32_t wi = 0; wi < words.Size(); ++wi) {
            const auto word = words.GetAt(wi);
            const auto br = word.BoundingRect();

            const int left = origin.x + static_cast<int>(std::floor((br.X - padScaled) / scale));
            const int top = origin.y + static_cast<int>(std::floor((br.Y - padScaled) / scale));
            const int right = origin.x + static_cast<int>(std::ceil((br.X + br.Width - padScaled) / scale));
            const int bottom = origin.y + static_cast<int>(std::ceil((br.Y + br.Height - padScaled) / scale));

            Rect mapped = Rect{ left, top, right, bottom }.intersect(clipBounds);
            if (mapped.empty()) {
                mapped = {
                    std::clamp(left, clipBounds.left, clipBounds.right - 1),
                    std::clamp(top, clipBounds.top, clipBounds.bottom - 1),
                    std::clamp(left + 2, clipBounds.left + 1, clipBounds.right),
                    std::clamp(top + 2, clipBounds.top + 1, clipBounds.bottom),
                };
            }

            OcrWordBox wb;
            wb.text = word.Text().c_str();
            wb.bounds = mapped;
            wb.lineIndex = static_cast<int>(li);
            wb.wordIndex = static_cast<int>(wi);

            lineBox.bounds = lineBox.bounds.unionWith(mapped);
            lineBox.words.push_back(std::move(wb));
        }

        if (!lineBox.text.empty()) {
            out.lines.push_back(std::move(lineBox));
        }
    }

    if (out.lines.empty()) {
        out.status = OcrStatus::NoTextFound;
        out.message = L"No text detected in selected region.";
    } else {
        out.status = OcrStatus::Success;
        out.text = FormatOcrWords(out.lines, nullptr, false);
        out.message = L"Extracted text copied to clipboard.";
    }
    return out;
}

OcrOutcome RunWinrtOcrWorker(const uint8_t* bgra, int width, int height, Point origin) {
    OcrOutcome out;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);

        using namespace winrt::Windows::Media::Ocr;

        OcrEngine engine = OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) {
            auto langs = OcrEngine::AvailableRecognizerLanguages();
            if (langs.Size() > 0) {
                engine = OcrEngine::TryCreateFromLanguage(langs.GetAt(0));
            }
        }

        if (!engine) {
            out.status = OcrStatus::NoLanguagePack;
            out.message = L"No Windows OCR language pack installed. Add a language pack in Settings > Time & language.";
            return out;
        }

        const int maxDim = static_cast<int>(OcrEngine::MaxImageDimension());
        if (width > maxDim || height > maxDim) {
            out.status = OcrStatus::ImageTooLarge;
            out.message = L"Selected region exceeds Windows OCR maximum image size.";
            return out;
        }

        const int maxSrcDim = (std::max)(width + kPadPx * 2, height + kPadPx * 2);
        float targetScale = (width <= 1800 && height <= 1200) ? 2.0f : 1.5f;
        const float maxAllowedScale = static_cast<float>(maxDim) / static_cast<float>((std::max)(1, maxSrcDim));
        targetScale = std::clamp(targetScale, 1.0f, maxAllowedScale);

        out = RunSingleOcrPass(engine, bgra, width, height, origin, targetScale, false);

        // Dark-mode contrast fallback when bright text on dark background returns sparse/no text.
        const double meanLuma = ComputeMeanLuminance(bgra, width, height);
        const size_t firstChars = CountNonSpaceChars(out.lines);
        if (meanLuma < 108.0 && (firstChars < 4 || (width <= 1600 && height <= 900 && firstChars < 10))) {
            OcrOutcome invOut = RunSingleOcrPass(engine, bgra, width, height, origin, targetScale, true);
            if (CountNonSpaceChars(invOut.lines) > firstChars) {
                out = std::move(invOut);
            }
        }
    } catch (const winrt::hresult_error& ex) {
        out.status = OcrStatus::EngineError;
        out.message = std::wstring(L"OCR error: ") + ex.message().c_str();
    } catch (...) {
        out.status = OcrStatus::EngineError;
        out.message = L"Unexpected error running Windows OCR.";
    }
    return out;
}

} // namespace

OcrOutcome ExtractTextFromBgra(const uint8_t* bgra, int width, int height, Point origin) {
    OcrOutcome out;
    if (!bgra || width <= 0 || height <= 0) {
        out.status = OcrStatus::NoTextFound;
        out.message = L"Selected region is empty.";
        return out;
    }

    std::thread worker([&]() {
        out = RunWinrtOcrWorker(bgra, width, height, origin);
    });
    worker.join();
    return out;
}

std::wstring FormatOcrWords(
    const std::vector<OcrLineBox>& lines,
    const std::vector<bool>* wordSelectedMask,
    bool removeLineBreaks) {

    std::wstring result;
    size_t flatIdx = 0;

    for (const auto& line : lines) {
        std::wstring lineStr;
        if (line.words.empty()) {
            // Fallback if caller supplied synthetic lines without word vector.
            if (!wordSelectedMask) {
                lineStr = line.text;
            }
        } else {
            for (const auto& word : line.words) {
                const bool take = (!wordSelectedMask) ||
                    (flatIdx < wordSelectedMask->size() && (*wordSelectedMask)[flatIdx]);
                ++flatIdx;
                if (!take || word.text.empty()) continue;
                if (!lineStr.empty()) lineStr.push_back(L' ');
                lineStr += word.text;
            }
        }

        if (lineStr.empty()) continue;
        if (!result.empty()) {
            result += removeLineBreaks ? L" " : L"\r\n";
        }
        result += lineStr;
    }

    return result;
}

} // namespace ksnap
