#include "capture/desktop_capture.h"

#include "core/timing.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <d3d11.h>
#include <dxgi1_5.h>
#include <shellscalingapi.h>
#include <unordered_map>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace ksnap {
namespace {

struct MonitorEnumInfo {
    HMONITOR hmon = nullptr;
    std::wstring deviceName;
    Rect bounds;
    UINT dpiX = 96;
    UINT dpiY = 96;
    bool isPrimary = false;
};

BOOL CALLBACK EnumMonitorsProc(HMONITOR hmon, HDC, LPRECT, LPARAM lParam) {
    auto* list = reinterpret_cast<std::vector<MonitorEnumInfo>*>(lParam);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hmon, &mi)) {
        return TRUE;
    }

    MonitorEnumInfo info;
    info.hmon = hmon;
    info.deviceName = mi.szDevice;
    info.bounds = Rect::fromWin32(mi.rcMonitor);
    info.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;

    UINT dx = 96, dy = 96;
    if (SUCCEEDED(GetDpiForMonitor(hmon, MDT_EFFECTIVE_DPI, &dx, &dy))) {
        info.dpiX = dx;
        info.dpiY = dy;
    }

    if (!info.bounds.empty()) {
        list->push_back(std::move(info));
    }
    return TRUE;
}

std::unordered_map<std::wstring, float> QuerySdrWhiteScales() {
    std::unordered_map<std::wstring, float> scales;
    UINT32 numPaths = 0;
    UINT32 numModes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &numPaths, &numModes) != ERROR_SUCCESS || numPaths == 0) {
        return scales;
    }

    std::vector<DISPLAYCONFIG_PATH_INFO> paths(numPaths);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(numModes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &numPaths, paths.data(), &numModes, modes.data(), nullptr) != ERROR_SUCCESS) {
        return scales;
    }

    for (UINT32 i = 0; i < numPaths; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME srcName{};
        srcName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        srcName.header.size = sizeof(srcName);
        srcName.header.adapterId = paths[i].sourceInfo.adapterId;
        srcName.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&srcName.header) != ERROR_SUCCESS) {
            continue;
        }

        DISPLAYCONFIG_SDR_WHITE_LEVEL whiteLevel{};
        whiteLevel.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        whiteLevel.header.size = sizeof(whiteLevel);
        whiteLevel.header.adapterId = paths[i].targetInfo.adapterId;
        whiteLevel.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&whiteLevel.header) == ERROR_SUCCESS && whiteLevel.SDRWhiteLevel >= 1000) {
            // SDRWhiteLevel is in thousandths of 80 nits (1000 = 80 nits, 3000 = 240 nits).
            scales[srcName.viewGdiDeviceName] = static_cast<float>(whiteLevel.SDRWhiteLevel) / 1000.0f;
        }
    }
    return scales;
}

