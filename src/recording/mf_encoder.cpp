#include "recording/mf_encoder.h"

#include <codecapi.h>
#include <cstring>
#include <mfapi.h>
#include <mferror.h>
#include <shlobj.h>

using Microsoft::WRL::ComPtr;

namespace ksnap {

MfSinkEncoder::~MfSinkEncoder() {
    shutdown();
}

void MfSinkEncoder::shutdown() {
    std::lock_guard<std::mutex> lock(writeMutex_);
    sinkWriter_.Reset();
    dxgiManager_.Reset();
    videoStreamIndex_ = DWORD(-1);
    audioStreamIndex_ = DWORD(-1);
    usingHardwareGpu_ = false;
    if (mfStarted_) {
        MFShutdown();
        mfStarted_ = false;
    }
}

bool MfSinkEncoder::tryOpenWriter(const EncoderConfig& cfg, bool useDxgiManager, bool useHevc) {
    sinkWriter_.Reset();
    dxgiManager_.Reset();
    videoStreamIndex_ = DWORD(-1);
    audioStreamIndex_ = DWORD(-1);

    ComPtr<IMFAttributes> attrs;
    if (FAILED(MFCreateAttributes(&attrs, 4)) || !attrs) {
        return false;
    }

    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
    attrs->SetUINT32(MF_LOW_LATENCY, TRUE);

    if (useDxgiManager && cfg.d3dDevice) {
        UINT resetToken = 0;
        if (FAILED(MFCreateDXGIDeviceManager(&resetToken, &dxgiManager_)) || !dxgiManager_) {
            return false;
        }
        if (FAILED(dxgiManager_->ResetDevice(cfg.d3dDevice, resetToken))) {
            dxgiManager_.Reset();
            return false;
        }
        attrs->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, dxgiManager_.Get());
    }

    if (FAILED(MFCreateSinkWriterFromURL(cfg.outputPath.c_str(), nullptr, attrs.Get(), &sinkWriter_)) || !sinkWriter_) {
        return false;
    }

    // Video Output Type (H.264 or HEVC)
    ComPtr<IMFMediaType> videoOut;
    if (FAILED(MFCreateMediaType(&videoOut)) || !videoOut) return false;
    videoOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    videoOut->SetGUID(MF_MT_SUBTYPE, useHevc ? MFVideoFormat_HEVC : MFVideoFormat_H264);
    videoOut->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(cfg.bitrateKbps * 1000));
    videoOut->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (!useHevc) {
        videoOut->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
    }
    MFSetAttributeSize(videoOut.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(cfg.width), static_cast<UINT32>(cfg.height));
    MFSetAttributeRatio(videoOut.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(cfg.fps), 1);
    MFSetAttributeRatio(videoOut.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    if (FAILED(sinkWriter_->AddStream(videoOut.Get(), &videoStreamIndex_))) {
        sinkWriter_.Reset();
        return false;
    }

    // Video Input Type (NV12)
    ComPtr<IMFMediaType> videoIn;
    if (FAILED(MFCreateMediaType(&videoIn)) || !videoIn) return false;
    videoIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    videoIn->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    videoIn->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(videoIn.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(cfg.width), static_cast<UINT32>(cfg.height));
    MFSetAttributeRatio(videoIn.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(cfg.fps), 1);
    MFSetAttributeRatio(videoIn.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    if (FAILED(sinkWriter_->SetInputMediaType(videoStreamIndex_, videoIn.Get(), nullptr))) {
        sinkWriter_.Reset();
        return false;
    }

    // Audio Output + Input (48 kHz Stereo AAC <- PCM 16-bit)
    if (cfg.enableAudio) {
        ComPtr<IMFMediaType> audioOut;
        ComPtr<IMFMediaType> audioIn;
        if (SUCCEEDED(MFCreateMediaType(&audioOut)) && SUCCEEDED(MFCreateMediaType(&audioIn))) {
            audioOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            audioOut->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
            audioOut->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
            audioOut->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
            audioOut->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            audioOut->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000); // 192 kbps

            audioIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            audioIn->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            audioIn->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
            audioIn->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
            audioIn->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            audioIn->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
            audioIn->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 48000 * 4);

            if (SUCCEEDED(sinkWriter_->AddStream(audioOut.Get(), &audioStreamIndex_))) {
                if (FAILED(sinkWriter_->SetInputMediaType(audioStreamIndex_, audioIn.Get(), nullptr))) {
                    audioStreamIndex_ = DWORD(-1);
                }
            }
        }
    }

    if (FAILED(sinkWriter_->BeginWriting())) {
        sinkWriter_.Reset();
        return false;
    }

    usingHardwareGpu_ = useDxgiManager && (dxgiManager_ != nullptr);
    activeCodecName_ = useHevc ? L"HEVC" : L"H.264";
    return true;
}

