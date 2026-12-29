#include "capture/color_picker.h"
#include "capture/desktop_capture.h"
#include "capture/freeform_mask.h"
#include "capture/window_snap.h"
#include "core/app_args.h"
#include "core/config.h"
#include "core/geometry.h"
#include "integration/ifeo.h"
#include "integration/installer.h"
#include "markup/markup_model.h"
#include "markup/markup_renderer.h"
#include "ocr/winrt_ocr.h"
#include "output/clipboard.h"
#include "output/image_export.h"
#include "overlay/overlay_renderer.h"
#include "overlay/theme.h"
#include "recording/gpu_video_processor.h"
#include "recording/recording_utils.h"
#include "recording/wasapi_mixer.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <d2d1.h>
#include <dwrite.h>
#include <filesystem>
#include <objbase.h>
#include <vector>
#include <wincodec.h>
#include <windows.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

int g_failures = 0;

#define EXPECT_TRUE(expr)                                                                 \
    do {                                                                                  \
        if (!(expr)) {                                                                    \
            ++g_failures;                                                                 \
            fwprintf(stderr, L"[FAIL] %hs:%d: %hs\n", __FILE__, __LINE__, #expr);         \
        }                                                                                 \
    } while (0)

#define EXPECT_EQ(a, b)                                                                   \
    do {                                                                                  \
        if (!((a) == (b))) {                                                              \
            ++g_failures;                                                                 \
            fwprintf(stderr, L"[FAIL] %hs:%d: %hs != %hs\n", __FILE__, __LINE__, #a, #b); \
        }                                                                                 \
    } while (0)

void TestGeometry() {
    using namespace ksnap;

    Rect r{ 200, 150, -100, 50 };
    Rect norm = r.normalized();
    EXPECT_EQ(norm, (Rect{ -100, 50, 200, 150 }));
    EXPECT_EQ(norm.width(), 300);
    EXPECT_EQ(norm.height(), 100);
    EXPECT_TRUE(norm.contains({ -100, 50 }));
    EXPECT_TRUE(!norm.contains({ 200, 150 }));

    const Rect bounds{ -2560, 0, 2560, 1600 };
    const Rect sel{ -200, 100, 100, 300 };

    EXPECT_EQ(HitTestSelection(sel, { -200, 100 }, 10), HandleHit::TopLeft);
    EXPECT_EQ(HitTestSelection(sel, { -50, 100 }, 10), HandleHit::Top);
    EXPECT_EQ(HitTestSelection(sel, { 100, 100 }, 10), HandleHit::TopRight);
    EXPECT_EQ(HitTestSelection(sel, { 100, 200 }, 10), HandleHit::Right);
    EXPECT_EQ(HitTestSelection(sel, { 100, 300 }, 10), HandleHit::BottomRight);
    EXPECT_EQ(HitTestSelection(sel, { -50, 300 }, 10), HandleHit::Bottom);
    EXPECT_EQ(HitTestSelection(sel, { -200, 300 }, 10), HandleHit::BottomLeft);
    EXPECT_EQ(HitTestSelection(sel, { -200, 200 }, 10), HandleHit::Left);
    EXPECT_EQ(HitTestSelection(sel, { -50, 200 }, 10), HandleHit::Body);
    EXPECT_EQ(HitTestSelection(sel, { 500, 500 }, 10), HandleHit::None);

    EXPECT_EQ(ApplyResize(sel, HandleHit::TopLeft, { -50, -20 }, bounds), (Rect{ -250, 80, 100, 300 }));
    EXPECT_EQ(ApplyResize(sel, HandleHit::BottomRight, { 40, 30 }, bounds), (Rect{ -200, 100, 140, 330 }));
    EXPECT_EQ(ApplyResize(sel, HandleHit::Body, { -3000, -200 }, bounds), (Rect{ -2560, 0, -2260, 200 }));
}

void TestConfig() {
    using namespace ksnap;

    const auto tempDir = std::filesystem::temp_directory_path() / L"kerkenez_snap_test_cfg";
    std::filesystem::remove_all(tempDir);
    SetEnvironmentVariableW(L"KERKENEZ_SNAP_CONFIG_DIR", tempDir.wstring().c_str());

    // Missing config returns defaults cleanly.
    const AppConfig defCfg = LoadConfig();
    EXPECT_EQ(defCfg.version, 1);
    EXPECT_EQ(defCfg.lastMode, CaptureMode::Rectangle);
    EXPECT_EQ(defCfg.autoSaveToDisk, true);
    EXPECT_EQ(defCfg.instantCopyOnRelease, true);
    EXPECT_EQ(defCfg.showMagnifierOnResize, false);
    EXPECT_EQ(defCfg.ifeoPromptDismissed, false);

    // Round-trip save & load with escaped backslashes.
    AppConfig custom;
    custom.saveFolder = L"C:\\Users\\Example\\Pictures\\My \"Snaps\"";
    custom.lastMode = CaptureMode::Window;
    custom.theme = ThemePreference::Light;
    custom.ifeoPromptDismissed = true;
    custom.autoSaveToDisk = true;
    custom.showMagnifierOnResize = true;
    EXPECT_TRUE(SaveConfig(custom));

    const AppConfig loaded = LoadConfig();
    EXPECT_EQ(loaded.saveFolder, custom.saveFolder);
    EXPECT_EQ(loaded.lastMode, CaptureMode::Window);
    EXPECT_EQ(loaded.theme, ThemePreference::Light);
    EXPECT_EQ(loaded.ifeoPromptDismissed, true);
    EXPECT_EQ(loaded.autoSaveToDisk, true);
    EXPECT_EQ(loaded.showMagnifierOnResize, true);

    // Tolerates unknown fields and recovers from malformed JSON.
    AppConfig extraParsed;
    EXPECT_TRUE(ParseConfigJson(R"({"version":1,"unknownObj":{"a":[1,2,3]},"lastMode":"fullscreen","ifeoPromptDismissed":true})", extraParsed));
    EXPECT_EQ(extraParsed.lastMode, CaptureMode::FullScreen);
    EXPECT_EQ(extraParsed.ifeoPromptDismissed, true);

    AppConfig badParsed;
    EXPECT_TRUE(!ParseConfigJson("{not valid json", badParsed));

    SetEnvironmentVariableW(L"KERKENEZ_SNAP_CONFIG_DIR", nullptr);
    std::filesystem::remove_all(tempDir);
}

void TestAppArgs() {
    using namespace ksnap;

    {
        const LaunchOptions opts = ParseLaunchOptions({ L"KerkenezSnap.exe" });
        EXPECT_EQ(opts.action, LaunchOptions::Action::Overlay);
        EXPECT_TRUE(!opts.launchedViaIfeo);
    }

    {
        const LaunchOptions opts = ParseLaunchOptions({
            L"KerkenezSnap.exe",
            L"--ifeo-launch",
            L"C:\\Windows\\SystemApps\\ScreenClippingHost.exe",
            L"ms-screenclip://?action=capture"
        });
        EXPECT_EQ(opts.action, LaunchOptions::Action::Overlay);
        EXPECT_TRUE(opts.launchedViaIfeo);
        EXPECT_TRUE(!opts.ifeoRequestedRecord);
        EXPECT_EQ(opts.ifeoOriginalTarget, L"C:\\Windows\\SystemApps\\ScreenClippingHost.exe");
    }

    {
        const LaunchOptions opts = ParseLaunchOptions({
            L"KerkenezSnap.exe",
            L"--ifeo-launch",
            L"C:\\Program Files\\WindowsApps\\SnippingTool.exe",
            L"--record"
        });
        EXPECT_TRUE(opts.launchedViaIfeo);
        EXPECT_TRUE(opts.ifeoRequestedRecord);
    }

    {
        const LaunchOptions opts = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--mode", L"window", L"--theme", L"light" });
        EXPECT_TRUE(opts.modeOverride.has_value());
        EXPECT_EQ(*opts.modeOverride, CaptureMode::Window);
        EXPECT_TRUE(opts.themeOverride.has_value());
        EXPECT_EQ(*opts.themeOverride, ThemePreference::Light);
    }

    {
        const LaunchOptions opts = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--install-ifeo", L"--elevated" });
        EXPECT_EQ(opts.action, LaunchOptions::Action::InstallIfeo);
        EXPECT_TRUE(opts.elevated);
    }

    {
        const LaunchOptions opts = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--capture-fullscreen", L"out.png" });
        EXPECT_EQ(opts.action, LaunchOptions::Action::CaptureFullscreen);
        EXPECT_EQ(opts.outputPath, L"out.png");
    }

    {
        const LaunchOptions opts = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--text-extract" });
        EXPECT_TRUE(opts.startInTextExtractMode);
    }

    {
        const LaunchOptions opts = ParseLaunchOptions({
            L"KerkenezSnap.exe",
            L"--ifeo-launch",
            L"C:\\Windows\\SystemApps\\ScreenClippingHost.exe",
            L"ms-screenclip://?action=text"
        });
        EXPECT_TRUE(opts.launchedViaIfeo);
        EXPECT_TRUE(opts.ifeoRequestedTextExtract);
        EXPECT_TRUE(opts.startInTextExtractMode);
    }

    {
        const LaunchOptions opts = ParseLaunchOptions({
            L"KerkenezSnap.exe",
            L"--uri",
            L"ms-screenclip://?source=HotKey"
        });
        EXPECT_TRUE(opts.launchedViaUri);
        EXPECT_EQ(opts.launchUri, L"ms-screenclip://?source=HotKey");
        EXPECT_TRUE(!opts.startInRecordMode);
        EXPECT_TRUE(!opts.startInTextExtractMode);
    }

    {
        const LaunchOptions opts = ParseLaunchOptions({
            L"KerkenezSnap.exe",
            L"--uri",
            L"ms-screenclip:?clippingMode=Video"
        });
        EXPECT_TRUE(opts.launchedViaUri);
        EXPECT_TRUE(opts.startInRecordMode);
        EXPECT_TRUE(opts.ifeoRequestedRecord);
    }

    {
        const LaunchOptions opts = ParseLaunchOptions({
            L"KerkenezSnap.exe",
            L"ms-screenclip:?clippingMode=Text"
        });
        EXPECT_TRUE(opts.launchedViaUri);
        EXPECT_TRUE(opts.startInTextExtractMode);
        EXPECT_TRUE(opts.ifeoRequestedTextExtract);
    }

    {
        const LaunchOptions optsW = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--uri", L"ms-screenclip:?clippingMode=Window" });
        EXPECT_TRUE(optsW.modeOverride.has_value());
        EXPECT_EQ(*optsW.modeOverride, CaptureMode::Window);

        const LaunchOptions optsF = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--uri", L"ms-screenclip:?clippingMode=Freeform" });
        EXPECT_TRUE(optsF.modeOverride.has_value());
        EXPECT_EQ(*optsF.modeOverride, CaptureMode::Freeform);

        const LaunchOptions optsR = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--uri", L"ms-screenclip:?clippingMode=Rectangle" });
        EXPECT_TRUE(optsR.modeOverride.has_value());
        EXPECT_EQ(*optsR.modeOverride, CaptureMode::Rectangle);
    }

    {
        const LaunchOptions inst = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--install", L"-q" });
        EXPECT_EQ(inst.action, LaunchOptions::Action::Install);
        EXPECT_TRUE(inst.quiet);

        const LaunchOptions uninst = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--uninstall", L"--quiet", L"--purge-config" });
        EXPECT_EQ(uninst.action, LaunchOptions::Action::Uninstall);
        EXPECT_TRUE(uninst.quiet);
        EXPECT_TRUE(uninst.purgeConfig);

        const LaunchOptions ver = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--version" });
        EXPECT_EQ(ver.action, LaunchOptions::Action::Version);
        const LaunchOptions verShort = ParseLaunchOptions({ L"KerkenezSnap.exe", L"-v" });
        EXPECT_EQ(verShort.action, LaunchOptions::Action::Version);
    }
}

void TestInstallerSafety() {
    using namespace ksnap;

    const std::wstring customDir = L"C:\\Users\\Example\\AppData\\Local\\KerkenezSnap";
    SetEnvironmentVariableW(L"KERKENEZ_SNAP_INSTALL_DIR", customDir.c_str());
    EXPECT_EQ(GetDefaultInstallDirectory(), customDir);
    EXPECT_EQ(GetInstalledExecutablePath(), customDir + L"\\KerkenezSnap.exe");
    SetEnvironmentVariableW(L"KERKENEZ_SNAP_INSTALL_DIR", nullptr);

    EXPECT_TRUE(IsPathInsideDirectory(L"C:\\Users\\Example\\AppData\\Local\\KerkenezSnap\\KerkenezSnap.exe", customDir));
    EXPECT_TRUE(IsPathInsideDirectory(L"c:\\users\\example\\appdata\\local\\kerkenezsnap\\KerkenezSnap.exe", customDir));
    EXPECT_TRUE(!IsPathInsideDirectory(L"C:\\Users\\Example\\AppData\\Local\\KerkenezSnap2\\KerkenezSnap.exe", customDir));
    EXPECT_TRUE(!IsPathInsideDirectory(customDir, customDir));
    EXPECT_TRUE(!IsPathInsideDirectory(L"C:\\Users\\Example\\Pictures\\snap.png", customDir));
}

void TestStartMenuShortcuts() {
    using namespace ksnap;

    const auto tempDir = std::filesystem::temp_directory_path() / L"kerkenez_snap_test_startmenu";
    std::filesystem::remove_all(tempDir);
    std::filesystem::create_directories(tempDir);

    const auto kerkenezDir = tempDir / L"Kerkenez";
    const auto newLink = kerkenezDir / L"Kerkenez Snap.lnk";
    const auto legacyLink = tempDir / L"KerkenezSnap.lnk";
    const auto siblingLink = kerkenezDir / L"Kerkenez Mail.lnk";

    auto touchFile = [](const std::filesystem::path& p) {
        FILE* f = nullptr;
        if (_wfopen_s(&f, p.c_str(), L"wb") == 0 && f) {
            fclose(f);
            return true;
        }
        return false;
    };

    SetEnvironmentVariableW(L"KERKENEZ_SNAP_START_MENU_PROGRAMS_DIR", tempDir.wstring().c_str());

    // 1. Pre-create legacy shortcut and verify CreateUserShortcut creates new path and deletes legacy.
    EXPECT_TRUE(touchFile(legacyLink));
    std::wstring createdPath;
    EXPECT_TRUE(CreateUserShortcut(&createdPath, GetCurrentExecutablePath()));
    EXPECT_EQ(createdPath, newLink.wstring());
    EXPECT_TRUE(std::filesystem::exists(newLink));
    EXPECT_TRUE(!std::filesystem::exists(legacyLink));

    // 2. With a sibling suite shortcut present, RemoveUserShortcut removes Snap & legacy but preserves Kerkenez folder.
    EXPECT_TRUE(touchFile(siblingLink));
    EXPECT_TRUE(touchFile(legacyLink));
    EXPECT_TRUE(RemoveUserShortcut());
    EXPECT_TRUE(!std::filesystem::exists(newLink));
    EXPECT_TRUE(!std::filesystem::exists(legacyLink));
    EXPECT_TRUE(std::filesystem::exists(siblingLink));
    EXPECT_TRUE(std::filesystem::is_directory(kerkenezDir));

    // 3. Without siblings, RemoveUserShortcut removes the empty Kerkenez folder.
    std::filesystem::remove(siblingLink);
    EXPECT_TRUE(CreateUserShortcut(nullptr, GetCurrentExecutablePath()));
    EXPECT_TRUE(std::filesystem::exists(newLink));
    EXPECT_TRUE(RemoveUserShortcut());
    EXPECT_TRUE(!std::filesystem::exists(newLink));
    EXPECT_TRUE(!std::filesystem::exists(kerkenezDir));

    // 4. Calling RemoveUserShortcut when nothing exists is idempotent.
    EXPECT_TRUE(RemoveUserShortcut());

    SetEnvironmentVariableW(L"KERKENEZ_SNAP_START_MENU_PROGRAMS_DIR", nullptr);
    std::filesystem::remove_all(tempDir);
}

void TestHdrTonemapping() {
    using namespace ksnap;

    EXPECT_TRUE(std::fabs(HalfToFloat(0x0000) - 0.0f) < 1e-6f);
    EXPECT_TRUE(std::fabs(HalfToFloat(0x3C00) - 1.0f) < 1e-6f);
    EXPECT_TRUE(std::fabs(HalfToFloat(0x4000) - 2.0f) < 1e-6f);
    EXPECT_TRUE(std::fabs(HalfToFloat(0x3800) - 0.5f) < 1e-6f);
    EXPECT_TRUE(HalfToFloat(0xBC00) < 0.0f);

    EXPECT_EQ(LinearScRgbToSrgbByte(0.0f, 3.0f), 0);
    EXPECT_EQ(LinearScRgbToSrgbByte(-0.5f, 3.0f), 0);

    // At 240 nits SDR white (scale=3.0), linear 3.0 corresponds to SDR white (~240..255 without wrapping).
    const uint8_t sdrWhite = LinearScRgbToSrgbByte(3.0f, 3.0f);
    const uint8_t hdrBright = LinearScRgbToSrgbByte(12.0f, 3.0f);
    EXPECT_TRUE(sdrWhite >= 240 && sdrWhite <= 255);
    EXPECT_TRUE(hdrBright >= sdrWhite && hdrBright <= 255);
}

void TestImageExportAndDibV5() {
    using namespace ksnap;

    constexpr int W = 4;
    constexpr int H = 3;
    std::vector<uint8_t> bgra(W * H * 4, 0);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const size_t i = (static_cast<size_t>(y) * W + x) * 4;
            bgra[i + 0] = static_cast<uint8_t>(x * 40 + 10); // B
            bgra[i + 1] = static_cast<uint8_t>(y * 50 + 20); // G
            bgra[i + 2] = static_cast<uint8_t>(180);         // R
            bgra[i + 3] = 255;                               // A
        }
    }

    std::vector<uint8_t> png;
    EXPECT_TRUE(EncodePngWic(bgra.data(), W, H, png));
    EXPECT_TRUE(png.size() > 32);
    EXPECT_EQ(png[0], 0x89);
    EXPECT_EQ(png[1], 'P');
    EXPECT_EQ(png[2], 'N');
    EXPECT_EQ(png[3], 'G');

    // Decode back via WIC to verify exact dimensions & pixel values.
    ComPtr<IWICImagingFactory> factory;
    EXPECT_TRUE(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))));
    ComPtr<IWICStream> stream;
    EXPECT_TRUE(SUCCEEDED(factory->CreateStream(&stream)));
    EXPECT_TRUE(SUCCEEDED(stream->InitializeFromMemory(png.data(), static_cast<DWORD>(png.size()))));
    ComPtr<IWICBitmapDecoder> decoder;
    EXPECT_TRUE(SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)));
    ComPtr<IWICBitmapFrameDecode> frame;
    EXPECT_TRUE(SUCCEEDED(decoder->GetFrame(0, &frame)));
    UINT decW = 0, decH = 0;
    EXPECT_TRUE(SUCCEEDED(frame->GetSize(&decW, &decH)));
    EXPECT_EQ(decW, static_cast<UINT>(W));
    EXPECT_EQ(decH, static_cast<UINT>(H));

    std::vector<uint8_t> decoded(W * H * 4, 0);
    EXPECT_TRUE(SUCCEEDED(frame->CopyPixels(nullptr, W * 4, static_cast<UINT>(decoded.size()), decoded.data())));
    EXPECT_TRUE(std::memcmp(decoded.data(), bgra.data(), bgra.size()) == 0);

    // Verify CF_DIBV5 bottom-up row flip and header.
    std::vector<uint8_t> dib;
    EXPECT_TRUE(BuildDibV5(bgra.data(), W, H, dib));
    EXPECT_EQ(dib.size(), sizeof(BITMAPV5HEADER) + bgra.size());
    BITMAPV5HEADER hdr{};
    std::memcpy(&hdr, dib.data(), sizeof(hdr));
    EXPECT_EQ(hdr.bV5Width, W);
    EXPECT_EQ(hdr.bV5Height, H);
    EXPECT_EQ(hdr.bV5BitCount, 32);
    EXPECT_EQ(hdr.bV5Compression, static_cast<DWORD>(BI_BITFIELDS));
    // Bottom-up row 0 in DIB matches top-down row (H - 1).
    const uint8_t* dibRow0 = dib.data() + sizeof(BITMAPV5HEADER);
    const uint8_t* srcLastRow = bgra.data() + static_cast<size_t>(H - 1) * W * 4;
    EXPECT_TRUE(std::memcmp(dibRow0, srcLastRow, W * 4) == 0);

    // Verify default screenshot naming format: "Screenshot YYYY-MM-DD HHMMSS.png".
    const std::wstring genPath = GenerateScreenshotPath(L"C:\\Temp\\Snaps");
    const std::wstring fileName = std::filesystem::path(genPath).filename().wstring();
    EXPECT_TRUE(fileName.rfind(L"Screenshot ", 0) == 0);
    EXPECT_EQ(fileName.size(), std::wstring(L"Screenshot YYYY-MM-DD HHMMSS.png").size());
    EXPECT_EQ(fileName[21], L' ');
    EXPECT_TRUE(fileName.find(L'_') == std::wstring::npos);
    EXPECT_EQ(fileName.substr(fileName.size() - 4), L".png");
}

