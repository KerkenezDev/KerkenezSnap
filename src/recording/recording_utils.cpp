#include "recording/recording_utils.h"

#include <algorithm>
#include <cstdio>
#include <windows.h>

namespace ksnap {

Rect SnapRectToEvenDimensions(const Rect& selection, const Rect& bounds) noexcept {
    Rect r = selection.normalized();
    if (!bounds.empty()) {
        r = r.intersect(bounds);
    }
    if (r.empty()) {
        return {};
    }

    auto snapAxis = [](int& a, int& b, int minBound, int maxBound, bool hasBounds) {
        int len = b - a;
        if (len < 16) {
            if (!hasBounds || maxBound - minBound >= 16) {
                const int target = 16;
                b = a + target;
                if (hasBounds && b > maxBound) {
                    b = maxBound;
                    a = (std::max)(minBound, b - target);
                }
                len = b - a;
            }
        }
        if (len % 2 != 0) {
            if (!hasBounds || b + 1 <= maxBound) {
                ++b;
            } else if (a - 1 >= minBound) {
                --a;
            } else if (len > 2) {
                --b;
            }
        }
    };

    const bool hasBounds = !bounds.empty();
    snapAxis(r.left, r.right, bounds.left, bounds.right, hasBounds);
    snapAxis(r.top, r.bottom, bounds.top, bounds.bottom, hasBounds);
    return r;
}

std::wstring GenerateVideoPath(const std::wstring& directory) {
    std::wstring baseDir = directory.empty() ? L"." : directory;
    if (baseDir.back() != L'\\') {
        baseDir.push_back(L'\\');
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);

    wchar_t stamp[64]{};
    swprintf_s(
        stamp,
        L"KerkenezSnap_%04u-%02u-%02u_%02u-%02u-%02u",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    std::wstring candidate = baseDir + stamp + L".mp4";
    if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return candidate;
    }

    for (int idx = 1; idx <= 999; ++idx) {
        wchar_t suffix[16]{};
        swprintf_s(suffix, L"_%03d.mp4", idx);
        candidate = baseDir + stamp + suffix;
        if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return candidate;
        }
    }

    return baseDir + stamp + L".mp4";
}

} // namespace ksnap
