#include "recording/gpu_video_processor.h"

#include <algorithm>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace ksnap {

GpuVideoProcessor::~GpuVideoProcessor() {
    shutdown();
}

void GpuVideoProcessor::shutdown() {
    cpuStagingTex_.Reset();
    for (auto& v : outputViews_) v.Reset();
    for (auto& t : nv12Pool_) t.Reset();
    inputView_.Reset();
    croppedBgra_.Reset();
    vp_.Reset();
    vpEnum_.Reset();
    videoContext_.Reset();
    videoDevice_.Reset();
    device_ = nullptr;
    context_ = nullptr;
    outWidth_ = 0;
    outHeight_ = 0;
    gpuAvailable_ = false;
    poolIndex_ = 0;
}

bool GpuVideoProcessor::initialize(ID3D11Device* device, ID3D11DeviceContext* context, int outWidth, int outHeight) {
    shutdown();
    if (!device || !context || outWidth <= 0 || outHeight <= 0 || (outWidth % 2) != 0 || (outHeight % 2) != 0) {
        return false;
    }

    device_ = device;
    context_ = context;
    outWidth_ = outWidth;
    outHeight_ = outHeight;

    D3D11_TEXTURE2D_DESC cropDesc{};
    cropDesc.Width = static_cast<UINT>(outWidth);
    cropDesc.Height = static_cast<UINT>(outHeight);
    cropDesc.MipLevels = 1;
    cropDesc.ArraySize = 1;
    cropDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    cropDesc.SampleDesc = { 1, 0 };
    cropDesc.Usage = D3D11_USAGE_DEFAULT;
    cropDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(device_->CreateTexture2D(&cropDesc, nullptr, &croppedBgra_)) || !croppedBgra_) {
        return false;
    }

    // Attempt GPU ID3D11VideoDevice BGRA -> NV12 setup.
    if (SUCCEEDED(device_->QueryInterface(IID_PPV_ARGS(&videoDevice_))) &&
        SUCCEEDED(context_->QueryInterface(IID_PPV_ARGS(&videoContext_))) &&
        videoDevice_ && videoContext_) {

        D3D11_VIDEO_PROCESSOR_CONTENT_DESC contentDesc{};
        contentDesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        contentDesc.InputWidth = static_cast<UINT>(outWidth);
        contentDesc.InputHeight = static_cast<UINT>(outHeight);
        contentDesc.OutputWidth = static_cast<UINT>(outWidth);
        contentDesc.OutputHeight = static_cast<UINT>(outHeight);
        contentDesc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

        if (SUCCEEDED(videoDevice_->CreateVideoProcessorEnumerator(&contentDesc, &vpEnum_)) && vpEnum_) {
            UINT supportFlags = 0;
            const bool inOk = SUCCEEDED(vpEnum_->CheckVideoProcessorFormat(DXGI_FORMAT_B8G8R8A8_UNORM, &supportFlags)) &&
                              (supportFlags & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT);
            const bool outOk = SUCCEEDED(vpEnum_->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &supportFlags)) &&
                               (supportFlags & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT);

            if (inOk && outOk && SUCCEEDED(videoDevice_->CreateVideoProcessor(vpEnum_.Get(), 0, &vp_)) && vp_) {
                D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inViewDesc{};
                inViewDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
                inViewDesc.Texture2D.MipSlice = 0;
                inViewDesc.Texture2D.ArraySlice = 0;
                if (SUCCEEDED(videoDevice_->CreateVideoProcessorInputView(croppedBgra_.Get(), vpEnum_.Get(), &inViewDesc, &inputView_)) && inputView_) {
                    D3D11_TEXTURE2D_DESC nv12Desc{};
                    nv12Desc.Width = static_cast<UINT>(outWidth);
                    nv12Desc.Height = static_cast<UINT>(outHeight);
                    nv12Desc.MipLevels = 1;
                    nv12Desc.ArraySize = 1;
                    nv12Desc.Format = DXGI_FORMAT_NV12;
                    nv12Desc.SampleDesc = { 1, 0 };
                    nv12Desc.Usage = D3D11_USAGE_DEFAULT;
                    nv12Desc.BindFlags = D3D11_BIND_RENDER_TARGET;

                    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outViewDesc{};
                    outViewDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
                    outViewDesc.Texture2D.MipSlice = 0;

                    bool poolOk = true;
                    for (size_t i = 0; i < kNv12PoolSize; ++i) {
                        if (FAILED(device_->CreateTexture2D(&nv12Desc, nullptr, &nv12Pool_[i])) || !nv12Pool_[i] ||
                            FAILED(videoDevice_->CreateVideoProcessorOutputView(nv12Pool_[i].Get(), vpEnum_.Get(), &outViewDesc, &outputViews_[i])) || !outputViews_[i]) {
                            poolOk = false;
                            break;
                        }
                    }

                    if (poolOk) {
                        D3D11_VIDEO_PROCESSOR_COLOR_SPACE inCs{};
                        inCs.RGB_Range = 0; // Full 0..255 sRGB
                        videoContext_->VideoProcessorSetStreamColorSpace(vp_.Get(), 0, &inCs);

                        D3D11_VIDEO_PROCESSOR_COLOR_SPACE outCs{};
                        outCs.YCbCr_Matrix = 1; // BT.709
                        outCs.Nominal_Range = 1; // Studio 16..235
                        videoContext_->VideoProcessorSetOutputColorSpace(vp_.Get(), &outCs);

                        gpuAvailable_ = true;
                    }
                }
            }
        }
    }

    // Prepare fallback staging texture only if GPU video processor isn't available.
    if (!gpuAvailable_) {
        D3D11_TEXTURE2D_DESC stDesc = cropDesc;
        stDesc.Usage = D3D11_USAGE_STAGING;
        stDesc.BindFlags = 0;
        stDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device_->CreateTexture2D(&stDesc, nullptr, &cpuStagingTex_)) || !cpuStagingTex_) {
            return false;
        }
    }

    return true;
}