void TestMultiMonitorCropping() {
    using namespace ksnap;

    DesktopSnapshot snap;
    snap.virtualBounds = { -10, 0, 10, 4 };

    MonitorCapture leftMon;
    leftMon.bounds = { -10, 0, 0, 4 };
    leftMon.bgra.assign(10 * 4 * 4, 0);
    for (size_t i = 0; i < leftMon.bgra.size(); i += 4) {
        leftMon.bgra[i + 0] = 200; // Blue on left monitor
        leftMon.bgra[i + 3] = 255;
    }

    MonitorCapture rightMon;
    rightMon.bounds = { 0, 0, 10, 4 };
    rightMon.bgra.assign(10 * 4 * 4, 0);
    for (size_t i = 0; i < rightMon.bgra.size(); i += 4) {
        rightMon.bgra[i + 2] = 220; // Red on right monitor
        rightMon.bgra[i + 3] = 255;
    }

    snap.monitors.push_back(std::move(leftMon));
    snap.monitors.push_back(std::move(rightMon));

    const Rect cross{ -2, 1, 2, 3 }; // 4x2 spanning x=[-2..0) from leftMon and [0..2) from rightMon
    const std::vector<uint8_t> cropped = snap.cropBgra(cross);
    EXPECT_EQ(cropped.size(), static_cast<size_t>(4 * 2 * 4));
    // Pixel (0, 0) in crop -> leftMon (blue=200, red=0)
    EXPECT_EQ(cropped[0], 200);
    EXPECT_EQ(cropped[2], 0);
    // Pixel (2, 0) in crop -> rightMon (blue=0, red=220)
    EXPECT_EQ(cropped[2 * 4 + 0], 0);
    EXPECT_EQ(cropped[2 * 4 + 2], 220);
}