bool MfSinkEncoder::initialize(const EncoderConfig& config) {
    shutdown();
    if (config.outputPath.empty() || config.width <= 0 || config.height <= 0 ||
        (config.width % 2) != 0 || (config.height % 2) != 0) {
        return false;
    }

    if (const size_t slash = config.outputPath.find_last_of(L"\\/"); slash != std::wstring::npos) {
        const std::wstring parent = config.outputPath.substr(0, slash);
        if (!parent.empty()) {
            SHCreateDirectoryExW(nullptr, parent.c_str(), nullptr);
        }
    }

    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) {
        return false;
    }
    mfStarted_ = true;
    finalized_ = false;
    videoFrames_.store(0, std::memory_order_relaxed);
    audioChunks_.store(0, std::memory_order_relaxed);

    bool ok = false;
    if (config.d3dDevice) {
        if (config.preferHevc) {
            ok = tryOpenWriter(config, true, true);
        }
        if (!ok) {
            ok = tryOpenWriter(config, true, false);
        }
    }
    if (!ok && config.preferHevc) {
        ok = tryOpenWriter(config, false, true);
    }
    if (!ok) {
        ok = tryOpenWriter(config, false, false);
    }

    if (!ok) {
        shutdown();
        return false;
    }
    return true;
}

bool MfSinkEncoder::writeVideoTexture(ID3D11Texture2D* nv12Tex, LONGLONG timestampHns, LONGLONG durationHns) {
    if (!nv12Tex) return false;
    std::lock_guard<std::mutex> lock(writeMutex_);
    if (!sinkWriter_ || finalized_ || videoStreamIndex_ == DWORD(-1)) {
        return false;
    }

    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), nv12Tex, 0, FALSE, &buffer)) || !buffer) {
        return false;
    }

    ComPtr<IMF2DBuffer> buffer2D;
    if (SUCCEEDED(buffer.As(&buffer2D)) && buffer2D) {
        DWORD len = 0;
        if (SUCCEEDED(buffer2D->GetContiguousLength(&len))) {
            buffer->SetCurrentLength(len);
        }
    }

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)) || !sample) {
        return false;
    }
    if (FAILED(sample->AddBuffer(buffer.Get()))) {
        return false;
    }
    sample->SetSampleTime(timestampHns);
    sample->SetSampleDuration(durationHns);

    if (FAILED(sinkWriter_->WriteSample(videoStreamIndex_, sample.Get()))) {
        return false;
    }
    videoFrames_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool MfSinkEncoder::writeVideoNv12Cpu(const uint8_t* nv12, size_t byteSize, LONGLONG timestampHns, LONGLONG durationHns) {
    if (!nv12 || byteSize == 0) return false;
    std::lock_guard<std::mutex> lock(writeMutex_);
    if (!sinkWriter_ || finalized_ || videoStreamIndex_ == DWORD(-1)) {
        return false;
    }

    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(byteSize), &buffer)) || !buffer) {
        return false;
    }
    BYTE* dst = nullptr;
    if (FAILED(buffer->Lock(&dst, nullptr, nullptr)) || !dst) {
        return false;
    }
    std::memcpy(dst, nv12, byteSize);
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(byteSize));

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)) || !sample) {
        return false;
    }
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(timestampHns);
    sample->SetSampleDuration(durationHns);

    if (FAILED(sinkWriter_->WriteSample(videoStreamIndex_, sample.Get()))) {
        return false;
    }
    videoFrames_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool MfSinkEncoder::writeAudioPcm(const int16_t* pcm, size_t stereoFrames, LONGLONG timestampHns, LONGLONG durationHns) {
    if (!pcm || stereoFrames == 0) return false;
    std::lock_guard<std::mutex> lock(writeMutex_);
    if (!sinkWriter_ || finalized_ || audioStreamIndex_ == DWORD(-1)) {
        return false;
    }

    const DWORD byteSize = static_cast<DWORD>(stereoFrames * 2 * sizeof(int16_t));
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(byteSize, &buffer)) || !buffer) {
        return false;
    }
    BYTE* dst = nullptr;
    if (FAILED(buffer->Lock(&dst, nullptr, nullptr)) || !dst) {
        return false;
    }
    std::memcpy(dst, pcm, byteSize);
    buffer->Unlock();
    buffer->SetCurrentLength(byteSize);

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)) || !sample) {
        return false;
    }
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(timestampHns);
    sample->SetSampleDuration(durationHns);

    if (FAILED(sinkWriter_->WriteSample(audioStreamIndex_, sample.Get()))) {
        return false;
    }
    audioChunks_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool MfSinkEncoder::finalizeAndClose() {
    std::lock_guard<std::mutex> lock(writeMutex_);
    if (!sinkWriter_ || finalized_) {
        return finalized_;
    }
    finalized_ = true;
    const HRESULT hr = sinkWriter_->Finalize();
    sinkWriter_.Reset();
    dxgiManager_.Reset();
    return SUCCEEDED(hr);
}

} // namespace ksnap
