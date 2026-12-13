#pragma once

#include <atomic>
#include <cstdint>
#include <d3d11.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mutex>
#include <string>
#include <wrl/client.h>

namespace ksnap {

struct EncoderConfig {
    std::wstring outputPath;
    int width = 0;
    int height = 0;
    int fps = 60;
    int bitrateKbps = 8000;
    bool preferHevc = false;
    bool enableAudio = true;
    ID3D11Device* d3dDevice = nullptr; // Optional; enables hardware GPU D3D11 surface encoding
};

// Media Foundation IMFSinkWriter wrapper for H.264/HEVC NV12 video + 48 kHz stereo AAC audio.
// Attempts hardware MFT + IMFDXGIDeviceManager first, with clean software fallback.
class MfSinkEncoder {
public:
    MfSinkEncoder() = default;
    ~MfSinkEncoder();

    MfSinkEncoder(const MfSinkEncoder&) = delete;
    MfSinkEncoder& operator=(const MfSinkEncoder&) = delete;

    bool initialize(const EncoderConfig& config);
    bool writeVideoTexture(ID3D11Texture2D* nv12Tex, LONGLONG timestampHns, LONGLONG durationHns);
    bool writeVideoNv12Cpu(const uint8_t* nv12, size_t byteSize, LONGLONG timestampHns, LONGLONG durationHns);
    bool writeAudioPcm(const int16_t* pcm, size_t stereoFrames, LONGLONG timestampHns, LONGLONG durationHns);
    bool finalizeAndClose();
    void shutdown();

    [[nodiscard]] bool usedHardwareGpu() const noexcept { return usingHardwareGpu_; }
    [[nodiscard]] bool hasAudioStream() const noexcept { return audioStreamIndex_ != DWORD(-1); }
    [[nodiscard]] std::wstring activeCodecName() const { return activeCodecName_; }
    [[nodiscard]] uint64_t videoFramesWritten() const noexcept { return videoFrames_.load(std::memory_order_relaxed); }
    [[nodiscard]] uint64_t audioChunksWritten() const noexcept { return audioChunks_.load(std::memory_order_relaxed); }

private:
    bool tryOpenWriter(const EncoderConfig& config, bool useDxgiManager, bool useHevc);

    std::mutex writeMutex_;
    bool mfStarted_ = false;
    bool usingHardwareGpu_ = false;
    bool finalized_ = false;
    std::wstring activeCodecName_ = L"H.264";

    DWORD videoStreamIndex_ = DWORD(-1);
    DWORD audioStreamIndex_ = DWORD(-1);

    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgiManager_;
    Microsoft::WRL::ComPtr<IMFSinkWriter> sinkWriter_;

    std::atomic<uint64_t> videoFrames_{ 0 };
    std::atomic<uint64_t> audioChunks_{ 0 };
};

} // namespace ksnap