void TestThemeAndCompactToolbar() {
    using namespace ksnap;

    const OverlayTheme light = BuildOverlayTheme(true, true);
    EXPECT_TRUE(light.isLight);
    EXPECT_TRUE(light.panelSurface.r > 0.85f);
    EXPECT_TRUE(light.textPrimary.r < 0.20f);

    const OverlayTheme dark = BuildOverlayTheme(false, true);
    EXPECT_TRUE(!dark.isLight);
    EXPECT_TRUE(dark.panelSurface.r < 0.25f);
    EXPECT_TRUE(dark.textPrimary.r > 0.90f);

    const OverlayTheme opaqueLight = BuildOverlayTheme(true, false);
    EXPECT_TRUE(!opaqueLight.enableTransparency);
    EXPECT_TRUE(std::fabs(opaqueLight.panelSurface.a - 1.0f) < 1e-5f);

    MonitorCapture mon;
    mon.bounds = { 0, 0, 1920, 1080 };
    mon.dpiX = 96;
    const ToolbarLayout tb = ComputeToolbarLayout(mon);
    EXPECT_EQ(tb.buttons.size(), static_cast<size_t>(7));
    EXPECT_TRUE(tb.pillRect.width() < 320);
    EXPECT_TRUE(tb.pillRect.height() <= 48);
    EXPECT_EQ(tb.buttons[0].id, OverlayControlId::ToggleSnip);
    EXPECT_EQ(tb.buttons[1].id, OverlayControlId::ToggleVideo);
    EXPECT_EQ(tb.buttons[2].id, OverlayControlId::FormDropdown);
    EXPECT_EQ(tb.buttons[3].id, OverlayControlId::ToggleMarkup);
    EXPECT_EQ(tb.buttons[4].id, OverlayControlId::ModeColorPicker);
    EXPECT_EQ(tb.buttons[5].id, OverlayControlId::ToggleTextExtract);
    EXPECT_EQ(tb.buttons[6].id, OverlayControlId::ToolbarClose);
    EXPECT_TRUE(tb.segmentTrackRect.contains({ tb.buttons[0].rect.left + 1, tb.buttons[0].rect.top + 1 }));
    EXPECT_TRUE(tb.segmentTrackRect.contains({ tb.buttons[1].rect.right - 1, tb.buttons[1].rect.bottom - 1 }));

    const FormDropdownLayout dl = ComputeFormDropdownLayout(mon);
    EXPECT_EQ(dl.items.size(), static_cast<size_t>(4));
    EXPECT_EQ(dl.items[0].id, OverlayControlId::FormMenuRectangle);
    EXPECT_EQ(dl.items[1].id, OverlayControlId::FormMenuWindow);
    EXPECT_EQ(dl.items[2].id, OverlayControlId::FormMenuFullScreen);
    EXPECT_EQ(dl.items[3].id, OverlayControlId::FormMenuFreeform);

    const TextExtractBarLayout tel = ComputeTextExtractBarLayout(mon);
    EXPECT_EQ(tel.buttons.size(), static_cast<size_t>(5));
    EXPECT_EQ(tel.buttons[0].id, OverlayControlId::TextBarBack);
    EXPECT_EQ(tel.buttons[1].id, OverlayControlId::TextBarCopyAll);
    EXPECT_EQ(tel.buttons[2].id, OverlayControlId::TextBarCopySelected);
    EXPECT_EQ(tel.buttons[3].id, OverlayControlId::TextBarRemoveLineBreaks);
    EXPECT_EQ(tel.buttons[4].id, OverlayControlId::ToolbarClose);
}

