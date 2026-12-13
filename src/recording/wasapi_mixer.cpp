#include "recording/wasapi_mixer.h"

#include <algorithm>
#include <audioclient.h>
#include <cmath>
#include <cstring>
#include <deque>
#include <mmdeviceapi.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace ksnap {
namespace {

struct CaptureEndpoint {
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    int channels = 2;
    int sampleRate = 48000;
    bool isFloat = true;
    int bitsPerSample = 32;
    bool active = false;

    void release() {
        if (client && active) {
            client->Stop();
        }
        active = false;
        capture.Reset();
        client.Reset();
        device.Reset();
    }
};

bool OpenCaptureEndpoint(EDataFlow flow, bool loopback, CaptureEndpoint& out) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return false;
    }

    if (FAILED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &out.device)) || !out.device) {
        return false;
    }

    if (FAILED(out.device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(out.client.GetAddressOf()))) || !out.client) {
        out.release();
        return false;
    }

    WAVEFORMATEX* pwfx = nullptr;
    if (FAILED(out.client->GetMixFormat(&pwfx)) || !pwfx) {
        out.release();
        return false;
    }

    out.channels = (std::max)(1, static_cast<int>(pwfx->nChannels));
    out.sampleRate = (std::max)(8000, static_cast<int>(pwfx->nSamplesPerSec));
    out.bitsPerSample = static_cast<int>(pwfx->wBitsPerSample);
    out.isFloat = false;

    if (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        out.isFloat = true;
    } else if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(pwfx);
        if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) {
            out.isFloat = true;
        }
    }

    const DWORD flags = loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0u;
    constexpr REFERENCE_TIME kBufferDuration = 1000000; // 100 ms in 100-ns units
    HRESULT hr = out.client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBufferDuration, 0, pwfx, nullptr);
    CoTaskMemFree(pwfx);

    if (FAILED(hr)) {
        out.release();
        return false;
    }

    if (FAILED(out.client->GetService(IID_PPV_ARGS(&out.capture))) || !out.capture) {
        out.release();
        return false;
    }

    if (FAILED(out.client->Start())) {
        out.release();
        return false;
    }

    out.active = true;
    return true;
}

void DrainEndpointToQueue(CaptureEndpoint& ep, std::deque<float>& queue, bool keepSamples) {
    if (!ep.active || !ep.capture) return;

    UINT32 packetLength = 0;
    while (SUCCEEDED(ep.capture->GetNextPacketSize(&packetLength)) && packetLength > 0) {
        BYTE* data = nullptr;
        UINT32 numFrames = 0;
        DWORD flags = 0;
        const HRESULT hr = ep.capture->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
        if (FAILED(hr)) {
            break;
        }

        if (keepSamples && numFrames > 0) {
            if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                const size_t silentFrames = (static_cast<size_t>(numFrames) * static_cast<size_t>(WasapiAudioMixer::kOutputSampleRate) + static_cast<size_t>(ep.sampleRate) - 1) / static_cast<size_t>(ep.sampleRate);
                queue.insert(queue.end(), silentFrames * 2, 0.0f);
            } else {
                std::vector<float> tmpFloat(static_cast<size_t>(numFrames) * static_cast<size_t>(ep.channels), 0.0f);
                if (ep.isFloat && ep.bitsPerSample == 32) {
                    std::memcpy(tmpFloat.data(), data, tmpFloat.size() * sizeof(float));
                } else if (!ep.isFloat && ep.bitsPerSample == 16) {
                    const auto* pcm = reinterpret_cast<const int16_t*>(data);
                    for (size_t i = 0; i < tmpFloat.size(); ++i) {
                        tmpFloat[i] = static_cast<float>(pcm[i]) / 32768.0f;
                    }
                } else if (!ep.isFloat && ep.bitsPerSample == 32) {
                    const auto* pcm32 = reinterpret_cast<const int32_t*>(data);
                    for (size_t i = 0; i < tmpFloat.size(); ++i) {
                        tmpFloat[i] = static_cast<float>(static_cast<double>(pcm32[i]) / 2147483648.0);
                    }
                }

                std::vector<float> resampled;
                ResampleAndDownmixToStereo48k(tmpFloat.data(), numFrames, ep.channels, ep.sampleRate, resampled);
                queue.insert(queue.end(), resampled.begin(), resampled.end());
            }
        }

        ep.capture->ReleaseBuffer(numFrames);
    }

    // Bound queue to ~150 ms (14400 floats) so clock drift never accumulates latency.
    constexpr size_t kMaxQueueFloats = WasapiAudioMixer::kOutputSampleRate * 2 * 150 / 1000;
    if (queue.size() > kMaxQueueFloats) {
        queue.erase(queue.begin(), queue.begin() + static_cast<ptrdiff_t>(queue.size() - kMaxQueueFloats));
    }
}

} // namespace

