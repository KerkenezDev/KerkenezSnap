#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>
#include <windows.h>

namespace ksnap {

// Pure DSP helpers (exposed for unit testing).
// Resamples & downmixes/upmixes interleaved float audio from (srcChannels, srcRate) to stereo 48 kHz.
void ResampleAndDownmixToStereo48k(
    const float* src,
    size_t srcFrames,
    int srcChannels,
    int srcRate,
    std::vector<float>& dstInterleavedStereo);

// Mixes optional system & mic stereo float buffers into 16-bit PCM with smooth clipping.
void MixStreamsToPcm16(
    const float* sysStereo,
    const float* micStereo,
    size_t stereoFrames,
    bool sysEnabled,
    bool micEnabled,
    int16_t* outPcm16);

// Captures WASAPI loopback (system audio) + optional microphone and emits continuous
// 48 kHz stereo 16-bit PCM chunks on a 20 ms cadence (synthesizing silence when idle).
class WasapiAudioMixer {
public:
    static constexpr int kOutputSampleRate = 48000;
    static constexpr int kOutputChannels = 2;
    static constexpr size_t kChunkFrames = 960; // 20 ms @ 48 kHz

    using ChunkCallback = std::function<void(const int16_t* pcm, size_t stereoFrames, LONGLONG timestampHns, LONGLONG durationHns)>;

    WasapiAudioMixer() = default;
    ~WasapiAudioMixer();

    WasapiAudioMixer(const WasapiAudioMixer&) = delete;
    WasapiAudioMixer& operator=(const WasapiAudioMixer&) = delete;

    bool start(bool systemEnabled, bool micEnabled, ChunkCallback callback);
    void stop();

    void setSystemEnabled(bool enabled) noexcept { sysEnabled_.store(enabled, std::memory_order_relaxed); }
    void setMicEnabled(bool enabled) noexcept { micEnabled_.store(enabled, std::memory_order_relaxed); }
    void setPaused(bool paused) noexcept { paused_.store(paused, std::memory_order_relaxed); }

    [[nodiscard]] bool isSystemEnabled() const noexcept { return sysEnabled_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool isMicEnabled() const noexcept { return micEnabled_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool hasMicDevice() const noexcept { return hasMic_.load(std::memory_order_relaxed); }

private:
    void workerLoop();

    ChunkCallback callback_;
    std::atomic<bool> running_{ false };
    std::atomic<bool> sysEnabled_{ true };
    std::atomic<bool> micEnabled_{ false };
    std::atomic<bool> paused_{ false };
    std::atomic<bool> hasMic_{ false };
    std::thread thread_;
};

} // namespace ksnap
