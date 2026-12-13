# KerkenezSnap

Lightweight, zero-daemon, launch-on-demand Windows 10/11 screenshot, markup, OCR text extractor, and GPU screen recording utility written in C++20 (~650 KB standalone binary, static CRT, zero external runtime dependencies).

## Highlights

- **Zero-Daemon Lifecycle:** Runs only when invoked, writes clipboard/disk output, and exits cleanly with 0 KB idle RAM/VRAM. Single-instance overlay mutex prevents accidental overlapping captures.
- **Swapchain-Free Fluent Overlay:** Uses software `ID2D1DCRenderTarget` + `BitBlt` (and software Direct2D for the recording HUD) so GPU overlays like NVIDIA App never misidentify the screenshot overlay as a fullscreen 3D game.
- **Per-Monitor DPI Aware (`PerMonitorV2`):** One borderless topmost window per monitor, supporting mixed-DPI scaling and negative virtual-desktop coordinates.
- **Instant Desktop Frame Freeze:** Captures all monitors across adapters via DXGI Desktop Duplication (`IDXGIOutputDuplication` with HDR `R16G16B16A16_FLOAT` -> sRGB tonemapping) and automatic GDI `BitBlt(..., CAPTUREBLT)` fallback before displaying any overlay UI.
- **Windows 11 OEM+ Toolbar:** Native `Segoe Fluent Icons` in exact Win11 order (`Snip | Video` toggle -> Form dropdown [`Rectangle`, `Window`, `Full screen`, `Freeform`] -> `Quick Markup` -> `Color Picker` -> `Text Extractor` | `Close`) with automatic Windows Light/Dark theme detection.
- **Capture Modes:**
  - `1` **Rectangle** (drag to select — immediately copies & saves on release when markup is off; toggle `Ctrl+E` markup to annotate before export)
  - `2` **Window** (hover snaps to non-cloaked windows via `DWMWA_EXTENDED_FRAME_BOUNDS` — click copies & saves immediately unless markup is active)
  - `3` **Full Screen** (click captures hovered monitor; `Shift+Click` captures entire virtual desktop)
  - `4` **Freeform** (lasso polygon capture with transparent exterior alpha in PNG and clipboard `"PNG"` — copies & saves immediately on release when markup is off)
  - `5` **Color Picker** (`11x11` pixel loupe, scroll `1x`-`8x` zoom, `Tab` cycles `HEX` / `RGB` / `HSL`, click copies and exits)
- **Quick Markup (`Ctrl+E`):** Pen, Highlighter (multiply-blended on export), Arrow, Rectangle, Ellipse, Inline Text, destructive Mosaic & Blur Redact, Undo/Redo (`Ctrl+Z` / `Ctrl+Y`), and Draw & Hold shape snapping.
- **Text Extractor (`Ctrl+T` / `--text-extract` / `Win+Shift+T`):** Dedicated OCR UI with parallel multi-monitor WinRT OCR scan, dark-mode contrast fallback, click-drag word selection, marquee selection, `Remove line breaks`, and `Copy all` / `Copy selected`.
- **GPU Screen Recording (`R` / `--record` / `Win+Shift+R`):** `Windows.Graphics.Capture`, GPU `BGRA -> NV12` conversion (`ID3D11VideoContext::VideoProcessorBlt`), Media Foundation H.264/HEVC MP4 encoding, WASAPI Loopback + optional Microphone muxed to 48 kHz stereo AAC, and capture-excluded floating HUD (`WDA_EXCLUDEFROMCAPTURE`).
- **Reliable Clipboard & Disk Output:** Writes concrete `HGLOBAL` buffers for both registered `"PNG"` and `CF_DIBV5` so pasted images survive immediate exit. Regular snips copy to clipboard and auto-save immediately upon selecting an area (`Screenshot YYYY-MM-DD_HH-mm-ss.png` in `<Pictures>\Screenshots`, and `<Videos>\Captures` for `.mp4`), configurable via `%APPDATA%\Kerkenez\snap\config.json`.

## Installation & Portable Usage

