#include "capture/window_snap.h"

#include <dwmapi.h>

namespace ksnap {
namespace {

struct WindowEnumContext {
    Rect virtualBounds;
    DWORD currentPid = 0;
    std::vector<WindowSnapTarget> targets;
};

bool IsShellClassName(const wchar_t* cls) {
    return wcscmp(cls, L"Progman") == 0 ||
           wcscmp(cls, L"WorkerW") == 0 ||
           wcscmp(cls, L"Shell_TrayWnd") == 0 ||
           wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
           wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0;
}

BOOL CALLBACK EnumSnapWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<WindowEnumContext*>(lParam);

    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        return TRUE;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->currentPid) {
        return TRUE;
    }

    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) && !(exStyle & WS_EX_APPWINDOW)) {
        return TRUE;
    }

    // Skip cloaked UWP/virtual-desktop/background Windows apps.
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return TRUE;
    }

    wchar_t className[128]{};
    GetClassNameW(hwnd, className, static_cast<int>(std::size(className)));
    if (IsShellClassName(className)) {
        return TRUE;
    }

    RECT rc{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
        if (!GetWindowRect(hwnd, &rc)) {
            return TRUE;
        }
    }

    Rect r = Rect::fromWin32(rc);
    if (!ctx->virtualBounds.empty()) {
        r = r.intersect(ctx->virtualBounds);
    }
    if (r.width() < 8 || r.height() < 8) {
        return TRUE;
    }

    wchar_t titleBuf[256]{};
    GetWindowTextW(hwnd, titleBuf, static_cast<int>(std::size(titleBuf)));
    // Skip untitled transparent helper windows unless they have standard app frame.
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if (titleBuf[0] == L'\0' && !(style & WS_CAPTION)) {
        return TRUE;
    }

    WindowSnapTarget target;
    target.hwnd = hwnd;
    target.bounds = r;
    target.title = titleBuf;
    ctx->targets.push_back(std::move(target));
    return TRUE;
}

} // namespace

std::vector<WindowSnapTarget> EnumerateSnapWindows(const Rect& virtualBounds) {
    WindowEnumContext ctx;
    ctx.virtualBounds = virtualBounds;
    ctx.currentPid = GetCurrentProcessId();
    EnumWindows(EnumSnapWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.targets;
}

const WindowSnapTarget* FindWindowAtPoint(const std::vector<WindowSnapTarget>& targets, Point pt) noexcept {
    for (const auto& t : targets) {
        if (t.bounds.contains(pt)) {
            return &t;
        }
    }
    return nullptr;
}

} // namespace ksnap
