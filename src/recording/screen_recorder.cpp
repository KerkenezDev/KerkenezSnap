#include "recording/screen_recorder.h"

#include "recording/gpu_video_processor.h"
#include "recording/mf_encoder.h"
#include "recording/recording_utils.h"
#include "recording/wasapi_mixer.h"

#include <algorithm>
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <mutex>
#include <thread>
#include <vector>
#include <wrl/client.h>

#pragma warning(push, 3)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#pragma warning(pop)

using Microsoft::WRL::ComPtr;

namespace ksnap {

struct ScreenRecorder::Impl {
    RecordingRequest request;
    Rect cropLocal;

    ComPtr<ID3D11Device> d3dDevice;
    ComPtr<ID3D11DeviceContext> d3dContext;
    ComPtr<ID3D11Multithread> multithread;

    GpuVideoProcessor videoProc;
    MfSinkEncoder encoder;
    WasapiAudioMixer audioMixer;

    winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice winrtDevice{ nullptr };
    winrt::Windows::Graphics::Capture::GraphicsCaptureItem captureItem{ nullptr };
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool framePool{ nullptr };
    winrt::Windows::Graphics::Capture::GraphicsCaptureSession captureSession{ nullptr };
    winrt::event_token frameArrivedToken{};

    std::mutex frameMutex;
    ComPtr<ID3D11Texture2D> lastNv12Tex;
    std::vector<uint8_t> lastCpuNv12;

    LARGE_INTEGER qpcFreq{};
    LONGLONG startQpc = 0;
    LONGLONG pausedAccumQpc = 0;
    LONGLONG pauseStartQpc = 0;
    LONGLONG lastVideoTsHns = -1;
    LONGLONG lastFrameWallQpc = 0;
    LONGLONG frameDurationHns = 166667;

    std::atomic<bool> stopHeartbeat{ false };
    std::thread heartbeatThread;

    LONGLONG activeElapsedHnsLocked() const noexcept {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        LONGLONG pausedQpc = pausedAccumQpc;
        if (pauseStartQpc != 0) {
            pausedQpc += (now.QuadPart - pauseStartQpc);
        }
        const LONGLONG activeQpc = (std::max<LONGLONG>)(0, now.QuadPart - startQpc - pausedQpc);
        return (activeQpc * 10000000LL) / qpcFreq.QuadPart;
    }

    void processTextureLocked(ID3D11Texture2D* tex) {
        if (!tex) return;
        const LONGLONG nowHns = activeElapsedHnsLocked();
        const LONGLONG tsHns = (std::max)(nowHns, lastVideoTsHns + 1);
        lastVideoTsHns = tsHns;

        LARGE_INTEGER nowQpc{};
        QueryPerformanceCounter(&nowQpc);
        lastFrameWallQpc = nowQpc.QuadPart;

        if (videoProc.isGpuVideoAvailable() && encoder.usedHardwareGpu()) {
            ComPtr<ID3D11Texture2D> nv12Tex;
            if (videoProc.processFrameGpu(tex, cropLocal, &nv12Tex) && nv12Tex) {
                lastNv12Tex = nv12Tex;
                encoder.writeVideoTexture(nv12Tex.Get(), tsHns, frameDurationHns);
                return;
            }
        }

        std::vector<uint8_t> nv12Cpu;
        if (videoProc.processFrameCpuFallback(tex, cropLocal, nv12Cpu)) {
            lastCpuNv12 = std::move(nv12Cpu);
            encoder.writeVideoNv12Cpu(lastCpuNv12.data(), lastCpuNv12.size(), tsHns, frameDurationHns);
        }
    }

