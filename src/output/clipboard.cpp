#include "output/clipboard.h"

#include "output/image_export.h"

#include <cstring>
#include <windows.h>

namespace ksnap {
namespace {

HGLOBAL AllocateClipboardGlobal(const void* data, size_t size) {
    if (!data || size == 0) {
        return nullptr;
    }
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hMem) {
        return nullptr;
    }
    void* locked = GlobalLock(hMem);
    if (!locked) {
        GlobalFree(hMem);
        return nullptr;
    }
    std::memcpy(locked, data, size);
    GlobalUnlock(hMem);
    return hMem;
}

} // namespace

bool CopyImageToClipboard(const uint8_t* bgra, int width, int height, const std::vector<uint8_t>& pngBytes) {
    if (!bgra || width <= 0 || height <= 0 || pngBytes.empty()) {
        return false;
    }

    std::vector<uint8_t> dibBytes;
    if (!BuildDibV5(bgra, width, height, dibBytes)) {
        return false;
    }

    const UINT pngFormat = RegisterClipboardFormatW(L"PNG");

    bool opened = false;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (OpenClipboard(nullptr)) {
            opened = true;
            break;
        }
        Sleep(10);
    }
    if (!opened) {
        return false;
    }

    if (!EmptyClipboard()) {
        CloseClipboard();
        return false;
    }

    bool anyOk = false;

    if (pngFormat != 0) {
        if (HGLOBAL hPng = AllocateClipboardGlobal(pngBytes.data(), pngBytes.size())) {
            if (SetClipboardData(pngFormat, hPng) != nullptr) {
                anyOk = true;
            } else {
                GlobalFree(hPng);
            }
        }
    }

    if (HGLOBAL hDib = AllocateClipboardGlobal(dibBytes.data(), dibBytes.size())) {
        if (SetClipboardData(CF_DIBV5, hDib) != nullptr) {
            anyOk = true;
        } else {
            GlobalFree(hDib);
        }
    }

    CloseClipboard();
    return anyOk;
}

bool CopyTextToClipboard(const std::wstring& text) {
    const size_t byteSize = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = AllocateClipboardGlobal(text.c_str(), byteSize);
    if (!hMem) {
        return false;
    }

    bool opened = false;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (OpenClipboard(nullptr)) {
            opened = true;
            break;
        }
        Sleep(10);
    }
    if (!opened) {
        GlobalFree(hMem);
        return false;
    }

    if (!EmptyClipboard()) {
        CloseClipboard();
        GlobalFree(hMem);
        return false;
    }

    const bool ok = (SetClipboardData(CF_UNICODETEXT, hMem) != nullptr);
    if (!ok) {
        GlobalFree(hMem);
    }
    CloseClipboard();
    return ok;
}

} // namespace ksnap