void ResampleAndDownmixToStereo48k(
    const float* src,
    size_t srcFrames,
    int srcChannels,
    int srcRate,
    std::vector<float>& dstInterleavedStereo) {

    dstInterleavedStereo.clear();
    if (!src || srcFrames == 0 || srcChannels <= 0 || srcRate <= 0) {
        return;
    }

    auto readStereoFrame = [&](size_t frameIdx, float& outL, float& outR) {
        const float* f = src + frameIdx * static_cast<size_t>(srcChannels);
        if (srcChannels == 1) {
            outL = outR = f[0];
        } else if (srcChannels == 2) {
            outL = f[0];
            outR = f[1];
        } else {
            // Standard multi-channel downmix (L/R + center/surround folded smoothly).
            float sumL = f[0];
            float sumR = f[1];
            if (srcChannels >= 3) {
                sumL += 0.707f * f[2];
                sumR += 0.707f * f[2];
            }
            for (int c = 4; c + 1 < srcChannels; c += 2) {
                sumL += 0.5f * f[c];
                sumR += 0.5f * f[c + 1];
            }
            outL = std::clamp(sumL, -1.0f, 1.0f);
            outR = std::clamp(sumR, -1.0f, 1.0f);
        }
    };

    if (srcRate == WasapiAudioMixer::kOutputSampleRate) {
        dstInterleavedStereo.resize(srcFrames * 2);
        for (size_t i = 0; i < srcFrames; ++i) {
            readStereoFrame(i, dstInterleavedStereo[i * 2 + 0], dstInterleavedStereo[i * 2 + 1]);
        }
        return;
    }

    const double ratio = static_cast<double>(WasapiAudioMixer::kOutputSampleRate) / static_cast<double>(srcRate);
    const size_t dstFrames = (std::max<size_t>)(1, static_cast<size_t>(std::llround(static_cast<double>(srcFrames) * ratio)));
    dstInterleavedStereo.resize(dstFrames * 2);

    for (size_t i = 0; i < dstFrames; ++i) {
        const double srcPos = static_cast<double>(i) / ratio;
        const size_t idx0 = (std::min)(srcFrames - 1, static_cast<size_t>(srcPos));
        const size_t idx1 = (std::min)(srcFrames - 1, idx0 + 1);
        const float frac = static_cast<float>(srcPos - static_cast<double>(idx0));

        float l0 = 0.0f, r0 = 0.0f, l1 = 0.0f, r1 = 0.0f;
        readStereoFrame(idx0, l0, r0);
        readStereoFrame(idx1, l1, r1);
        dstInterleavedStereo[i * 2 + 0] = l0 + (l1 - l0) * frac;
        dstInterleavedStereo[i * 2 + 1] = r0 + (r1 - r0) * frac;
    }
}

void MixStreamsToPcm16(
    const float* sysStereo,
    const float* micStereo,
    size_t stereoFrames,
    bool sysEnabled,
    bool micEnabled,
    int16_t* outPcm16) {

    if (!outPcm16 || stereoFrames == 0) return;

    const size_t samples = stereoFrames * 2;
    for (size_t i = 0; i < samples; ++i) {
        float mixed = 0.0f;
        if (sysEnabled && sysStereo) mixed += sysStereo[i];
        if (micEnabled && micStereo) mixed += micStereo[i];
        mixed = std::clamp(mixed, -1.0f, 1.0f);
        const int q = static_cast<int>(std::lround(mixed * 32767.0f));
        outPcm16[i] = static_cast<int16_t>(std::clamp(q, -32768, 32767));
    }
}

WasapiAudioMixer::~WasapiAudioMixer() {
    stop();
}