void TestColorPicker() {
    using namespace ksnap;

    EXPECT_EQ(RgbToHsl({ 255, 0, 0 }), (HslColor{ 0, 100, 50 }));
    EXPECT_EQ(RgbToHsl({ 0, 255, 0 }), (HslColor{ 120, 100, 50 }));
    EXPECT_EQ(RgbToHsl({ 0, 0, 255 }), (HslColor{ 240, 100, 50 }));
    EXPECT_EQ(RgbToHsl({ 255, 255, 255 }), (HslColor{ 0, 0, 100 }));
    EXPECT_EQ(RgbToHsl({ 0, 0, 0 }), (HslColor{ 0, 0, 0 }));

    EXPECT_EQ(FormatColor({ 0x60, 0xCD, 0xFF }, ColorFormat::Hex), L"#60CDFF");
    EXPECT_EQ(FormatColor({ 96, 205, 255 }, ColorFormat::Rgb), L"rgb(96, 205, 255)");
    EXPECT_EQ(CycleColorFormat(ColorFormat::Hex), ColorFormat::Rgb);
    EXPECT_EQ(CycleColorFormat(ColorFormat::Rgb), ColorFormat::Hsl);
    EXPECT_EQ(CycleColorFormat(ColorFormat::Hsl), ColorFormat::Hex);

    DesktopSnapshot snap;
    MonitorCapture leftMon;
    leftMon.bounds = { -10, 0, 0, 4 };
    leftMon.bgra.assign(10 * 4 * 4, 0);
    // Pixel (-5, 2) => local (5, 2)
    const size_t idx = (2 * 10 + 5) * 4;
    leftMon.bgra[idx + 0] = 0x11;
    leftMon.bgra[idx + 1] = 0x22;
    leftMon.bgra[idx + 2] = 0x33;
    leftMon.bgra[idx + 3] = 255;
    snap.monitors.push_back(std::move(leftMon));

    uint8_t r = 0, g = 0, b = 0;
    EXPECT_TRUE(snap.samplePixelRgb({ -5, 2 }, r, g, b));
    EXPECT_EQ(r, 0x33);
    EXPECT_EQ(g, 0x22);
    EXPECT_EQ(b, 0x11);
    EXPECT_TRUE(!snap.samplePixelRgb({ 100, 100 }, r, g, b));
}