    void heartbeatLoop() {
        while (!stopHeartbeat.load(std::memory_order_acquire)) {
            Sleep(50);
            if (stopHeartbeat.load(std::memory_order_acquire)) break;

            std::lock_guard<std::mutex> lock(frameMutex);
            if (pauseStartQpc != 0) continue; // Paused

            LARGE_INTEGER nowQpc{};
            QueryPerformanceCounter(&nowQpc);
            const double msSinceLastFrame = static_cast<double>(nowQpc.QuadPart - lastFrameWallQpc) * 1000.0 / static_cast<double>(qpcFreq.QuadPart);
            if (msSinceLastFrame < 80.0) continue;

            if (lastNv12Tex && encoder.usedHardwareGpu()) {
                const LONGLONG tsHns = (std::max)(activeElapsedHnsLocked(), lastVideoTsHns + 1);
                lastVideoTsHns = tsHns;
                lastFrameWallQpc = nowQpc.QuadPart;
                encoder.writeVideoTexture(lastNv12Tex.Get(), tsHns, frameDurationHns);
            } else if (!lastCpuNv12.empty()) {
                const LONGLONG tsHns = (std::max)(activeElapsedHnsLocked(), lastVideoTsHns + 1);
                lastVideoTsHns = tsHns;
                lastFrameWallQpc = nowQpc.QuadPart;
                encoder.writeVideoNv12Cpu(lastCpuNv12.data(), lastCpuNv12.size(), tsHns, frameDurationHns);
            }
        }
    }
};

ScreenRecorder::ScreenRecorder() : impl_(std::make_unique<Impl>()) {}

ScreenRecorder::~ScreenRecorder() {
    if (running_.load(std::memory_order_acquire)) {
        stop();
    }
}

bool ScreenRecorder::start(const RecordingRequest& request) {
    if (running_.load(std::memory_order_acquire)) {
        return false;
    }
    errorMessage_.clear();

    const Rect snappedVirtual = SnapRectToEvenDimensions(request.cropVirtualRect, request.monitorBounds);
    if (snappedVirtual.empty() || (snappedVirtual.width() % 2) != 0 || (snappedVirtual.height() % 2) != 0) {
        errorMessage_ = L"Invalid recording region dimensions.";
        return false;
    }

    cropVirtualRect_ = snappedVirtual;
    impl_ = std::make_unique<Impl>();
    impl_->request = request;
    impl_->request.cropVirtualRect = snappedVirtual;
    impl_->cropLocal = {
        snappedVirtual.left - request.monitorBounds.left,
        snappedVirtual.top - request.monitorBounds.top,
        snappedVirtual.right - request.monitorBounds.left,
        snappedVirtual.bottom - request.monitorBounds.top,
    };
    impl_->frameDurationHns = 10000000LL / (std::max)(15, request.fps);

    // 1. Create multithreaded D3D11 device with video support.
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        levels,
        static_cast<UINT>(std::size(levels)),
        D3D11_SDK_VERSION,
        &impl_->d3dDevice,
        nullptr,
        &impl_->d3dContext);
    if (FAILED(hr) || !impl_->d3dDevice) {
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels,
            static_cast<UINT>(std::size(levels)),
            D3D11_SDK_VERSION,
            &impl_->d3dDevice,
            nullptr,
            &impl_->d3dContext);
    }
    if (FAILED(hr) || !impl_->d3dDevice || !impl_->d3dContext) {
        errorMessage_ = L"Failed to initialize Direct3D11 device for recording.";
        return false;
    }

    if (SUCCEEDED(impl_->d3dDevice.As(&impl_->multithread)) && impl_->multithread) {
        impl_->multithread->SetMultithreadProtected(TRUE);
    }

    // 2. Initialize GPU crop & BGRA->NV12 processor.
    if (!impl_->videoProc.initialize(impl_->d3dDevice.Get(), impl_->d3dContext.Get(), snappedVirtual.width(), snappedVirtual.height())) {
        errorMessage_ = L"Failed to initialize video processor.";
        return false;
    }

    // 3. Initialize Media Foundation SinkWriter (hardware GPU path with software fallback).
    EncoderConfig encCfg;
    encCfg.outputPath = request.outputPath;
    encCfg.width = snappedVirtual.width();
    encCfg.height = snappedVirtual.height();
    encCfg.fps = (std::max)(15, request.fps);
    encCfg.bitrateKbps = (std::max)(1000, request.bitrateKbps);
    encCfg.preferHevc = request.preferHevc;
    encCfg.enableAudio = true;
    encCfg.d3dDevice = impl_->videoProc.isGpuVideoAvailable() ? impl_->d3dDevice.Get() : nullptr;

    if (!impl_->encoder.initialize(encCfg)) {
        errorMessage_ = L"Failed to initialize Media Foundation MP4 encoder.";
        return false;
    }

    // 4. Create WinRT IDirect3DDevice + GraphicsCaptureItem for target HMONITOR.
    try {
        ComPtr<IDXGIDevice> dxgiDev;
        if (FAILED(impl_->d3dDevice.As(&dxgiDev)) || !dxgiDev) {
            errorMessage_ = L"Failed to query IDXGIDevice.";
            return false;
        }

        winrt::com_ptr<IInspectable> inspectableDev;
        if (FAILED(CreateDirect3D11DeviceFromDXGIDevice(dxgiDev.Get(), inspectableDev.put()))) {
            errorMessage_ = L"CreateDirect3D11DeviceFromDXGIDevice failed.";
            return false;
        }
        impl_->winrtDevice = inspectableDev.as<winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice>();

        auto interop = winrt::get_activation_factory<
            winrt::Windows::Graphics::Capture::GraphicsCaptureItem,
            IGraphicsCaptureItemInterop>();
        if (!interop) {
            errorMessage_ = L"Windows.Graphics.Capture is unavailable on this OS.";
            return false;
        }

        winrt::Windows::Graphics::Capture::GraphicsCaptureItem item{ nullptr };
        if (FAILED(interop->CreateForMonitor(
                request.monitor,
                winrt::guid_of<ABI::Windows::Graphics::Capture::IGraphicsCaptureItem>(),
                winrt::put_abi(item))) || !item) {
            errorMessage_ = L"Failed to create WGC capture item for monitor.";
            return false;
        }
        impl_->captureItem = std::move(item);

        const auto itemSize = impl_->captureItem.Size();
        impl_->framePool = winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool::CreateFreeThreaded(
            impl_->winrtDevice,
            winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
            2,
            itemSize);
        impl_->captureSession = impl_->framePool.CreateCaptureSession(impl_->captureItem);
        try {
            impl_->captureSession.IsCursorCaptureEnabled(true);
        } catch (...) {
        }

        QueryPerformanceFrequency(&impl_->qpcFreq);
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        impl_->startQpc = now.QuadPart;
        impl_->lastFrameWallQpc = now.QuadPart;

        impl_->frameArrivedToken = impl_->framePool.FrameArrived(
            [this](auto const& sender, auto const&) {
                if (!running_.load(std::memory_order_acquire)) return;
                auto frame = sender.TryGetNextFrame();
                if (!frame) return;

                std::lock_guard<std::mutex> lock(impl_->frameMutex);
                if (impl_->pauseStartQpc != 0) {
                    return; // Paused; drop frame cleanly.
                }

                try {
                    auto surface = frame.Surface();
                    auto access = surface.as<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
                    ComPtr<ID3D11Texture2D> tex;
                    if (SUCCEEDED(access->GetInterface(IID_PPV_ARGS(&tex))) && tex) {
                        impl_->processTextureLocked(tex.Get());
                    }
                } catch (...) {
                }
            });

        impl_->captureSession.StartCapture();
    } catch (const winrt::hresult_error& ex) {
        errorMessage_ = std::wstring(L"Windows.Graphics.Capture failed: ") + ex.message().c_str();
        impl_->encoder.shutdown();
        return false;
    } catch (...) {
        errorMessage_ = L"Unexpected error starting Windows.Graphics.Capture.";
        impl_->encoder.shutdown();
        return false;
    }

    // 5. Start WASAPI single-stream audio mixer & static-screen heartbeat.
    impl_->audioMixer.start(
        request.systemAudio,
        request.microphone,
        [this](const int16_t* pcm, size_t stereoFrames, LONGLONG tsHns, LONGLONG durHns) {
            if (!running_.load(std::memory_order_acquire)) return;
            impl_->encoder.writeAudioPcm(pcm, stereoFrames, tsHns, durHns);
        });

    paused_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    impl_->stopHeartbeat.store(false, std::memory_order_release);
    impl_->heartbeatThread = std::thread(&Impl::heartbeatLoop, impl_.get());
    return true;
}

