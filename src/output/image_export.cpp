#include "output/image_export.h"

#include <cstdio>
#include <cstring>
#include <shlobj.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <windows.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace ksnap {

bool EncodePngWic(const uint8_t* bgra, int width, int height, std::vector<uint8_t>& outPng) {
    if (!bgra || width <= 0 || height <= 0) {
        return false;
    }

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) {
        return false;
    }

    ComPtr<IStream> stream;
    hr = CreateStreamOnHGlobal(nullptr, TRUE, &stream);
    if (FAILED(hr) || !stream) {
        return false;
    }

    ComPtr<IWICBitmapEncoder> encoder;
    hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (FAILED(hr) || !encoder) {
        return false;
    }

    hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (FAILED(hr)) {
        return false;
    }

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    hr = encoder->CreateNewFrame(&frame, &props);
    if (FAILED(hr) || !frame) {
        return false;
    }

    hr = frame->Initialize(props.Get());
    if (FAILED(hr)) {
        return false;
    }

    hr = frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height));
    if (FAILED(hr)) {
        return false;
    }

    WICPixelFormatGUID pixFmt = GUID_WICPixelFormat32bppBGRA;
    hr = frame->SetPixelFormat(&pixFmt);
    if (FAILED(hr)) {
        return false;
    }

    const UINT stride = static_cast<UINT>(width) * 4u;
    const UINT bufferSize = stride * static_cast<UINT>(height);
    hr = frame->WritePixels(
        static_cast<UINT>(height),
        stride,
        bufferSize,
        const_cast<BYTE*>(bgra));
    if (FAILED(hr)) {
        return false;
    }

    hr = frame->Commit();
    if (FAILED(hr)) {
        return false;
    }

    hr = encoder->Commit();
    if (FAILED(hr)) {
        return false;
    }

    STATSTG stat{};
    hr = stream->Stat(&stat, STATFLAG_NONAME);
    if (FAILED(hr) || stat.cbSize.QuadPart == 0) {
        return false;
    }

    const size_t pngSize = static_cast<size_t>(stat.cbSize.QuadPart);
    outPng.resize(pngSize);

    LARGE_INTEGER zero{};
    hr = stream->Seek(zero, STREAM_SEEK_SET, nullptr);
    if (FAILED(hr)) {
        return false;
    }

    ULONG bytesRead = 0;
    hr = stream->Read(outPng.data(), static_cast<ULONG>(pngSize), &bytesRead);
    if (FAILED(hr) || bytesRead != pngSize) {
        outPng.clear();
        return false;
    }

    return true;
}

bool BuildDibV5(const uint8_t* bgra, int width, int height, std::vector<uint8_t>& outDib) {
    if (!bgra || width <= 0 || height <= 0) {
        return false;
    }

    const size_t rowBytes = static_cast<size_t>(width) * 4u;
    const size_t pixelBytes = rowBytes * static_cast<size_t>(height);
    outDib.resize(sizeof(BITMAPV5HEADER) + pixelBytes);

    BITMAPV5HEADER hdr{};
    hdr.bV5Size = sizeof(BITMAPV5HEADER);
    hdr.bV5Width = width;
    hdr.bV5Height = height; // positive => bottom-up DIB for maximum Win32 app compatibility
    hdr.bV5Planes = 1;
    hdr.bV5BitCount = 32;
    hdr.bV5Compression = BI_BITFIELDS;
    hdr.bV5SizeImage = static_cast<DWORD>(pixelBytes);
    hdr.bV5RedMask = 0x00FF0000u;
    hdr.bV5GreenMask = 0x0000FF00u;
    hdr.bV5BlueMask = 0x000000FFu;
    hdr.bV5AlphaMask = 0xFF000000u;
    hdr.bV5CSType = LCS_sRGB;
    hdr.bV5Intent = LCS_GM_IMAGES;

    std::memcpy(outDib.data(), &hdr, sizeof(BITMAPV5HEADER));

    uint8_t* dstPixels = outDib.data() + sizeof(BITMAPV5HEADER);
    for (int y = 0; y < height; ++y) {
        const uint8_t* srcRow = bgra + static_cast<size_t>(height - 1 - y) * rowBytes;
        uint8_t* dstRow = dstPixels + static_cast<size_t>(y) * rowBytes;
        std::memcpy(dstRow, srcRow, rowBytes);
    }
    return true;
}

std::wstring GenerateScreenshotPath(const std::wstring& directory) {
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

    std::wstring candidate = baseDir + stamp + L".png";
    if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return candidate;
    }

    for (int idx = 1; idx <= 999; ++idx) {
        wchar_t suffix[16]{};
        swprintf_s(suffix, L"_%03d.png", idx);
        candidate = baseDir + stamp + suffix;
        if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return candidate;
        }
    }

    return baseDir + stamp + L".png";
}

bool WriteFileFlushed(const std::wstring& path, const std::vector<uint8_t>& bytes) {
    if (path.empty() || bytes.empty()) {
        return false;
    }

    const size_t slashPos = path.find_last_of(L"\\/");
    if (slashPos != std::wstring::npos) {
        const std::wstring parentDir = path.substr(0, slashPos);
        if (!parentDir.empty()) {
            SHCreateDirectoryExW(nullptr, parentDir.c_str(), nullptr);
        }
    }

    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    const size_t total = bytes.size();
    size_t offset = 0;
    while (offset < total) {
        const DWORD chunk = static_cast<DWORD>((std::min<size_t>)(total - offset, 16u * 1024u * 1024u));
        DWORD written = 0;
        if (!WriteFile(hFile, bytes.data() + offset, chunk, &written, nullptr) || written == 0) {
            CloseHandle(hFile);
            return false;
        }
        offset += written;
    }

    const BOOL flushed = FlushFileBuffers(hFile);
    CloseHandle(hFile);
    return flushed != FALSE;
}

} // namespace ksnap