void TestFreeformMask() {
    using namespace ksnap;

    const std::vector<Point> poly = { { 12, 12 }, { 28, 12 }, { 28, 28 }, { 12, 28 } };
    const Rect b = ComputePolygonBounds(poly);
    EXPECT_EQ(b, (Rect{ 12, 12, 29, 29 }));

    constexpr int W = 40;
    constexpr int H = 40;
    std::vector<uint8_t> bgra(W * H * 4, 255);
    ApplyPolygonAlphaMask(bgra, W, H, { 0, 0 }, poly);

    // Interior pixel (20, 20) stays opaque.
    EXPECT_EQ(bgra[(20 * W + 20) * 4 + 3], 255);
    // Exterior pixel (2, 2) becomes transparent.
    EXPECT_EQ(bgra[(2 * W + 2) * 4 + 3], 0);
    EXPECT_EQ(bgra[(2 * W + 2) * 4 + 0], 0);

    // PNG round-trip preserves transparent exterior pixels.
    std::vector<uint8_t> png;
    EXPECT_TRUE(EncodePngWic(bgra.data(), W, H, png));
    ComPtr<IWICImagingFactory> factory;
    EXPECT_TRUE(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))));
    ComPtr<IWICStream> stream;
    EXPECT_TRUE(SUCCEEDED(factory->CreateStream(&stream)));
    EXPECT_TRUE(SUCCEEDED(stream->InitializeFromMemory(png.data(), static_cast<DWORD>(png.size()))));
    ComPtr<IWICBitmapDecoder> decoder;
    EXPECT_TRUE(SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)));
    ComPtr<IWICBitmapFrameDecode> frame;
    EXPECT_TRUE(SUCCEEDED(decoder->GetFrame(0, &frame)));
    std::vector<uint8_t> decoded(W * H * 4, 123);
    EXPECT_TRUE(SUCCEEDED(frame->CopyPixels(nullptr, W * 4, static_cast<UINT>(decoded.size()), decoded.data())));
    EXPECT_EQ(decoded[(20 * W + 20) * 4 + 3], 255);
    EXPECT_EQ(decoded[(2 * W + 2) * 4 + 3], 0);
}

