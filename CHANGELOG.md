# Changelog

All notable changes to KerkenezSnap will be documented in this file.

## [0.2.2] - 2026-12-29

### Changed & Improved
- **Standardized Start Menu Shortcut Path (KT-267):** Moved the per-user Start Menu shortcut created by `--install` / `--create-shortcut` to `%APPDATA%\Microsoft\Windows\Start Menu\Programs\Kerkenez\Kerkenez Snap.lnk` to match the Kerkenez suite and Kerkenez Installer conventions, automatically cleaning up any legacy top-level `Programs\KerkenezSnap.lnk` shortcut on install/update and uninstall (removing the `Kerkenez` folder on uninstall only when empty).

## [0.2.1] - 2026-12-13

### Changed & Improved
- **Selection Magnifying Glass Removed in Favor of Color Picker Zoom:** Removed the magnifying glass overlay while dragging/selecting areas so screen selection remains unobstructed (`showMagnifierOnResize = false` by default). The zoom loupe remains dedicated to **Color Picker** mode (`5`).
- **Smoother 1:1 Color Picker Loupe Tracking:** Fixed timer reset starvation during mouse movement and switched to 1:1 cursor tracking with smooth edge-flip offset transitions and active-monitor redraw.

## [0.2.0] - 2026-12-13

### Improved
- **Smoother Windows 11 Fluent UI Transitions:**
  - **Form Dropdown:** Added WinUI-style eased vertical unfold, slide, and opacity fade animations on open and close.
  - **Quick Markup Toolbar (`Ctrl+E`):** Added smooth slide-down and fade reveal/dismiss transitions when toggling annotation tools.
  - **Text Extractor (`Ctrl+T`):** Added smooth backdrop scrim and toolbar entry animation, a pulsing accent indicator while scanning screen text, and smooth fade-in of detected OCR word highlights across monitors.
  - **Color Picker & Magnifier Loupe:** Added smooth exponential position glide tracking the cursor plus eased fade-in/out transitions without adding input lag.

## [0.1.1] - 2026-12-13

### Changed
- **Instant Copy + Save on Screen Snip:** Regular snips (`Rectangle`, `Window`, `Freeform`, `Full Screen`) now immediately copy to the clipboard and save to disk as soon as the user finishes selecting the area/window (`instantCopyOnRelease = true`, `autoSaveToDisk = true`), instead of showing a secondary confirmation bar. Toggle Quick Markup (`Ctrl+E`) beforehand if you want to annotate/adjust handles first.
- **Screenshot Filename Format:** Changed default saved screenshot filenames from `KerkenezSnap_YYYY-MM-DD_HH-mm-ss.png` to `Screenshot YYYY-MM-DD_HH-mm-ss.png`.

## [0.1.0] - 2026-12-13

### Added
- **Zero-Daemon Screenshot Overlay:** Instant multi-monitor capture via DXGI Desktop Duplication (`IDXGIOutputDuplication` with HDR `R16G16B16A16_FLOAT` to sRGB tonemapping) and GDI `BitBlt(..., CAPTUREBLT)` fallback, frozen before creating overlay windows.
- **OEM+ Windows 11 Fluent UI:** Auto Light/Dark desktop theme detection, `Segoe Fluent Icons`, `Snip | Video` toggle, `Rectangle` / `Window` / `Full screen` / `Freeform` dropdown, `Quick Markup`, `Color Picker`, and `Text Extractor`.
- **Swapchain-Free Overlay Rendering:** Uses software `ID2D1DCRenderTarget` + quarter-resolution blur + `BitBlt` (and software Direct2D for the recording HUD) so GPU overlays/monitors (such as NVIDIA App) do not misclassify the capture overlay as a 3D game.
- **Quick Markup & Redaction:** Pen, multiply-blended Highlighter, Arrow, Rectangle, Ellipse, Inline Text, destructive Mosaic and Box-Blur Redaction, Undo/Redo (`Ctrl+Z` / `Ctrl+Y`), and Draw & Hold shape recognition.
- **Text Extractor (WinRT OCR):** Parallel multi-monitor `Windows.Media.Ocr` scan with padding, cubic upscaling, dark-mode inversion fallback, click-drag word selection, marquee selection, and `Remove line breaks`.
- **GPU Screen Recording:** `Windows.Graphics.Capture`, GPU `BGRA -> NV12` conversion (`ID3D11VideoContext::VideoProcessorBlt`), Media Foundation H.264/HEVC MP4 encoding, WASAPI Loopback + Microphone 48 kHz AAC muxing, and `WDA_EXCLUDEFROMCAPTURE` floating HUD.
- **Per-User Install & Uninstall (`--install` / `--uninstall`):** Single-EXE portable mode or one-command per-user install to `%LOCALAPPDATA%\KerkenezSnap` with Windows Installed Apps registration, Start Menu shortcut, clean uninstaller, and zero-UAC `ms-screenclip:` protocol setup for Windows 11 (`Win+Shift+S / R / T`), plus legacy IFEO support.