bool CaptureMonitorGdi(const MonitorEnumInfo& mon, std::vector<uint8_t>& outBgra) {
    const int w = mon.bounds.width();
    const int h = mon.bounds.height();
    if (w <= 0 || h <= 0) return false;

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return false;

    HDC memDc = CreateCompatibleDC(screenDc);
    if (!memDc) {
        ReleaseDC(nullptr, screenDc);
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hbmp = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hbmp || !bits) {
        if (hbmp) DeleteObject(hbmp);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return false;
    }

    HGDIOBJ oldObj = SelectObject(memDc, hbmp);
    const BOOL ok = BitBlt(memDc, 0, 0, w, h, screenDc, mon.bounds.left, mon.bounds.top, SRCCOPY | CAPTUREBLT);
    SelectObject(memDc, oldObj);

    if (ok) {
        const size_t byteCount = static_cast<size_t>(w) * static_cast<size_t>(h) * 4;
        outBgra.resize(byteCount);
        std::memcpy(outBgra.data(), bits, byteCount);
        // Ensure opaque alpha across the captured desktop.
        for (size_t i = 3; i < byteCount; i += 4) {
            outBgra[i] = 255;
        }
    }

    DeleteObject(hbmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return ok != FALSE;
}

struct DxgiOutputSlot {
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput> output;
    std::wstring deviceName;
};

bool CaptureMonitorDxgi(
    const MonitorEnumInfo& mon,
    const DxgiOutputSlot& slot,
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    float sdrWhiteScale,
    std::vector<uint8_t>& outBgra,
    bool& outWasHdr) {

    outWasHdr = false;
    ComPtr<IDXGIOutputDuplication> dupl;

    ComPtr<IDXGIOutput5> output5;
    if (SUCCEEDED(slot.output.As(&output5)) && output5) {
        const DXGI_FORMAT formats[] = {
            DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            DXGI_FORMAT_R10G10B10A2_UNORM,
        };
        if (FAILED(output5->DuplicateOutput1(device, 0, static_cast<UINT>(std::size(formats)), formats, &dupl))) {
            dupl.Reset();
        }
    }

    if (!dupl) {
        ComPtr<IDXGIOutput1> output1;
        if (FAILED(slot.output.As(&output1)) || !output1) {
            return false;
        }
        if (FAILED(output1->DuplicateOutput(device, &dupl)) || !dupl) {
            return false;
        }
    }

    DXGI_OUTDUPL_DESC duplDesc{};
    dupl->GetDesc(&duplDesc);
    if (static_cast<int>(duplDesc.ModeDesc.Width) != mon.bounds.width() ||
        static_cast<int>(duplDesc.ModeDesc.Height) != mon.bounds.height()) {
        return false;
    }

    // Acquire frame with short timeout retries; fall back to GDI if monitor is idle or access lost.
    constexpr UINT kTimeouts[] = { 16, 25, 35 };
    ComPtr<IDXGIResource> desktopRes;
    DXGI_OUTDUPL_FRAME_INFO frameInfo{};
    bool acquired = false;

    for (UINT timeoutMs : kTimeouts) {
        desktopRes.Reset();
        frameInfo = {};
        const HRESULT hr = dupl->AcquireNextFrame(timeoutMs, &frameInfo, &desktopRes);
        if (hr == S_OK) {
            if (frameInfo.LastPresentTime.QuadPart == 0 && frameInfo.AccumulatedFrames == 0) {
                dupl->ReleaseFrame();
                continue;
            }
            acquired = true;
            break;
        }
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            continue;
        }
        return false;
    }

    if (!acquired || !desktopRes) {
        return false;
    }

    ComPtr<ID3D11Texture2D> gpuTex;
    HRESULT hr = desktopRes.As(&gpuTex);
    if (FAILED(hr) || !gpuTex) {
        dupl->ReleaseFrame();
        return false;
    }

    D3D11_TEXTURE2D_DESC texDesc{};
    gpuTex->GetDesc(&texDesc);

    if (static_cast<int>(texDesc.Width) != mon.bounds.width() ||
        static_cast<int>(texDesc.Height) != mon.bounds.height()) {
        dupl->ReleaseFrame();
        return false;
    }

    D3D11_TEXTURE2D_DESC stagingDesc = texDesc;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;
    stagingDesc.MipLevels = 1;
    stagingDesc.ArraySize = 1;
    stagingDesc.SampleDesc = { 1, 0 };

    ComPtr<ID3D11Texture2D> stagingTex;
    hr = device->CreateTexture2D(&stagingDesc, nullptr, &stagingTex);
    if (FAILED(hr) || !stagingTex) {
        dupl->ReleaseFrame();
        return false;
    }

    context->CopyResource(stagingTex.Get(), gpuTex.Get());
    dupl->ReleaseFrame();

    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = context->Map(stagingTex.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr) || !mapped.pData) {
        return false;
    }

    const int w = static_cast<int>(texDesc.Width);
    const int h = static_cast<int>(texDesc.Height);
    outBgra.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);

    if (texDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || texDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
        const auto* srcBase = static_cast<const uint8_t*>(mapped.pData);
        for (int y = 0; y < h; ++y) {
            const uint8_t* srcRow = srcBase + static_cast<size_t>(y) * mapped.RowPitch;
            uint8_t* dstRow = outBgra.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
            std::memcpy(dstRow, srcRow, static_cast<size_t>(w) * 4);
            for (int x = 0; x < w; ++x) {
                dstRow[x * 4 + 3] = 255;
            }
        }
    } else if (texDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        outWasHdr = true;
        const auto* srcBase = static_cast<const uint8_t*>(mapped.pData);
        for (int y = 0; y < h; ++y) {
            const auto* srcRow = reinterpret_cast<const uint16_t*>(srcBase + static_cast<size_t>(y) * mapped.RowPitch);
            uint8_t* dstRow = outBgra.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
            for (int x = 0; x < w; ++x) {
                const float r = HalfToFloat(srcRow[x * 4 + 0]);
                const float g = HalfToFloat(srcRow[x * 4 + 1]);
                const float b = HalfToFloat(srcRow[x * 4 + 2]);
                dstRow[x * 4 + 0] = LinearScRgbToSrgbByte(b, sdrWhiteScale);
                dstRow[x * 4 + 1] = LinearScRgbToSrgbByte(g, sdrWhiteScale);
                dstRow[x * 4 + 2] = LinearScRgbToSrgbByte(r, sdrWhiteScale);
                dstRow[x * 4 + 3] = 255;
            }
        }
    } else if (texDesc.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
        const auto* srcBase = static_cast<const uint8_t*>(mapped.pData);
        for (int y = 0; y < h; ++y) {
            const auto* srcRow = reinterpret_cast<const uint32_t*>(srcBase + static_cast<size_t>(y) * mapped.RowPitch);
            uint8_t* dstRow = outBgra.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
            for (int x = 0; x < w; ++x) {
                const uint32_t px = srcRow[x];
                const uint32_t r10 = (px >> 0) & 0x3FFu;
                const uint32_t g10 = (px >> 10) & 0x3FFu;
                const uint32_t b10 = (px >> 20) & 0x3FFu;
                dstRow[x * 4 + 0] = static_cast<uint8_t>((b10 * 255u + 511u) / 1023u);
                dstRow[x * 4 + 1] = static_cast<uint8_t>((g10 * 255u + 511u) / 1023u);
                dstRow[x * 4 + 2] = static_cast<uint8_t>((r10 * 255u + 511u) / 1023u);
                dstRow[x * 4 + 3] = 255;
            }
        }
    } else {
        context->Unmap(stagingTex.Get(), 0);
        return false;
    }

    context->Unmap(stagingTex.Get(), 0);
    return true;
}

} // namespace