void TestMarkupStackAndDrawHold() {
    using namespace ksnap;

    MarkupStack stack;
    EXPECT_TRUE(!stack.canUndo());
    MarkupStroke s1;
    s1.tool = MarkupTool::Pen;
    stack.push(s1);
    EXPECT_TRUE(stack.canUndo());
    EXPECT_EQ(stack.strokes().size(), static_cast<size_t>(1));
    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(stack.strokes().size(), static_cast<size_t>(0));
    EXPECT_TRUE(stack.canRedo());
    EXPECT_TRUE(stack.redo());
    EXPECT_EQ(stack.strokes().size(), static_cast<size_t>(1));

    // Straight line Draw & Hold recognition.
    MarkupStroke lineStroke;
    std::vector<PointF> linePts;
    for (int i = 0; i <= 20; ++i) {
        linePts.push_back({ static_cast<float>(i * 10), 100.0f + ((i % 2) ? 1.5f : -1.5f) });
    }
    EXPECT_TRUE(TryRecognizeDrawAndHoldShape(linePts, lineStroke));
    EXPECT_EQ(lineStroke.snappedKind, SnappedShapeKind::Line);

    // Closed rectangle Draw & Hold recognition.
    MarkupStroke rectStroke;
    std::vector<PointF> rectPts;
    for (int x = 10; x <= 110; x += 10) rectPts.push_back({ static_cast<float>(x), 10.0f });
    for (int y = 20; y <= 90; y += 10) rectPts.push_back({ 110.0f, static_cast<float>(y) });
    for (int x = 100; x >= 10; x -= 10) rectPts.push_back({ static_cast<float>(x), 90.0f });
    for (int y = 80; y >= 10; y -= 10) rectPts.push_back({ 10.0f, static_cast<float>(y) });
    EXPECT_TRUE(TryRecognizeDrawAndHoldShape(rectPts, rectStroke));
    EXPECT_EQ(rectStroke.snappedKind, SnappedShapeKind::Rectangle);

    // Closed circle/ellipse Draw & Hold recognition.
    MarkupStroke ellStroke;
    std::vector<PointF> ellPts;
    for (int a = 0; a <= 36; ++a) {
        const float rad = static_cast<float>(a) * 6.283185f / 36.0f;
        ellPts.push_back({ 200.0f + 50.0f * std::cos(rad), 200.0f + 40.0f * std::sin(rad) });
    }
    EXPECT_TRUE(TryRecognizeDrawAndHoldShape(ellPts, ellStroke));
    EXPECT_EQ(ellStroke.snappedKind, SnappedShapeKind::Ellipse);

    // Zig-zag squiggle should NOT false-snap.
    MarkupStroke squiggle;
    std::vector<PointF> zigPts;
    for (int i = 0; i < 16; ++i) {
        zigPts.push_back({ static_cast<float>(i * 15), (i % 2) ? 20.0f : 90.0f });
    }
    EXPECT_TRUE(!TryRecognizeDrawAndHoldShape(zigPts, squiggle));
}

void TestMarkupFlattenAndRedaction() {
    using namespace ksnap;

    constexpr int W = 80;
    constexpr int H = 80;
    std::vector<uint8_t> bgra(W * H * 4, 0);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const size_t i = (static_cast<size_t>(y) * W + x) * 4;
            bgra[i + 0] = static_cast<uint8_t>((x * 3) % 255);
            bgra[i + 1] = static_cast<uint8_t>((y * 3) % 255);
            bgra[i + 2] = 240;
            bgra[i + 3] = 255;
        }
    }

    const std::vector<uint8_t> original = bgra;
    MarkupStroke mosaic;
    mosaic.tool = MarkupTool::Mosaic;
    mosaic.bounds = { 10.0f, 10.0f, 34.0f, 34.0f };

    MarkupStroke pen;
    pen.tool = MarkupTool::Pen;
    pen.color = D2D1::ColorF(0.0f, 1.0f, 0.0f, 1.0f);
    pen.strokeWidth = 4.0f;
    pen.points = { { 45.0f, 45.0f }, { 70.0f, 70.0f } };

    MarkupStroke hi;
    hi.tool = MarkupTool::Highlighter;
    hi.color = D2D1::ColorF(1.0f, 1.0f, 0.0f, 1.0f);
    hi.strokeWidth = 3.0f;
    hi.points = { { 45.0f, 15.0f }, { 70.0f, 15.0f } };

    EXPECT_TRUE(FlattenMarkupOntoBgra(bgra, W, H, { 0, 0 }, { mosaic, hi, pen }));
    // Outside all strokes (0, 0) remains unchanged.
    EXPECT_TRUE(std::memcmp(&bgra[0], &original[0], 4) == 0);
    // Inside pen stroke (55, 55) turned green.
    const size_t penIdx = (55 * W + 55) * 4;
    EXPECT_TRUE(bgra[penIdx + 1] > 200 && bgra[penIdx + 2] < 50);
    // Inside mosaic rect (12, 12) pixels were destructively changed.
    bool mosaicChanged = false;
    for (int y = 10; y < 34; ++y) {
        for (int x = 10; x < 34; ++x) {
            const size_t idx = (static_cast<size_t>(y) * W + x) * 4;
            if (std::memcmp(&bgra[idx], &original[idx], 4) != 0) {
                mosaicChanged = true;
                break;
            }
        }
    }
    EXPECT_TRUE(mosaicChanged);
}

