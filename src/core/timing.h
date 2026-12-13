#pragma once

#include <windows.h>

namespace ksnap {

class Stopwatch {
public:
    Stopwatch() noexcept {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        freq_ = static_cast<double>(freq.QuadPart);
        QueryPerformanceCounter(&start_);
    }

    void reset() noexcept {
        QueryPerformanceCounter(&start_);
    }

    [[nodiscard]] double elapsedMs() const noexcept {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        return (static_cast<double>(now.QuadPart - start_.QuadPart) * 1000.0) / freq_;
    }

private:
    LARGE_INTEGER start_{};
    double freq_ = 1.0;
};

} // namespace ksnap