float HalfToFloat(uint16_t h) noexcept {
    const uint32_t sign = (static_cast<uint32_t>(h & 0x8000u)) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    const uint32_t mant = h & 0x03FFu;

    uint32_t fBits = 0;
    if (exp == 0) {
        if (mant == 0) {
            fBits = sign;
        } else {
            // Subnormal half -> normalized float32.
            uint32_t m = mant;
            uint32_t e = 127 - 14;
            while ((m & 0x0400u) == 0) {
                m <<= 1;
                --e;
            }
            m &= 0x03FFu;
            fBits = sign | (e << 23) | (m << 13);
        }
    } else if (exp == 31) {
        fBits = sign | 0x7F800000u | (mant << 13);
    } else {
        const uint32_t fExp = exp + (127 - 15);
        fBits = sign | (fExp << 23) | (mant << 13);
    }

    float out = 0.0f;
    std::memcpy(&out, &fBits, sizeof(out));
    return out;
}

uint8_t LinearScRgbToSrgbByte(float linearChannel, float sdrWhiteScale) noexcept {
    if (!std::isfinite(linearChannel) || linearChannel <= 0.0f) {
        return 0;
    }

    const float scale = (sdrWhiteScale > 0.1f) ? sdrWhiteScale : 1.0f;
    float v = linearChannel / scale;

    // Preserve SDR [0..0.9] faithfully and softly compress HDR highlights (> 0.9) into [0.9..1.0].
    if (v > 0.9f) {
        const float excess = v - 0.9f;
        v = 0.9f + 0.1f * (excess / (excess + 0.35f));
    }

    v = std::clamp(v, 0.0f, 1.0f);

    // IEC 61966-2-1 sRGB OETF
    float srgb = 0.0f;
    if (v <= 0.0031308f) {
        srgb = 12.92f * v;
    } else {
        srgb = 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    }

    const int q = static_cast<int>(std::lround(std::clamp(srgb, 0.0f, 1.0f) * 255.0f));
    return static_cast<uint8_t>(std::clamp(q, 0, 255));
}

const MonitorCapture* DesktopSnapshot::findMonitorAt(Point pt) const noexcept {
    for (const auto& mon : monitors) {
        if (mon.bounds.contains(pt)) {
            return &mon;
        }
    }
    return nullptr;
}

const MonitorCapture* DesktopSnapshot::findPrimaryMonitor() const noexcept {
    for (const auto& mon : monitors) {
        if (mon.isPrimary) {
            return &mon;
        }
    }
    return monitors.empty() ? nullptr : &monitors.front();
}

std::vector<uint8_t> DesktopSnapshot::cropBgra(const Rect& rect) const {
    const Rect norm = rect.normalized();
    if (norm.empty()) {
        return {};
    }

    const int outW = norm.width();
    const int outH = norm.height();
    std::vector<uint8_t> out(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4, 0);
    // Default gaps between staggered monitors to opaque black rather than transparent garbage.
    for (size_t i = 3; i < out.size(); i += 4) {
        out[i] = 255;
    }

    for (const auto& mon : monitors) {
        const Rect overlap = norm.intersect(mon.bounds);
        if (overlap.empty() || mon.bgra.empty()) {
            continue;
        }

        const int monW = mon.bounds.width();
        const int copyW = overlap.width();
        const int copyH = overlap.height();
        const int srcStartX = overlap.left - mon.bounds.left;
        const int srcStartY = overlap.top - mon.bounds.top;
        const int dstStartX = overlap.left - norm.left;
        const int dstStartY = overlap.top - norm.top;

        for (int row = 0; row < copyH; ++row) {
            const uint8_t* srcPtr = mon.bgra.data() +
                (static_cast<size_t>(srcStartY + row) * static_cast<size_t>(monW) + static_cast<size_t>(srcStartX)) * 4;
            uint8_t* dstPtr = out.data() +
                (static_cast<size_t>(dstStartY + row) * static_cast<size_t>(outW) + static_cast<size_t>(dstStartX)) * 4;
            std::memcpy(dstPtr, srcPtr, static_cast<size_t>(copyW) * 4);
        }
    }

    return out;
}

