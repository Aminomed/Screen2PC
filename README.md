<div align="center">

<img src="src/common/assets/Screen2PC.ico" width="72" height="72" alt="Screen2PC Logo" />

# Screen2PC

**Turn your Gaming PC's monitors, HDR display, speakers, mouse & keyboard into an ultra-low-latency wireless extension for your Windows Laptop — 100% local LAN, zero cloud, zero PC drivers.**

**Language:** **English** | [Deutsch](README.de.md)

[![Build & Test](https://github.com/Aminomed/Screen2PC/actions/workflows/ci.yml/badge.svg)](https://github.com/Aminomed/Screen2PC/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/Aminomed/Screen2PC?label=Download)](https://github.com/Aminomed/Screen2PC/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0078D6)
![Language](https://img.shields.io/badge/C%2B%2B-20%20(Zero%20Runtimes)-orange)

</div>

---

## Why Screen2PC?

Windows *Wireless Display / Miracast* often suffers from Wi-Fi Direct connection drops, 30/60 Hz caps, no multi-monitor HDR support, and noticeable input lag. **Screen2PC** solves this over your existing local network (Wi-Fi / Gigabit LAN):

* **Your PC stays 100% driver-free & anti-cheat safe:** `Screen2PC.Receiver.exe` runs purely in User-Mode. It installs **zero** kernel/UMDF drivers, **zero** global hooks (`SetWindowsHookEx`), and requires **no** Windows Test-Signing.
* **Your Laptop gets 1–2 real virtual monitors (`IddCx 1.2` + Hardware Cursor):** Windows sees your PC's monitors (e.g. `2560×1440 @ 170 Hz HDR` + `1920×1080 @ 75 Hz SDR`) as native extended displays with hardware cursor support — or mirrors your Laptop screen completely driver-free.
* **Featherweight Pure C++20:** No Electron, no .NET runtime, no WebView2 (tiny memory footprint, instant startup, zero GC micro-stutters).

---

## Supported PCs, Laptops & Hardware Requirements

Screen2PC runs on almost any modern **64-bit Windows 10/11 PC and Laptop** in the same local network, while automatically unlocking vendor-specific GPU fast paths where available:

| Component | Laptop (Sender — `Screen2PC.Sender.exe`) | Gaming / Desktop PC (Receiver — `Screen2PC.Receiver.exe`) |
| :--- | :--- | :--- |
| **Operating System** | **Windows 10 x64 (1809+ / Build 17763+)** or **Windows 11 x64** *(Win 11 recommended)* | **Windows 10 x64 (1809+)** or **Windows 11 x64** *(100% portable & driver-free)* |
| **CPU / Architecture** | Any `x64` Intel or AMD processor *(ARM64 & 32-bit x86 are not supported)* | Any `x64` Intel or AMD processor *(ARM64 & 32-bit x86 are not supported)* |
| **RAM** | **4 GB+ RAM** *(runs smoothly on 8 GB ultrabooks/laptops)* | **4 GB+ RAM** *(app footprint only a few MB)* |
| **GPU & Codecs** | **Any Direct3D 11 (`cs_5_0`) GPU:**<br>• **AMD Ryzen / Radeon iGPU & dGPU:** Direct **AMD AMF (`amfrt64.dll`)** for `H.264`, `HEVC` & **`HEVC 10-Bit (P010)`** + `cs_5_0` GPU color conversion & idle-skip.<br>• **Intel UHD / Iris Xe / Arc & Nvidia GeForce/RTX:** Hardware **Media Foundation MFT** (QuickSync / NVENC) for `H.264`/`HEVC` + GPU Compute **`Delta Lossless (DLT3)`**.<br>• **Basic GPUs without HW HEVC:** Automatic fallback to `H.264`, software MFT, or `Delta Lossless`. | **Any Direct3D 11 (`11_0` / `11_1`) GPU:**<br>• **Nvidia GTX / RTX:** Direct **NVDEC (`nvcuvid.dll`)** zero-delay hardware decoding for `H.264`, `HEVC 8-Bit` & **`HEVC 10-Bit (P016 → P010)`** — *no Microsoft Store HEVC Extension needed!*<br>• **AMD Radeon / Intel UHD / Iris Xe / Arc:** Zero-copy **DXVA2 / Media Foundation** hardware decoding + direct `NV12`/`P010` → `scRGB` shader.<br>• **Monitors:** 1–2 SDR or **HDR10** monitors; **G-Sync Compatible / FreeSync** supported in Smooth mode. |
| **Network** | Same local subnet (**Wi-Fi 5/6/6E** or LAN) | Same local subnet (**Gigabit Ethernet** recommended, or fast Wi-Fi) |
| **Permissions** | **Admin once** to install the `IddCx` virtual display driver *(Mirror mode works without driver)* | **Standard user** sufficient *(optional Admin once for Windows Firewall ports / installer)* |
| **Audio (Optional)** | Any Windows playback device *(captured via WASAPI Loopback)* | Any Windows speakers/headset *(rendered via WASAPI Shared)* |

---

## Screenshots

> *Note: Screenshots below depict the earlier v1.5 UI; **Screen2PC `v2.0.0`** introduces a completely redesigned **Windows 11 Mica + Direct2D/DirectWrite 5-tab interface** (`Dashboard`, `Monitors`, `File Transfer`, `Settings`, `Diagnostics`) with 4 live KPI sparklines, 1-click Desktop Profiles, inline monitor color calibration, Wake-on-LAN, interactive hotkey capture, and a 10-control auto-hide frosted Quick-HUD.*

| PC Receiver — Overview & Live Telemetry | Laptop Sender — Connection & Live Quality |
| :---: | :---: |
| ![Receiver Overview](docs/images/receiver-overview.png) | ![Sender Connection](docs/images/sender-connection.png) |

| PC Receiver — Drag & Drop File/Folder Transfer | Laptop Sender — Power, Lid-Close & KVM Settings |
| :---: | :---: |
| ![Receiver Transfer](docs/images/receiver-transfer.png) | ![Sender Settings](docs/images/sender-settings.png) |

| In-Stream Quick-HUD (`FPS \| Latency \| Mbps \| Codec \| KVM`) | PC Receiver — Settings & Overlay Toggles |
| :---: | :---: |
| ![In-Stream Quick-HUD](docs/images/stream-hud.png) | ![Receiver Settings](docs/images/receiver-settings.png) |

---

## Key Features

* **Windows 11 Mica + Direct2D/DirectWrite 5-Tab UI (`v2.0.0`):** Hardware-accelerated, flicker-free Win11 Mica UI (`Dashboard`, `Monitors`, `File Transfer`, `Settings`, `Diagnostics`) with **System / Dark / Light** theme switching, **Auto / EN / DE** language switching, **4 live KPI Sparklines** (`FPS`, `Encode/Decode Latency`, `Bitrate`, `Jitter / FEC`), and an embedded diagnostic log viewer.
* **1 to 2 Virtual Displays (`IddCx 1.2`) + Crisp Cursor Capture:** Extend onto all PC monitors, Monitor 1 only, Monitor 2 only, or Mirror Laptop screen — switchable live while connected. Uses DXGI Desktop Duplication paired with a dual-pass Win32 cursor fallback (`PollWin32CursorFallback`) so even XOR / I-Beam text cursors in Word and code editors stay crisp without cursor flicker or double cursors.
* **1-Click Desktop Profiles (`Work / Text`, `Video / Cinema`, `Battery / Mobile`, `Custom`):** Instantly switch tuned combinations of Codec, Smooth VSync, Audio, Display Mode, FPS cap, and Laptop Screen Dimming — synchronized live across Sender, Receiver, and the In-Stream Quick-HUD.
* **Quad-Codec Pipeline + Quality-First `Auto | Erweitert` Switch:**
  * **H.264 Low-Latency (`AMF+CS` / `QuickSync` / `NVENC` / `NVDEC Direct`):** Ultra-low-latency hardware encode/decode with 0 B-frames and 0-frame DPB reorder delay.
  * **HEVC (H.265) 8-Bit Low-Latency (`AMF+CS` / `NVDEC Direct`):** Direct AMD `amfrt64.dll` encode with `cs_5_0` `BGRA → NV12` compute shader conversion, BT.709 Studio colorimetry, `MaxQP <= 30`, VBAQ, and clamped CAS micro-contrast.
  * **HEVC 10-Bit (`Main10` / `P010`):** End-to-end 10-bit pipeline (`AMF Main10 P010` → `NVDEC P016` → `DXGI_FORMAT_P010` `R16_UNORM`/`R16G16_UNORM` shader) guarded by AMF `GetCaps()` hardware capability detection — automatically falls back to 8-bit HEVC if hardware lacks 10-bit support.
  * **Delta Lossless (`DLT3`, RGB 4:4:4):** GPU Compute (`cs_5_0` 64×64 tile diff) + pure-C++20 **QOI** lossless hybrid + XOR/LZ4 + DXGI `MoveRects` — **100% lossless and razor-sharp even while scrolling webpages**.
  * **`Auto | Erweitert` Mode Switch & Zero-Encode Idle-Skip:** In `Auto` mode, Bitrate/FPS combos are hidden, peak crisp bitrate is prioritized, and FPS dynamically adapts (**hard `>= 20 FPS` floor**) with phase-locked QPC pacing. Flipping to `Erweitert` (Advanced) expands manual `15–200 Mbps` & `Auto / 30 / 60 / 90 / 120 FPS` controls. When 0 GPU tiles change, H.264/HEVC/HEVC10 skip encode & Wi-Fi send completely.
* **WASAPI Loopback Audio + Live Volume & Output Device Selector (`UDP 48219`):** Streams Laptop system audio in `48 kHz` Stereo 16-bit PCM (`5 ms` UDP packets, 240 frames) with automatic `> 200 ms` silence gating, selectable PC **WASAPI output device**, live **0–100% Volume slider**, and instant Mute in both the Receiver UI and Quick-HUD.
* **10-Control Frosted Auto-Hide Quick-HUD + Network Quality Badge:** Compact translucent D3D11 bar inside the stream window featuring a live **Network Quality dot (`Good / Fair / Poor` from Jitter + FEC stats)**, **FPS, Latency, Bitrate, Jitter/FEC & Codec**, and 10 interactive controls: **`Profile`**, **`Codec`**, **`FPS`**, **`Smooth`**, **`Audio/Mute`**, **inline `Volume` slider**, **`KVM`**, **`Fullscreen/Window`**, **`Auto / Pin`** (auto-hide), and **`Hide`**.
* **Smooth VSync / G-Sync Mode + Waitable Presentation:** Switch live between raw minimum-latency `ALLOW_TEARING` (`Present(0, DXGI_PRESENT_ALLOW_TEARING)`) and **Smooth Mode (`SmoothVSync`, `Present(1, 0)`)** for silky-smooth VSync / windowed G-Sync Compatible & FreeSync frame pacing.
* **Driver-Free 1000 Hz KVM, Seamless Edge-KVM & Interactive Custom Hotkeys:** Raw Input (`WM_INPUT` + `ClipCursor` + `SetCursor(nullptr)`) mouse & keyboard control with independent **KVM Mouse & Scroll Speed** sliders (`25–500%`), customizable Sender/Receiver shortcuts with live conflict detection (`Hotkeys.*`), and **Edge-KVM (`Off / Left / Right / Top / Bottom`)** — push smoothly across your chosen edge (`>= 24 px` / `>= 70 ms`) to move onto your PC and glide back to re-enter your Laptop (**100% User-Mode, zero hooks**).
* **UDP Video + Reed-Solomon FEC (`48216–48217`) & Auto-Reconnect:** Streams frames over UDP with GF(2⁸) Cauchy RS-FEC parity (zero TCP head-of-line blocking) + automatic TCP fallback for oversized frames and seamless stream socket auto-reconnect without closing stream windows.
* **PC-Initiated Remote Connect (`UDP 48218`) & Wake-on-LAN (`UDP 9`):** Probe and wake sleeping/offline trusted devices via **Wake-on-LAN** Magic Packets (UDP port 9) and start connections directly from the Receiver Dashboard or System Tray.
* **True `scRGB` HDR & Inline Per-Monitor Color Calibration:** 16-bit floating-point `scRGB` (`R16G16B16A16_FLOAT`) with `DISPLAYCONFIG_SDR_WHITE_LEVEL` matching + visual monitor cards with inline Brightness, Gamma, Contrast, Saturation & RGB Gain sliders.
* **Stream-Window OLE Drag & Drop, Toast & Transfer History (`TCP 48214`):** Syncs clipboard text/images (`CF_DIB`), drop files or folders **directly onto the main Transfer dropzone or any open Stream window (`IDropTarget`)** with centered drop overlay, live bottom-right progress toast, overall batch %, Cancel, and persistent **Transfer History** with *"Open in Explorer"*.
* **Laptop Lid-Close Guard, Screen Dimming, Installer & Auto-Updater:** Pausable sleep on lid close (`PowrProf` + crash-safe INI restore), optional Laptop screen blackout (`ESC`/double-click to wake), bilingual Inno Setup x64 installer (`Screen2PC-Setup-x64.exe`), battery-safe Task Scheduler autostart, and 1-click GitHub Auto-Updater.

---

## Quickstart

### Option A: Windows Installer (Recommended)
1. **Download:** Grab `Screen2PC-Setup-x64.exe` from the [Latest Release](https://github.com/Aminomed/Screen2PC/releases/latest) on both your **PC** and **Laptop**.
2. **On your Gaming PC:** Run the installer and choose the **PC (Receiver)** role — stays **100% driver-free**, configures private-LAN firewall rules (`TCP 48211–48215`, `UDP 48210, 48215–48217, 48219`), and optionally enables tray autostart.
3. **On your Laptop:** Run the installer and choose the **Laptop (Sender)** role — automatically installs the `Screen2PC.Driver` UMDF v2 virtual display driver (**no Test-Signing required**), opens UDP `48218` for PC-initiated connect, and optionally sets up battery-safe autostart.
4. **First-Time Pairing:** Open **Screen2PC Sender** on your Laptop, select your PC, click **Connect (`Ctrl+Shift+K`)**, and enter the 6-digit PIN shown on your PC. Once paired, both devices trust each other — future connections work automatically from either the **Laptop** or with **1 click from your PC / PC Tray**.

### Option B: Portable ZIP
* Download `Screen2PC-Windows-x64.zip` from the [Latest Release](https://github.com/Aminomed/Screen2PC/releases/latest) and extract it on both devices.
* On your **Gaming PC**, run `Screen2PC.Receiver.exe` (zero install; optionally click **Open Firewall Ports (Admin)** in Settings).
* On your **Laptop**, run `scripts\install_driver.ps1` as Admin once (for extended virtual monitors), then start `Screen2PC.Sender.exe`.

> **Note on Windows SmartScreen:** Because Screen2PC is an independent open-source project without an expensive EV code-signing certificate, Windows SmartScreen may show *"Windows protected your PC"* on first launch. Click **More info → Run anyway**, or build directly from source using Visual Studio 2022 / GitHub Actions.

---

## Security & Privacy

* **100% Local Network Only:** Desktop frames, audio, KVM input, clipboard, and files travel exclusively between your Laptop and PC on your LAN. The only optional outbound request is the GitHub Releases API check for updates (can be disabled in Settings).
* **Cryptographic 6-Digit PIN + Mutual Trust Lists:** Unknown senders are challenged with a `BCryptGenRandom` 6-digit PIN (`Pairing.cpp`, constant-time verification). An active session is never replaced until protocol `v3` version and PIN/MAC trust succeed. Remote connect triggers from the PC (UDP `48218`) are strictly verified against the Laptop's `TrustedDevices` list and can be disabled in Settings at any time.
* **Path-Traversal Protection:** File/folder transfers sanitize all relative paths (`SanitizeRelativePath`), block `..` / UNC / drive-letter escapes, and write only inside `%USERPROFILE%\Downloads\Screen2PC`.
* **Clean Uninstall:** Uninstall via Windows **Apps & Features** (when installed with `Screen2PC-Setup-x64.exe`) or run `scripts\uninstall_driver.ps1` (Admin) on your Laptop to remove the virtual display driver cleanly.

---

<details>
<summary><strong>Under the Hood — Architecture & Low-Latency Pipeline (Geeky Deep-Dive)</strong></summary>

### Stack & Footprint
* **Language:** Pure **C++20** (`stdcpp20`, `x64`, `/MT` static CRT, Visual Studio 2022 `v143`) — zero external runtime dependencies.
* **APIs:** Win32 (`Per-Monitor DPI v2`), **Direct2D 1.1 / DirectWrite + Win11 Mica (`DWMWA_SYSTEMBACKDROP_TYPE`, zero `WS_EX_COMPOSITED`)**, **`OLE32` (`IDropTarget`)**, D3D11 + Compute Shaders (`cs_5_0`), DXGI 1.6 (`IDXGIOutput6`, `ALLOW_TEARING`, Waitable SwapChain), Direct AMD AMF (`amfrt64.dll`), Direct Nvidia NVDEC (`nvcuda.dll` + `nvcuvid.dll`), Media Foundation (`CODECAPI_AVLowLatencyMode`, `FastDecodeMode`), WASAPI (`Loopback` + `Shared Render`), Winsock2, `IPHelper`, `BCrypt`, `PowrProf`, WinHTTP, UMDF v2 (`IddCx 1.2`).

### Network Ports (`src/common/Protocol.h` — Protocol `v3`)
| Port | Protocol | Purpose |
| :--- | :--- | :--- |
| `9` | UDP | **Wake-on-LAN (`WakeOnLan.*`):** Broadcast Magic Packet to wake trusted Laptop/PC NICs |
| `48210` | UDP | LAN Discovery (`DiscoverReq` / `DiscoverResp` / `VersionMismatch`) |
| `48211` | TCP | Control Channel (Auth, `StartSession`, `ReconfigureStream`, `HudStreamControl`, `ClipboardSync`, Reliable KVM fallback, Heartbeat) |
| `48212–48213` | TCP | Per-monitor video stream + cursor shape updates + large-frame (`> 256 KB`) fallback (`64 KB`/`128 KB` buffers) |
| `48214` | TCP | Dedicated recursive folder/file transfer (`64 KB` chunks, CRC32 verified) |
| `48215` | UDP | **Realtime KVM & Cursor Channel** (`THREAD_PRIORITY_HIGHEST`, `kMouseMove` UDP-only, buttons/wheel deduplicated dual UDP+TCP) |
| `48216–48217` | UDP | **Video + GF(2⁸) Cauchy RS-FEC Channel** (`1360 B` shards, recovers Wi-Fi packet loss without TCP head-of-line blocking) |
| `48218` | UDP | **PC-Initiated Remote Connect & Online Probe** (verified against Laptop `[TrustedDevices]` + `AllowRemoteConnect`) |
| `48219` | UDP | **WASAPI Loopback Audio Channel** (`kPortAudioUdp`, 48 kHz Stereo 16-bit PCM, `5 ms` = 240 frames / 960 B + header, `> 200 ms` silence gating) |

### Low-Latency Engineering
1. **Sub-Millisecond Mouse (`WM_INPUT` + UDP) & Hook-Free Edge-KVM:** Raw HID mouse deltas flush immediately (`<= 1 ms` / 1000 Hz) over UDP port `48215` with sub-pixel speed accumulators (`KvmInput`). Configurable `EdgeKvmMode` auto-releases capture on `>= 24 px` / `>= 70 ms` overshoot and auto-enters after a `450 ms` cooldown without any global hooks.
2. **Direct AMD AMF (`amfrt64.dll`) + `cs_5_0` Color Conversion & Zero-Encode Idle-Skip:** Loads `amfrt64.dll` via pure C-ABI (`AMFVideoEncoderVCE_AVC` / `AMFVideoEncoderHW_HEVC` 8-bit `NV12` & 10-bit `Main10`/`P010`, checked via `GetCaps()` before `Init()`), runs a `cs_5_0` compute shader for `BGRA → NV12/P010` (`m_csYuvTex` + `CopyResource`), uses `ULTRA_LOW_LATENCY`, 0 B-frames, `MaxQP <= 28..30`, VBAQ, 6-frame VBV, 3-slot `AllocSurface` ring, `SwitchToThread` short-spin, `GpuDeltaAnalyzer::HasAnyChange` idle-skip, quality-first Dynamic FPS (`>= 20 FPS` floor), and phase-locked QPC pacing (`AdvancePhaseLockedPacingQpc`).
3. **Direct Nvidia NVDEC (`nvcuvid.dll`) + Zero-Alloc MF DXVA Fallback:** Dynamically loads `nvcuda.dll` + `nvcuvid.dll` on Nvidia GPUs for `0`-frame display delay H.264, HEVC 8-bit (`NV12`), and HEVC 10-bit (`P016 → DXGI_FORMAT_P010`) decoding without requiring the Microsoft Store HEVC extension; falls back cleanly to zero-alloc Media Foundation DXVA (`IMFSample`/`IMFMediaBuffer` reuse) on AMD/Intel GPUs.
4. **Double-Buffered `NV12`/`P010` Shader Path & Waitable `FLIP_DISCARD`:** `D3D11Renderer` decodes into `BackNv12Texture()` outside `m_gpuMutex`, swaps atomically, converts in `PSMainNv12` (`R8`/`R8G8` or `R16_UNORM`/`R16G16_UNORM`, BT.709 Studio → `scRGB` HDR or SDR, +0.25-texel chroma alignment & clamped CAS), runs a `MsgWaitForMultipleObjectsEx` loop on `FRAME_LATENCY_WAITABLE_OBJECT` (MaxFrameLatency `1`, `2 ms` wait) with non-blocking UDP draining, and supports live switching between `ALLOW_TEARING` and `SmoothVSync` (`Present(1, 0)`).
5. **GPU Compute Delta + `DLT3` QOI Hybrid:** A `cs_5_0` compute shader diffs `64×64` tiles on the GPU (~3.6 KB tile-flag readback, 0 pixel readback when idle), encodes large updates with pure-C++20 lossless QOI and small UI updates with XOR+LZ4 + `MoveRects`, and uploads only the dirty bounding box (`D3D11_BOX`) — keeping text 100% razor-sharp even while scrolling.
6. **Crisp DXGI Pointer Capture & Win32 Dual-Pass Fallback:** `DxgiCapture` acquires cursor coordinates/shapes cleanly via DXGI Desktop Duplication paired with `PollWin32CursorFallback` (`GetCursorInfo` + dual-pass `DrawIconEx` + 96-DPI normalization) so XOR / I-Beam text cursors stay crisp without double or flickering cursors.
7. **10-Control Frosted Auto-Hide Quick-HUD, OLE Drop & WASAPI Audio:** The Quick-HUD is rendered as a cached premultiplied GDI-DIB → D3D11 texture quad inside `D3D11Renderer::Present()` so DWM stays in hardware Independent Flip (`ALLOW_TEARING`), while `StreamDropTarget` (`OLE32`) provides in-stream drag & drop + progress toast, and `AudioSender`/`AudioReceiver` stream `5 ms` PCM16 audio frames with silence gating, volume control, and selectable WASAPI output device.

</details>

---

## Building from Source

* **Requirements:** Visual Studio 2022 (`v143` C++20), Windows 11 SDK + WDK NuGet (`10.0.26100.2454` via `packages.config`).
* Open `Screen2PC.sln`, restore NuGet packages, and build **`Release | x64`**.
* Run `out\Release\x64\Screen2PC.Tests.exe` to execute all **25 automated unit & integration test suites**.

---

## License

Licensed under the [MIT License](LICENSE).