bool WasapiAudioMixer::start(bool systemEnabled, bool micEnabled, ChunkCallback callback) {
    stop();
    if (!callback) return false;

    sysEnabled_.store(systemEnabled, std::memory_order_relaxed);
    micEnabled_.store(micEnabled, std::memory_order_relaxed);
    paused_.store(false, std::memory_order_relaxed);
    callback_ = std::move(callback);
    running_.store(true, std::memory_order_release);

    thread_ = std::thread(&WasapiAudioMixer::workerLoop, this);
    return true;
}

void WasapiAudioMixer::stop() {
    running_.store(false, std::memory_order_release);
    if (thread_.joinable()) {
        thread_.join();
    }
    callback_ = nullptr;
}

void WasapiAudioMixer::workerLoop() {
    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    CaptureEndpoint sysEp;
    CaptureEndpoint micEp;
    OpenCaptureEndpoint(eRender, true, sysEp);
    const bool micOk = OpenCaptureEndpoint(eCapture, false, micEp);
    hasMic_.store(micOk, std::memory_order_relaxed);

    std::deque<float> sysQueue;
    std::deque<float> micQueue;
    std::vector<float> sysChunk(kChunkFrames * 2, 0.0f);
    std::vector<float> micChunk(kChunkFrames * 2, 0.0f);
    std::vector<int16_t> pcmChunk(kChunkFrames * 2, 0);

    uint64_t framesEmitted = 0;
    constexpr LONGLONG kChunkDurationHns = 200000; // 20 ms = 960 frames @ 48 kHz

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    LARGE_INTEGER nextTick{};
    QueryPerformanceCounter(&nextTick);
    const LONGLONG tickInterval = freq.QuadPart / 50; // 20 ms

    while (running_.load(std::memory_order_acquire)) {
        nextTick.QuadPart += tickInterval;

        const bool paused = paused_.load(std::memory_order_relaxed);
        DrainEndpointToQueue(sysEp, sysQueue, !paused && sysEnabled_.load(std::memory_order_relaxed));
        DrainEndpointToQueue(micEp, micQueue, !paused && micEnabled_.load(std::memory_order_relaxed));

        if (paused) {
            sysQueue.clear();
            micQueue.clear();
        } else {
            const size_t neededFloats = kChunkFrames * 2;

            std::fill(sysChunk.begin(), sysChunk.end(), 0.0f);
            const size_t sysAvail = (std::min)(neededFloats, sysQueue.size());
            if (sysAvail > 0) {
                std::copy_n(sysQueue.begin(), sysAvail, sysChunk.begin());
                sysQueue.erase(sysQueue.begin(), sysQueue.begin() + static_cast<ptrdiff_t>(sysAvail));
            }

            std::fill(micChunk.begin(), micChunk.end(), 0.0f);
            const size_t micAvail = (std::min)(neededFloats, micQueue.size());
            if (micAvail > 0) {
                std::copy_n(micQueue.begin(), micAvail, micChunk.begin());
                micQueue.erase(micQueue.begin(), micQueue.begin() + static_cast<ptrdiff_t>(micAvail));
            }

            MixStreamsToPcm16(
                sysChunk.data(),
                micChunk.data(),
                kChunkFrames,
                sysEnabled_.load(std::memory_order_relaxed),
                micEnabled_.load(std::memory_order_relaxed) && micOk,
                pcmChunk.data());

            const LONGLONG tsHns = static_cast<LONGLONG>((framesEmitted * 10000000ULL) / kOutputSampleRate);
            callback_(pcmChunk.data(), kChunkFrames, tsHns, kChunkDurationHns);
            framesEmitted += kChunkFrames;
        }

        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        const LONGLONG remain = nextTick.QuadPart - now.QuadPart;
        if (remain > 0) {
            const DWORD sleepMs = static_cast<DWORD>((remain * 1000LL) / freq.QuadPart);
            if (sleepMs > 0) {
                Sleep(sleepMs);
            }
        } else if (-remain > tickInterval * 4) {
            nextTick = now;
        }
    }

    sysEp.release();
    micEp.release();

    if (SUCCEEDED(hrCom)) {
        CoUninitialize();
    }
}

} // namespace ksnap