KerkenezSnap runs cleanly **portably** (just run `KerkenezSnap.exe`), or you can install it **per-user** (no UAC required) so it appears in **Windows Settings -> Apps -> Installed apps** and the **Start Menu**:

```powershell
# Install to %LOCALAPPDATA%\KerkenezSnap, register Start Menu shortcut,
# Windows Installed Apps (--uninstall), and ms-screenclip protocol handler:
.\KerkenezSnap.exe --install

# Uninstall cleanly (also available directly from Windows Installed Apps):
.\KerkenezSnap.exe --uninstall
```

Add `--quiet` (`-q`) for silent scripting, and `--purge-config` during `--uninstall` to also remove `%APPDATA%\Kerkenez\snap\config.json` (your saved screenshots and videos are never deleted).

### Replacing `Win+Shift+S` / `R` / `T` & `PrtScn` (Opt-In)

- **Windows 11:** Windows 11 routes `Win+Shift+S / R / T` through the `ms-screenclip:` URI protocol. Click **Set as Default** on the setup card (or run `KerkenezSnap.exe --install-ifeo`), then pick **KerkenezSnap** for `MS-SCREENCLIP` in the Windows Default Apps page that opens (zero UAC required).
- **Windows 10 / Legacy:** `--install-ifeo` registers an elevated IFEO debugger hook for `ScreenClippingHost.exe` and `SnippingTool.exe`.
- Revert anytime via `KerkenezSnap.exe --uninstall-ifeo` or `KerkenezSnap.exe --uninstall`.

## Keyboard Shortcuts & CLI

### In Overlay
- `Enter` / `Ctrl+C`: Copy selection to clipboard and exit
- `Ctrl+S`: Save selection as PNG and exit
- `Ctrl+Shift+S`: Copy to clipboard + save PNG and exit
- `1` / `2` / `3` / `4` / `5`: Switch Rectangle / Window / Full Screen / Freeform / Color Picker
- `Ctrl+E`: Toggle Quick Markup (`Ctrl+Z` / `Ctrl+Y` undo/redo, scroll wheel adjusts stroke size)
- `Ctrl+T`: Switch to Text Extractor UI (`Ctrl+A` selects all words, `Ctrl+C` copies selected/all)
- `Tab`: Cycle `HEX` / `RGB` / `HSL` in Color Picker mode (`Scroll` zooms `1x`-`8x`)
- `R`: Toggle Screen Recording mode (`Space` pauses/resumes, `Esc` stops & saves `.mp4`)
- `Arrow` / `Shift+Arrow`: Nudge selection by 1 px / 10 px
- `Esc` / Right-click: Clear active selection, or close overlay

### CLI Verbs
- `KerkenezSnap.exe --mode <rectangle|window|freeform|fullscreen|colorpicker>`
- `KerkenezSnap.exe --record`
- `KerkenezSnap.exe --text-extract`
- `KerkenezSnap.exe --uri <ms-screenclip:...>`
- `KerkenezSnap.exe --theme <system|light|dark>`
- `KerkenezSnap.exe --capture-fullscreen [output.png]`
- `KerkenezSnap.exe --capture-clipboard`
- `KerkenezSnap.exe --record-test [output.mp4] [durationMs]`
- `KerkenezSnap.exe --install [--quiet]` / `--uninstall [--quiet] [--purge-config]`
- `KerkenezSnap.exe --install-ifeo` / `--uninstall-ifeo` / `--ifeo-status`
- `KerkenezSnap.exe --create-shortcut` / `--reset-ifeo-prompt` / `--version`

## Build, Test & Package

Requires Visual Studio 2022 / Build Tools (MSVC x64) + Windows 10/11 SDK + CMake + Ninja:

```powershell
.\build.ps1 -Config Release -Test -Package
```

- Output executable: `build\Release\KerkenezSnap.exe`
- Release archive & checksums: `dist\KerkenezSnap-v0.1.1-win64.zip`, `dist\SHA256SUMS.txt`

## License

MIT License — see [LICENSE](LICENSE).