RecordingOutcome ScreenRecorder::stop() {
    RecordingOutcome out;
    out.outputPath = impl_->request.outputPath;
    out.width = impl_->request.cropVirtualRect.width();
    out.height = impl_->request.cropVirtualRect.height();

    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        out.errorMessage = errorMessage_;
        return out;
    }

    impl_->stopHeartbeat.store(true, std::memory_order_release);
    if (impl_->heartbeatThread.joinable()) {
        impl_->heartbeatThread.join();
    }

    try {
        if (impl_->framePool) {
            impl_->framePool.FrameArrived(impl_->frameArrivedToken);
        }
        if (impl_->captureSession) {
            impl_->captureSession.Close();
            impl_->captureSession = nullptr;
        }
        if (impl_->framePool) {
            impl_->framePool.Close();
            impl_->framePool = nullptr;
        }
        impl_->captureItem = nullptr;
        impl_->winrtDevice = nullptr;
    } catch (...) {
    }

    impl_->audioMixer.stop();

    {
        std::lock_guard<std::mutex> lock(impl_->frameMutex);
        impl_->lastNv12Tex.Reset();
        impl_->lastCpuNv12.clear();
    }

    out.durationSeconds = elapsedSeconds();
    out.usedHardwareGpu = impl_->encoder.usedHardwareGpu();
    out.codecName = impl_->encoder.activeCodecName();
    out.videoFrames = impl_->encoder.videoFramesWritten();
    out.audioChunks = impl_->encoder.audioChunksWritten();

    const bool finalized = impl_->encoder.finalizeAndClose();
    impl_->encoder.shutdown();
    impl_->videoProc.shutdown();
    impl_->multithread.Reset();
    impl_->d3dContext.Reset();
    impl_->d3dDevice.Reset();

    out.success = finalized && (out.videoFrames > 0);
    if (!out.success && out.errorMessage.empty()) {
        out.errorMessage = finalized ? L"No video frames were captured." : L"Failed to finalize MP4 file.";
    }
    return out;
}