void TestLazyWinrtOcr() {
    using namespace ksnap;

    // Render crisp high-contrast black text on white BGRA bitmap via DirectWrite + WIC.
    constexpr int W = 360;
    constexpr int H = 96;
    ComPtr<IWICImagingFactory> wicFactory;
    EXPECT_TRUE(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory))));
    ComPtr<IWICBitmap> bmp;
    EXPECT_TRUE(SUCCEEDED(wicFactory->CreateBitmap(W, H, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp)));
    ComPtr<ID2D1Factory> d2dFactory;
    EXPECT_TRUE(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf())));
    ComPtr<ID2D1RenderTarget> rt;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    EXPECT_TRUE(SUCCEEDED(d2dFactory->CreateWicBitmapRenderTarget(bmp.Get(), &props, &rt)));
    ComPtr<IDWriteFactory> dwFactory;
    EXPECT_TRUE(SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwFactory)));
    ComPtr<IDWriteTextFormat> fmt;
    EXPECT_TRUE(SUCCEEDED(dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 32.0f, L"", &fmt)));
    ComPtr<ID2D1SolidColorBrush> blackBrush;
    rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &blackBrush);
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(1, 1, 1, 1));
    const std::wstring sample = L"HELLO SNAP";
    rt->DrawText(sample.c_str(), static_cast<UINT32>(sample.size()), fmt.Get(), D2D1::RectF(20, 20, 340, 80), blackBrush.Get());
    EXPECT_TRUE(SUCCEEDED(rt->EndDraw()));

    std::vector<uint8_t> bgra(W * H * 4);
    EXPECT_TRUE(SUCCEEDED(bmp->CopyPixels(nullptr, W * 4, static_cast<UINT>(bgra.size()), bgra.data())));

    const OcrOutcome ocr = ExtractTextFromBgra(bgra.data(), W, H, { 100, 200 });
    if (ocr.status == OcrStatus::Success) {
        wprintf(L"[INFO] WinRT OCR extracted: \"%ls\" (%zu line(s))\n", ocr.text.c_str(), ocr.lines.size());
        EXPECT_TRUE(ocr.text.find(L"HELLO") != std::wstring::npos || ocr.text.find(L"SNAP") != std::wstring::npos);
        EXPECT_TRUE(!ocr.lines.empty());
        EXPECT_TRUE(!ocr.lines[0].words.empty());
        EXPECT_TRUE(ocr.lines[0].words[0].bounds.left >= 100 && ocr.lines[0].words[0].bounds.top >= 200);
        EXPECT_TRUE(ocr.lines[0].words[0].bounds.right <= 100 + W && ocr.lines[0].words[0].bounds.bottom <= 200 + H);
    } else {
        wprintf(L"[INFO] WinRT OCR status=%d message=\"%ls\"\n", static_cast<int>(ocr.status), ocr.message.c_str());
        EXPECT_TRUE(ocr.status == OcrStatus::NoLanguagePack);
        EXPECT_TRUE(!ocr.message.empty());
    }

    // Dark-mode small UI font test (14px light text on dark #1E1E1E background).
    {
        constexpr int DW = 260;
        constexpr int DH = 52;
        ComPtr<IWICBitmap> dBmp;
        EXPECT_TRUE(SUCCEEDED(wicFactory->CreateBitmap(DW, DH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &dBmp)));
        ComPtr<ID2D1RenderTarget> dRt;
        EXPECT_TRUE(SUCCEEDED(d2dFactory->CreateWicBitmapRenderTarget(dBmp.Get(), &props, &dRt)));
        ComPtr<IDWriteTextFormat> smallFmt;
        EXPECT_TRUE(SUCCEEDED(dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"", &smallFmt)));
        ComPtr<ID2D1SolidColorBrush> lightBrush;
        dRt->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.95f, 0.96f, 1.0f), &lightBrush);
        dRt->BeginDraw();
        dRt->Clear(D2D1::ColorF(0x1E / 255.0f, 0x1E / 255.0f, 0x1E / 255.0f, 1.0f));
        const std::wstring darkSample = L"EXTRACT TEXT 2026";
        dRt->DrawText(darkSample.c_str(), static_cast<UINT32>(darkSample.size()), smallFmt.Get(), D2D1::RectF(12, 12, 248, 42), lightBrush.Get());
        EXPECT_TRUE(SUCCEEDED(dRt->EndDraw()));

        std::vector<uint8_t> dBgra(DW * DH * 4);
        EXPECT_TRUE(SUCCEEDED(dBmp->CopyPixels(nullptr, DW * 4, static_cast<UINT>(dBgra.size()), dBgra.data())));
        const OcrOutcome darkOcr = ExtractTextFromBgra(dBgra.data(), DW, DH);
        if (darkOcr.status == OcrStatus::Success) {
            wprintf(L"[INFO] Dark-mode 14px WinRT OCR extracted: \"%ls\"\n", darkOcr.text.c_str());
            EXPECT_TRUE(darkOcr.text.find(L"EXTRACT") != std::wstring::npos || darkOcr.text.find(L"2026") != std::wstring::npos);
        }
    }

    // FormatOcrWords helper checks (line breaks vs single-line, selected word mask).
    {
        std::vector<OcrLineBox> mockLines(2);
        mockLines[0].text = L"Hello world";
        mockLines[0].words = { { L"Hello", {}, 0, 0 }, { L"world", {}, 0, 1 } };
        mockLines[1].text = L"Second line";
        mockLines[1].words = { { L"Second", {}, 1, 0 }, { L"line", {}, 1, 1 } };

        EXPECT_EQ(FormatOcrWords(mockLines, nullptr, false), L"Hello world\r\nSecond line");
        EXPECT_EQ(FormatOcrWords(mockLines, nullptr, true), L"Hello world Second line");
        const std::vector<bool> mask = { false, true, true, false };
        EXPECT_EQ(FormatOcrWords(mockLines, &mask, false), L"world\r\nSecond");
        EXPECT_EQ(FormatOcrWords(mockLines, &mask, true), L"world Second");
    }
}