bool DesktopSnapshot::samplePixelRgb(Point pt, uint8_t& outR, uint8_t& outG, uint8_t& outB) const noexcept {
    const MonitorCapture* mon = findMonitorAt(pt);
    if (!mon || mon->bgra.empty()) {
        outR = outG = outB = 0;
        return false;
    }
    const int lx = pt.x - mon->bounds.left;
    const int ly = pt.y - mon->bounds.top;
    const int w = mon->bounds.width();
    const int h = mon->bounds.height();
    if (lx < 0 || ly < 0 || lx >= w || ly >= h) {
        outR = outG = outB = 0;
        return false;
    }
    const size_t idx = (static_cast<size_t>(ly) * static_cast<size_t>(w) + static_cast<size_t>(lx)) * 4;
    outB = mon->bgra[idx + 0];
    outG = mon->bgra[idx + 1];
    outR = mon->bgra[idx + 2];
    return true;
}

DesktopSnapshot CaptureDesktopSnapshot() {
    Stopwatch sw;
    DesktopSnapshot snapshot;

    std::vector<MonitorEnumInfo> enumMonitors;
    EnumDisplayMonitors(nullptr, nullptr, EnumMonitorsProc, reinterpret_cast<LPARAM>(&enumMonitors));

    const auto sdrWhiteScales = QuerySdrWhiteScales();

    // Enumerate DXGI outputs across all adapters once.
    std::unordered_map<std::wstring, DxgiOutputSlot> dxgiOutputs;
    ComPtr<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && factory) {
        for (UINT ai = 0;; ++ai) {
            ComPtr<IDXGIAdapter1> adapter;
            if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            for (UINT oi = 0;; ++oi) {
                ComPtr<IDXGIOutput> output;
                if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND) {
                    break;
                }
                DXGI_OUTPUT_DESC desc{};
                if (SUCCEEDED(output->GetDesc(&desc)) && desc.AttachedToDesktop) {
                    dxgiOutputs[desc.DeviceName] = DxgiOutputSlot{ adapter, output, desc.DeviceName };
                }
            }
        }
    }

    struct AdapterDevice {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
    };
    std::unordered_map<IDXGIAdapter1*, AdapterDevice> adapterDevices;

    for (const auto& info : enumMonitors) {
        MonitorCapture mc;
        mc.hmon = info.hmon;
        mc.deviceName = info.deviceName;
        mc.bounds = info.bounds;
        mc.dpiX = info.dpiX;
        mc.dpiY = info.dpiY;
        mc.isPrimary = info.isPrimary;

        float whiteScale = 3.0f; // 240 nits default
        if (auto wit = sdrWhiteScales.find(info.deviceName); wit != sdrWhiteScales.end()) {
            whiteScale = wit->second;
        }

        if (auto oit = dxgiOutputs.find(info.deviceName); oit != dxgiOutputs.end()) {
            IDXGIAdapter1* rawAdapter = oit->second.adapter.Get();
            auto& devEntry = adapterDevices[rawAdapter];
            if (!devEntry.device) {
                const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
                D3D11CreateDevice(
                    rawAdapter,
                    D3D_DRIVER_TYPE_UNKNOWN,
                    nullptr,
                    D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                    levels,
                    static_cast<UINT>(std::size(levels)),
                    D3D11_SDK_VERSION,
                    &devEntry.device,
                    nullptr,
                    &devEntry.context);
            }

            if (devEntry.device && devEntry.context) {
                if (CaptureMonitorDxgi(info, oit->second, devEntry.device.Get(), devEntry.context.Get(), whiteScale, mc.bgra, mc.wasHdr)) {
                    mc.usedDxgi = true;
                }
            }
        }

        if (!mc.usedDxgi) {
            CaptureMonitorGdi(info, mc.bgra);
        }

        if (!mc.bgra.empty()) {
            snapshot.virtualBounds = snapshot.virtualBounds.unionWith(mc.bounds);
            snapshot.monitors.push_back(std::move(mc));
        }
    }

    snapshot.captureMs = sw.elapsedMs();
    return snapshot;
}

} // namespace ksnap