bool GpuVideoProcessor::processFrameGpu(ID3D11Texture2D* srcBgraTex, const Rect& srcCropLocal, ID3D11Texture2D** outNv12Tex) {
    if (!gpuAvailable_ || !srcBgraTex || !outNv12Tex) {
        return false;
    }

    D3D11_TEXTURE2D_DESC srcDesc{};
    srcBgraTex->GetDesc(&srcDesc);

    const UINT left = static_cast<UINT>(std::clamp(srcCropLocal.left, 0, static_cast<int>(srcDesc.Width)));
    const UINT top = static_cast<UINT>(std::clamp(srcCropLocal.top, 0, static_cast<int>(srcDesc.Height)));
    const UINT copyW = (std::min)(static_cast<UINT>(outWidth_), srcDesc.Width - left);
    const UINT copyH = (std::min)(static_cast<UINT>(outHeight_), srcDesc.Height - top);
    if (copyW == 0 || copyH == 0) {
        return false;
    }

    const D3D11_BOX box{ left, top, 0, left + copyW, top + copyH, 1 };
    context_->CopySubresourceRegion(croppedBgra_.Get(), 0, 0, 0, 0, srcBgraTex, 0, &box);

    const size_t idx = poolIndex_;
    poolIndex_ = (poolIndex_ + 1) % kNv12PoolSize;

    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = inputView_.Get();

    const HRESULT hr = videoContext_->VideoProcessorBlt(
        vp_.Get(),
        outputViews_[idx].Get(),
        0,
        1,
        &stream);
    if (FAILED(hr)) {
        return false;
    }

    *outNv12Tex = nv12Pool_[idx].Get();
    (*outNv12Tex)->AddRef();
    return true;
}

