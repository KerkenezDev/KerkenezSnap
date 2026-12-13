#pragma once

#include "core/geometry.h"

#include <array>
#include <cstdint>
#include <d3d11.h>
#include <vector>
#include <wrl/client.h>

namespace ksnap {

// Crops a BGRA8 WGC capture texture and converts BGRA -> NV12 purely on the GPU
// via CopySubresourceRegion + ID3D11VideoContext::VideoProcessorBlt.
class GpuVideoProcessor {
public:
    GpuVideoProcessor() = default;
    ~GpuVideoProcessor();

    GpuVideoProcessor(const GpuVideoProcessor&) = delete;
    GpuVideoProcessor& operator=(const GpuVideoProcessor&) = delete;

    bool initialize(ID3D11Device* device, ID3D11DeviceContext* context, int outWidth, int outHeight);
    void shutdown();

    [[nodiscard]] bool isGpuVideoAvailable() const noexcept { return gpuAvailable_; }
    [[nodiscard]] int width() const noexcept { return outWidth_; }
    [[nodiscard]] int height() const noexcept { return outHeight_; }

    // Crops srcBgraTex at srcCropLocal and converts to a pooled GPU NV12 texture.
    bool processFrameGpu(ID3D11Texture2D* srcBgraTex, const Rect& srcCropLocal, ID3D11Texture2D** outNv12Tex);

    // CPU fallback (copies only cropped rect if ID3D11VideoDevice is unavailable).
    bool processFrameCpuFallback(ID3D11Texture2D* srcBgraTex, const Rect& srcCropLocal, std::vector<uint8_t>& outNv12);

private:
    static constexpr size_t kNv12PoolSize = 4;

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    int outWidth_ = 0;
    int outHeight_ = 0;
    bool gpuAvailable_ = false;

    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice_;
    Microsoft::WRL::ComPtr<ID3D11VideoContext> videoContext_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> vpEnum_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessor> vp_;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> croppedBgra_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> inputView_;

    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, kNv12PoolSize> nv12Pool_;
    std::array<Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView>, kNv12PoolSize> outputViews_;
    size_t poolIndex_ = 0;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> cpuStagingTex_;
};

// Pure BT.709 BGRA8 -> NV12 converter (used for CPU fallback and unit tests).
void ConvertBgraToNv12Cpu(const uint8_t* bgra, int srcStride, int width, int height, std::vector<uint8_t>& outNv12);

} // namespace ksnap
