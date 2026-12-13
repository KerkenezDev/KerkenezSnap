#pragma once

#include "core/geometry.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <windows.h>

namespace ksnap {

struct RecordingRequest {
    HMONITOR monitor = nullptr;
    Rect monitorBounds;
    Rect cropVirtualRect; // Will be snapped to even width/height inside monitorBounds
    std::wstring outputPath;
    int fps = 60;
    int bitrateKbps = 8000;
    bool preferHevc = false;
    bool systemAudio = true;
    bool microphone = false;
};

struct RecordingOutcome {
    bool success = false;
    std::wstring outputPath;
    std::wstring codecName;
    bool usedHardwareGpu = false;
    int width = 0;
    int height = 0;
    uint64_t videoFrames = 0;
    uint64_t audioChunks = 0;
    double durationSeconds = 0.0;
    std::wstring errorMessage;
};

class ScreenRecorder {
public:
    ScreenRecorder();
    ~ScreenRecorder();

    ScreenRecorder(const ScreenRecorder&) = delete;
    ScreenRecorder& operator=(const ScreenRecorder&) = delete;

    bool start(const RecordingRequest& request);
    RecordingOutcome stop();

    void setPaused(bool paused);
    void setSystemAudioEnabled(bool enabled);
    void setMicrophoneEnabled(bool enabled);

    [[nodiscard]] bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    [[nodiscard]] bool isPaused() const noexcept { return paused_.load(std::memory_order_acquire); }
    [[nodiscard]] bool isSystemAudioEnabled() const noexcept;
    [[nodiscard]] bool isMicrophoneEnabled() const noexcept;
    [[nodiscard]] bool hasMicrophone() const noexcept;
    [[nodiscard]] double elapsedSeconds() const noexcept;
    [[nodiscard]] Rect effectiveCropRect() const noexcept { return cropVirtualRect_; }
    [[nodiscard]] const std::wstring& lastError() const noexcept { return errorMessage_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;

    Rect cropVirtualRect_{};
    std::atomic<bool> running_{ false };
    std::atomic<bool> paused_{ false };
    std::wstring errorMessage_;
};

} // namespace ksnap