void TestClipboardText() {
    using namespace ksnap;
    EXPECT_TRUE(CopyTextToClipboard(L"#60CDFF"));
    EXPECT_TRUE(OpenClipboard(nullptr));
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    EXPECT_TRUE(hData != nullptr);
    if (hData) {
        const wchar_t* locked = static_cast<const wchar_t*>(GlobalLock(hData));
        EXPECT_TRUE(locked != nullptr);
        if (locked) {
            EXPECT_EQ(std::wstring(locked), L"#60CDFF");
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
}

void TestEvenDimensionSnapping() {
    using namespace ksnap;

    const Rect bounds{ -2560, 0, 2560, 1600 };
    const Rect odd1 = SnapRectToEvenDimensions({ -201, 101, 100, 300 }, bounds); // 301x199 -> 302x200
    EXPECT_EQ(odd1.width() % 2, 0);
    EXPECT_EQ(odd1.height() % 2, 0);
    EXPECT_EQ(odd1.width(), 302);
    EXPECT_EQ(odd1.height(), 200);

    // Edge-touching odd selection should still snap cleanly inside bounds.
    const Rect oddEdge = SnapRectToEvenDimensions({ 2559 - 101, 1600 - 101, 2560, 1600 }, bounds);
    EXPECT_EQ(oddEdge.width() % 2, 0);
    EXPECT_EQ(oddEdge.height() % 2, 0);
    EXPECT_TRUE(oddEdge.right <= bounds.right && oddEdge.bottom <= bounds.bottom);
    EXPECT_TRUE(oddEdge.left >= bounds.left && oddEdge.top >= bounds.top);

    // Tiny 3x5 selection expands to minimum 16x16 even dimensions.
    const Rect tiny = SnapRectToEvenDimensions({ 10, 10, 13, 15 }, bounds);
    EXPECT_EQ(tiny.width(), 16);
    EXPECT_EQ(tiny.height(), 16);
}

void TestAudioResampleAndMix() {
    using namespace ksnap;

    // 44.1 kHz mono (441 frames = 10 ms) -> 48 kHz stereo (~480 frames = 960 floats)
    std::vector<float> mono441(441, 0.5f);
    std::vector<float> stereo48;
    ResampleAndDownmixToStereo48k(mono441.data(), mono441.size(), 1, 44100, stereo48);
    EXPECT_EQ(stereo48.size(), static_cast<size_t>(480 * 2));
    EXPECT_TRUE(std::fabs(stereo48[0] - 0.5f) < 1e-4f);
    EXPECT_TRUE(std::fabs(stereo48[1] - 0.5f) < 1e-4f);

    // Additive mix clamps cleanly and outputs silence when both disabled.
    std::vector<float> sys(16, 0.75f);
    std::vector<float> mic(16, 0.75f);
    std::vector<int16_t> out(16, 0);
    MixStreamsToPcm16(sys.data(), mic.data(), 8, true, true, out.data());
    EXPECT_EQ(out[0], 32767);

    MixStreamsToPcm16(sys.data(), mic.data(), 8, false, false, out.data());
    EXPECT_EQ(out[0], 0);
}

void TestCpuNv12Conversion() {
    using namespace ksnap;

    constexpr int W = 8;
    constexpr int H = 4;
    // White BGRA
    std::vector<uint8_t> white(W * H * 4, 255);
    std::vector<uint8_t> nv12;
    ConvertBgraToNv12Cpu(white.data(), W * 4, W, H, nv12);
    EXPECT_EQ(nv12.size(), static_cast<size_t>(W * H * 3 / 2));
    EXPECT_TRUE(nv12[0] >= 230 && nv12[0] <= 235);
    // Neutral chroma for white (~128)
    EXPECT_TRUE(nv12[W * H] >= 126 && nv12[W * H] <= 130);
}

void TestVideoConfigAndArgs() {
    using namespace ksnap;

    AppConfig cfg;
    cfg.videoSaveFolder = L"D:\\Captures";
    cfg.videoCodec = L"hevc";
    cfg.recordingFps = 30;
    cfg.recordingBitrateKbps = 12000;
    cfg.recordSystemAudio = false;
    cfg.recordMicrophone = true;

    const std::string json = SerializeConfigJson(cfg);
    AppConfig parsed;
    EXPECT_TRUE(ParseConfigJson(json, parsed));
    EXPECT_EQ(parsed.videoSaveFolder, cfg.videoSaveFolder);
    EXPECT_EQ(parsed.videoCodec, cfg.videoCodec);
    EXPECT_EQ(parsed.recordingFps, 30);
    EXPECT_EQ(parsed.recordingBitrateKbps, 12000);
    EXPECT_EQ(parsed.recordSystemAudio, false);
    EXPECT_EQ(parsed.recordMicrophone, true);

    const LaunchOptions recOpts = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--record" });
    EXPECT_TRUE(recOpts.startInRecordMode);

    const LaunchOptions testOpts = ParseLaunchOptions({ L"KerkenezSnap.exe", L"--record-test", L"clip.mp4", L"1500" });
    EXPECT_EQ(testOpts.action, LaunchOptions::Action::RecordTest);
    EXPECT_EQ(testOpts.outputPath, L"clip.mp4");
    EXPECT_EQ(testOpts.recordTestDurationMs, 1500);
}

void TestLiveCaptureSmoke() {
    using namespace ksnap;

    const DesktopSnapshot snap = CaptureDesktopSnapshot();
    EXPECT_TRUE(!snap.monitors.empty());
    EXPECT_TRUE(!snap.virtualBounds.empty());
    for (const auto& mon : snap.monitors) {
        EXPECT_EQ(mon.bgra.size(), static_cast<size_t>(mon.bounds.width()) * static_cast<size_t>(mon.bounds.height()) * 4);
    }

    const auto windows = EnumerateSnapWindows(snap.virtualBounds);
    (void)windows;

    wprintf(
        L"[INFO] Live capture: %zu monitor(s), virtual=(%d,%d,%d,%d), %.2f ms, %zu snap window(s)\n",
        snap.monitors.size(),
        snap.virtualBounds.left,
        snap.virtualBounds.top,
        snap.virtualBounds.right,
        snap.virtualBounds.bottom,
        snap.captureMs,
        windows.size());
    for (size_t i = 0; i < snap.monitors.size(); ++i) {
        const auto& m = snap.monitors[i];
        wprintf(
            L"[INFO]   Monitor %zu (%ls): %dx%d @(%d,%d) dpi=%u dxgi=%s hdr=%s\n",
            i,
            m.deviceName.c_str(),
            m.bounds.width(),
            m.bounds.height(),
            m.bounds.left,
            m.bounds.top,
            m.dpiX,
            m.usedDxgi ? L"true" : L"false",
            m.wasHdr ? L"true" : L"false");
    }
}

} // namespace

int wmain() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    TestGeometry();
    TestConfig();
    TestAppArgs();
    TestInstallerSafety();
    TestStartMenuShortcuts();
    TestHdrTonemapping();
    TestImageExportAndDibV5();
    TestMultiMonitorCropping();
    TestThemeAndCompactToolbar();
    TestColorPicker();
    TestFreeformMask();
    TestMarkupStackAndDrawHold();
    TestMarkupFlattenAndRedaction();
    TestLazyWinrtOcr();
    TestClipboardText();
    TestEvenDimensionSnapping();
    TestAudioResampleAndMix();
    TestCpuNv12Conversion();
    TestVideoConfigAndArgs();
    TestLiveCaptureSmoke();

    CoUninitialize();

    if (g_failures == 0) {
        wprintf(L"ALL TESTS PASSED.\n");
        return 0;
    }
    fwprintf(stderr, L"%d TEST(S) FAILED.\n", g_failures);
    return 1;
}