bool GpuVideoProcessor::processFrameCpuFallback(ID3D11Texture2D* srcBgraTex, const Rect& srcCropLocal, std::vector<uint8_t>& outNv12) {
    if (!srcBgraTex || !cpuStagingTex_) {
        return false;
    }

    D3D11_TEXTURE2D_DESC srcDesc{};
    srcBgraTex->GetDesc(&srcDesc);

    const UINT left = static_cast<UINT>(std::clamp(srcCropLocal.left, 0, static_cast<int>(srcDesc.Width)));
    const UINT top = static_cast<UINT>(std::clamp(srcCropLocal.top, 0, static_cast<int>(srcDesc.Height)));
    const UINT copyW = (std::min)(static_cast<UINT>(outWidth_), srcDesc.Width - left);
    const UINT copyH = (std::min)(static_cast<UINT>(outHeight_), srcDesc.Height - top);
    if (copyW == 0 || copyH == 0) {
        return false;
    }

    const D3D11_BOX box{ left, top, 0, left + copyW, top + copyH, 1 };
    context_->CopySubresourceRegion(cpuStagingTex_.Get(), 0, 0, 0, 0, srcBgraTex, 0, &box);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context_->Map(cpuStagingTex_.Get(), 0, D3D11_MAP_READ, 0, &mapped)) || !mapped.pData) {
        return false;
    }

    ConvertBgraToNv12Cpu(static_cast<const uint8_t*>(mapped.pData), static_cast<int>(mapped.RowPitch), outWidth_, outHeight_, outNv12);
    context_->Unmap(cpuStagingTex_.Get(), 0);
    return true;
}

void ConvertBgraToNv12Cpu(const uint8_t* bgra, int srcStride, int width, int height, std::vector<uint8_t>& outNv12) {
    if (!bgra || width <= 0 || height <= 0 || (width % 2) != 0 || (height % 2) != 0) {
        outNv12.clear();
        return;
    }

    const size_t ySize = static_cast<size_t>(width) * static_cast<size_t>(height);
    const size_t uvSize = ySize / 2;
    outNv12.resize(ySize + uvSize);

    uint8_t* yPlane = outNv12.data();
    uint8_t* uvPlane = outNv12.data() + ySize;

    // BT.709 studio-range (Y: 16..235, UV: 16..240)
    for (int y = 0; y < height; ++y) {
        const uint8_t* row = bgra + static_cast<size_t>(y) * static_cast<size_t>(srcStride);
        uint8_t* yRow = yPlane + static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int x = 0; x < width; ++x) {
            const int b = row[x * 4 + 0];
            const int g = row[x * 4 + 1];
            const int r = row[x * 4 + 2];
            const int luma = ((47 * r + 157 * g + 16 * b + 128) >> 8) + 16;
            yRow[x] = static_cast<uint8_t>(std::clamp(luma, 16, 235));
        }
    }

    for (int y = 0; y < height; y += 2) {
        const uint8_t* row0 = bgra + static_cast<size_t>(y) * static_cast<size_t>(srcStride);
        const uint8_t* row1 = bgra + static_cast<size_t>(y + 1) * static_cast<size_t>(srcStride);
        uint8_t* uvRow = uvPlane + static_cast<size_t>(y / 2) * static_cast<size_t>(width);

        for (int x = 0; x < width; x += 2) {
            const int b = (row0[x * 4 + 0] + row0[(x + 1) * 4 + 0] + row1[x * 4 + 0] + row1[(x + 1) * 4 + 0] + 2) >> 2;
            const int g = (row0[x * 4 + 1] + row0[(x + 1) * 4 + 1] + row1[x * 4 + 1] + row1[(x + 1) * 4 + 1] + 2) >> 2;
            const int r = (row0[x * 4 + 2] + row0[(x + 1) * 4 + 2] + row1[x * 4 + 2] + row1[(x + 1) * 4 + 2] + 2) >> 2;

            const int u = ((-26 * r - 86 * g + 112 * b + 128) >> 8) + 128;
            const int v = ((112 * r - 102 * g - 10 * b + 128) >> 8) + 128;
            uvRow[x + 0] = static_cast<uint8_t>(std::clamp(u, 16, 240));
            uvRow[x + 1] = static_cast<uint8_t>(std::clamp(v, 16, 240));
        }
    }
}

} // namespace ksnap