void ScreenRecorder::setPaused(bool paused) {
    if (!running_.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(impl_->frameMutex);
    const bool currentlyPaused = (impl_->pauseStartQpc != 0);
    if (paused == currentlyPaused) return;

    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if (paused) {
        impl_->pauseStartQpc = now.QuadPart;
    } else {
        impl_->pausedAccumQpc += (now.QuadPart - impl_->pauseStartQpc);
        impl_->pauseStartQpc = 0;
        impl_->lastFrameWallQpc = now.QuadPart;
    }
    paused_.store(paused, std::memory_order_release);
    impl_->audioMixer.setPaused(paused);
}

void ScreenRecorder::setSystemAudioEnabled(bool enabled) {
    impl_->audioMixer.setSystemEnabled(enabled);
}

void ScreenRecorder::setMicrophoneEnabled(bool enabled) {
    impl_->audioMixer.setMicEnabled(enabled);
}

bool ScreenRecorder::isSystemAudioEnabled() const noexcept {
    return impl_->audioMixer.isSystemEnabled();
}

bool ScreenRecorder::isMicrophoneEnabled() const noexcept {
    return impl_->audioMixer.isMicEnabled();
}

bool ScreenRecorder::hasMicrophone() const noexcept {
    return impl_->audioMixer.hasMicDevice();
}

double ScreenRecorder::elapsedSeconds() const noexcept {
    if (!impl_ || impl_->qpcFreq.QuadPart <= 0) return 0.0;
    std::lock_guard<std::mutex> lock(impl_->frameMutex);
    return static_cast<double>(impl_->activeElapsedHnsLocked()) / 10000000.0;
}

} // namespace ksnap
