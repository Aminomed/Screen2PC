# AGENTS.md — Screen2PC Engineering Guide

This file is the authoritative instruction & architecture reference for AI coding agents working in `Aminomed/Screen2PC`.

---

## 1. Project Overview & Target Hardware
- **Goal:** Ultra-low-latency local-LAN virtual display, streaming, KVM, clipboard, and folder/file-transfer suite written in pure **C++20** (`stdcpp20`, `x64`-only, `/MT` Release / `/MTd` Debug, VS 2022 `v143`) — zero third-party runtimes.
- **Sender (Surface):** Windows 11 x64, AMD Ryzen 5 Microsoft Surface Edition (AMD Radeon iGPU, 8 GB RAM, Wi-Fi). Runs `Screen2PC.Sender.exe` + UMDF v2 `IddCx 1.2` virtual display driver (`Screen2PC.Driver.dll`).
- **Receiver (Gaming PC):** Windows 11 x64, Nvidia RTX 4070, 1 Gbit/s LAN, Monitor 1 `2560x1440` HDR, Monitor 2 `1920x1080` SDR. Runs `Screen2PC.Receiver.exe`.

---

## 2. Hard Invariants (Never Violate)
1. **Receiver (Gaming PC) MUST remain 100 % driver-free and hook-free:**
   - Never install kernel/UMDF drivers, test-signing, or global `SetWindowsHookEx` hooks on the PC (`Screen2PC.Receiver.exe`).
   - All KVM input capture on the PC uses window-focused `WM_INPUT` (Raw Input) + `ClipCursor` + `SetCursor(nullptr)`.
2. **Authentication & Session Safety (`Protocol v3`):**
   - `ReceiverEngine` accepts only 1 active session at a time, and MUST NOT tear down an active prior session until protocol version (`kProtocolVersion = 3`) and PIN/MAC trust (`Pairing.*`) succeed.
3. **Power Policy Safety (`PowerPolicy.*`):**
   - `LidCloseGuard` may only set lid-close action to *Do Nothing* (`0`) + `ES_SYSTEM_REQUIRED` while `st.connected && st.usingExternalDisplays`. Always persist original AC/DC values atomically in `sender.ini` (`[PowerRestore]`) before modifying them, and restore on disconnect/exit/startup recovery.
4. **CI & Verification:**
   - Local Linux VM cannot compile Windows MSBuild/WDK targets directly. Every code change MUST be pushed to `main` and verified via `.github/workflows/ci.yml` (`Build Solution (Release|x64)`, `Screen2PC.Tests.exe`, `infverif.exe`, `Inf2Cat.exe`, Release bundle).
   - Documentation-only commits (`MEMORY.md`, `AGENTS.md`, `README.md`) should use `[skip ci]` in the commit message when no code changed.
5. **Project Memory Continuity (`MEMORY.md`):**
   - After every major change (new feature, architectural/pipeline change, protocol/config update, or bugfix release), **always update `MEMORY.md`** before concluding the task so future sessions can resume from the current state without reading the entire codebase.
   - Specifically update `## 0. Current State (Read First!)` (Phase, Status, CI run / release tag, Next Step), any affected module/config sections, and the chronological Changelog; also update `AGENTS.md` if architecture, ports, hotkeys, or repo layout changed.

---

## 3. Architecture & Ultra-Low-Latency Pipeline (`v2.0.0`)

### 3.1 Network Ports (`src/common/Protocol.h`)
| Port | Protocol | Purpose |
|---|---|---|
| `9` | UDP | **Wake-on-LAN (`WakeOnLan.*`):** Broadcast Magic Packet to wake trusted Laptop/PC NICs by MAC |
| `48210` | UDP | LAN Discovery (`DiscoverReq` / `DiscoverResp` / `VersionMismatch`) |
| `48211` | TCP | Control channel (Handshake, PIN/MAC auth, `StartSession`, `ReconfigureStream`, `HudStreamControl` `{codec, profileId, audioControl, dimControl, targetFps}`, `KvmKey`, `KvmMouse` button/wheel reliable fallback, `ClipboardSync`, `Heartbeat`) |
| `48212–48213` | TCP | Per-monitor video stream + cursor shape updates + large-frame (`> 256 KB`) fallback (`64 KB`/`128 KB` buffers) |
| `48214` | TCP | Dedicated recursive folder/file transfer (`FileTransfer.*` + persistent transfer history) |
| `48215` | UDP | **Realtime KVM & Cursor channel** (`kPortRealtimeUdp`): `KvmMouse` (`kMouseMove` UDP-only, buttons/wheel dual UDP+TCP deduplicated via `hdr.reserved` sequence) and `CursorUpdate` (`!shapeChanged`), running on `THREAD_PRIORITY_HIGHEST` |
| `48216–48217` | UDP | **Video + RS-FEC channel** (`kPortVideoUdpBase` + streamIndex): `UdpVideoFecSender`/`Receiver` sends frames `<= 256 KB` (`kUdpVideoShardSize = 1360`) with GF(2^8) Cauchy Reed-Solomon parity, recovering lost shards without TCP head-of-line blocking (rate-limited `RequestKeyframe` on unrecoverable gaps) |
| `48218` | UDP | **PC-initiated Remote Connect & Probe** (`kPortRemoteConnect`): PC sends `RemoteConnectReq` (probe or connect trigger) to Laptop; Laptop verifies `AllowRemoteConnect` + `sender.ini` `[TrustedDevices]` (ARP MAC / MAC / `DeviceId`) and triggers normal `StartConnectAttempt(pcIp)` |
| `48219` | UDP | **WASAPI Loopback Audio channel** (`kPortAudioUdp`): `AudioSender`/`AudioReceiver` streams 48 kHz Stereo 16-bit PCM in 5 ms packets (240 frames = 960 B + `AudioPacketHeader`) with > 200 ms silence gating, live PC volume/mute control, and selectable WASAPI Shared Render output device |

### 3.2 Win11 Mica Direct2D UI, Mouse, Cursor, Hook-Free Edge KVM & Comfort Features (`v2.0.0`)
- **Win11 Mica + Direct2D 1.1 / DirectWrite 5-Tab Apps (`D2DUi.*`, `UiTheme.*`, `sender/main.cpp`, `receiver/main.cpp`):**
  - Both Sender and Receiver render a custom Win11 Mica (`DWMWA_SYSTEMBACKDROP_TYPE`, System/Dark/Light theme, bilingual DE/EN, Per-Monitor DPI v2, never `WS_EX_COMPOSITED`) 5-tab interface (**`Dashboard`**, **`Monitore`**, **`Dateitransfer`**, **`Einstellungen`**, **`Diagnose`**) with 4 live KPI sparklines, visual Receiver monitor cards with inline `ColorProfile` HDR sliders, interactive hotkey capture, transfer history with Explorer reveal, and an embedded diagnostic log viewer.
  - **1-Click Desktop Profiles (`DesktopProfiles.h`) & Fixed `DisplayMode`:** Synchronized presets (`WorkText`, `VideoCinema`, `BatteryMobile`, `Custom`) live-switch codec/FPS/audio/Smooth/dim settings via `HudStreamControl`, while preserving the 4 fixed `DisplayMode` presets (`ExtendAll`, `ExtendPrimary`, `MirrorPrimary`, `ExtendSecondary`).
  - **Network Quality Telemetry (`NetworkQuality.h`):** `JitterEstimator` + FEC recovery tracking drives the `Good` / `Fair` / `Poor` badge in both apps and the Quick-HUD dot.
- **Cursor Capture (`DxgiCapture.*`, `Driver.cpp`):**
  - `Screen2PC.Driver` omits `IddCxMonitorSetupHardwareCursor` (removed in `v1.5.0.68` to prevent double/flickering cursors); `DxgiCapture` captures pointer state cleanly via DXGI Desktop Duplication + `PollWin32CursorFallback` (`GetCursorInfo` + dual-pass `DrawIconEx` + 96-DPI normalization) so XOR/I-Beam text cursors stay crisp across all codecs.
- **`D3D11Renderer` (`src/receiver/D3D11Renderer.cpp`):**
  - `WM_INPUT` flushes relative mouse deltas immediately (`FlushRelativeMouseMove()`, `<= 1 ms` / 1000 Hz) instead of batching on a timer.
  - **Seamless Edge KVM (100% User-Mode, Hook-Free):** Configurable `EdgeKvmMode` (`Off/Left/Right/Top/Bottom`) auto-releases capture on >= 24 px / >= 70 ms edge push (warping PC cursor 8 px outside) and auto-enters on edge arrival after 450 ms cooldown.
  - **10-Control Frosted Auto-Hide Quick-HUD:** Quality indicator dot + `Profile`, `Codec`, `FPS`, `Smooth`, `Audio/Mute`, inline `Volume slider (0–100%)`, `KVM`, `Fullscreen/Window`, `Auto / Pin`, and `Hide`, communicating PC ↔ Laptop via 8-byte `MsgType::HudStreamControl`.
  - **Stream-Window OLE Drag & Drop (`StreamDropTarget`, STA `OleScope`) + Transfer Toast:** Drop files/folders directly onto any stream window with a centered drop overlay and live bottom-right progress toast (3.5 s auto-dismiss).
  - `DXGI_SWAP_EFFECT_FLIP_DISCARD` + `DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING` + `FRAME_LATENCY_WAITABLE_OBJECT` (MaxFrameLatency `1`, `2 ms` wait timeout).
- **`KvmInput` (`src/common/KvmInput.cpp`):**
  - Caches monitor rects and `SM_XVIRTUALSCREEN` / `SM_YVIRTUALSCREEN` / `SM_CXVIRTUALSCREEN` / `SM_CYVIRTUALSCREEN` for 500 ms; only resyncs from `GetCursorPos` on first use or after `> 250 ms` of inactivity.

### 3.3 Direct AMD AMF, H.264, HEVC & 10-Bit `P010` Hardware Pipeline
- **Encoder (`src/common/AmfMinimal.h`, `AmfEncoder.*`, `CodecH264.*`, `SenderEngine.cpp`):**
  - `AmfEncoder` dynamically loads `amfrt64.dll` via pure C-ABI (`pVtbl`), checks `AMFComponent::GetCaps()` (`HevcMaxProfile >= Main10` & `AMF_SURFACE_P010` hardware acceleration) before `Init()` to avoid VCN 1.0 `P010` hangs, and runs `AMFVideoEncoderVCE_AVC` (`H.264 (AMF Direct)`), `AMFVideoEncoderHW_HEVC` (`HEVC (AMF Direct)`), or 10-bit `Main10`/`P010` (`CodecType::HEVC10` -> `HEVC 10-Bit (AMF Direct)`) with `cs_5_0` **Compute-Shader `BGRA -> NV12/P010`** (`m_csYuvTex` + `CopyResource`), `ULTRA_LOW_LATENCY`, `0` B-frames, `MaxQP <= 28..30`, 6-frame VBV, and 3-slot `AllocSurface` ring.
  - **Zero-Encode Idle-Skip:** `GpuDeltaAnalyzer::HasAnyChange` (`cs_5_0` 64×64 tile diff, ~3.6 KB readback) skips H.264/HEVC/HEVC10 encode & send completely when 0 tiles changed.
  - Decoupled 1-slot Latest-Frame-Wins async sender thread in `SenderEngine::RunStreamWorker` (UDP+RS-FEC with TCP fallback).
- **Decoder & Direct NVDEC / NV12 / `P010` (`src/common/NvdecDecoder.*`, `CodecH264.cpp`, `D3D11Renderer.cpp`, `ReceiverEngine.cpp`):**
  - `H264Decoder` tries direct Nvidia **NVDEC (`NvdecDecoder`, dynamic `nvcuda.dll` + `nvcuvid.dll`, 0-frame display delay, 8-bit `NV12` & 10-bit `P016 -> DXGI_FORMAT_P010`, no MS Store HEVC extension needed)** first on Nvidia GPUs, falling back seamlessly to zero-alloc Media Foundation DXVA (`CODECAPI_AVLowLatencyMode`, `CODECAPI_AVDecVideoFastDecodeMode = 32`, reusable `IMFSample`/`IMFMediaBuffer`).
  - **Double-Buffered Direct NV12/`P010` Shader Path (`HasNv12Pipeline()`):** Decodes into `D3D11Renderer::BackNv12Texture()` (`NV12` `R8`/`R8G8` or `P010` `R16_UNORM`/`R16G16_UNORM`) **without holding `m_gpuMutex`** (`SwapNv12BuffersAndMarkUpdated()`), with +0.25-texel chroma alignment & clamped CAS micro-contrast in `PSMainNv12`, cached color constant buffers, conditional backbuffer clear, non-blocking UDP drain, and live-switchable **Smooth Mode (`SmoothVSync`, `Present(1, 0)` for VSync/G-Sync)**.

### 3.4 GPU Compute Delta, `DLT3` QOI Hybrid & Quality-First Auto Stream Mode
- **`GpuDeltaAnalyzer` (`src/sender/GpuDeltaAnalyzer.*`):**
  - `cs_5_0` compute shader compares current vs previous BGRA texture in `64×64` tiles on the Radeon iGPU, reading back only ~3.6 KB tile flags (zero pixel readback when idle) and copying only the dirty bounding box via `CopySubresourceRegion`.
- **`CodecDelta` (`src/common/CodecDelta.h/.cpp`):**
  - Supports `DLT1`, `DLT2` (XOR + fast LZ4 + `MoveRects`), and `DLT3` (hybrid pure-C++20 **QOI** lossless on keyframes & `>= 20%` dirty areas, XOR+LZ4 on small incremental UI diffs).
  - `SenderEngine` keeps `DeltaLossless` strictly 100% lossless (`allowFastMotion = false`) so text remains razor-sharp even while scrolling webpages; `D3D11Renderer::QueueCpuFrame` / `UploadCpuBgra` uploads only `LastBoundingRect()` via `D3D11_BOX`.
- **Quality-First `Auto` ↔ `Erweitert` Mode, Dynamic FPS (`>= 20 FPS`) & Pacing (`src/common/BitratePresets.h`, `SenderEngine.cpp`, `sender/main.cpp`):**
  - Sender UI features a 2-way `[ Auto | Erweitert ]` switch (`StreamAdvanced` in `sender.ini`): `Auto` hides Bitrate/FPS controls, selects peak crisp bitrate (`ComputeAutoBitratePlan`, `startMbps = maxMbps`, never slashed by iGPU encode time), and dynamically adapts target FPS (`ResolveDynamicTargetFps` with hard floor `kMinDynamicFps = 20`) + `AdvancePhaseLockedPacingQpc` drift-free frame pacing; `Erweitert` expands manual Bitrate & `Auto / 30 / 60 / 90 / 120 FPS` controls underneath.

---

## 4. Repository Map
| Path | Purpose |
|---|---|
| `AGENTS.md` | Agent engineering rules, invariants, architecture & repo map |
| `MEMORY.md` | Detailed project state, INI/registry specs, and chronological changelog |
| `README.md`, `README.de.md` | User-facing quickstart & feature documentation (EN / DE) |
| `Screen2PC.sln`, `Directory.Build.props`, `packages.config` | VS 2022 Solution (`x64`, `SCREEN2PC_BUILD_NUMBER`), NuGet WDK/SDK `10.0.26100.2454` |
| `src/common/` (`Screen2PC.Common.vcxproj`) | `Protocol.h` (`v3` + crypto/FEC/KVM extensions), `Version.h` (`2.1.0`), `Resource.h`, `AppIcon.h`, `BitratePresets.h`, `DesktopProfiles.h`, `DisplayTopology.h` (incl. `ComputeMonitorDiagramLayout`), `LanCrypto.*` (ECDH P-256 + per-channel AES-256-GCM), `HybridCodec.h`, `DiagnosticBundle.*` (PKZIP + INI sanitization), `WakeOnLan.*`, `Hotkeys.*` (incl. `panicRelease`), `NetworkQuality.h` (incl. `AdaptiveFecController` & QoS limits), `D2DUi.*`, `UiTheme.*`, `AmfMinimal.h`, `AmfEncoder.*`, `NvdecDecoder.*`, `UdpVideoFec.*`, `AudioStream.*` (PCM16 & 4-bit IMA-ADPCM), `Autostart.*`, `ColorProfile.*`, `Pairing.*`, `Updater.*`, `Logger.*`, `NetSocket.*` (transparent AES-GCM), `CodecH264.*`, `CodecDelta.*` (CPUID AVX2 + multi-slice), `ClipboardSync.*` (incl. `CF_HDROP`), `FileTransfer.*` (incl. QoS pacing & clipboard staging), `KvmInput.*` (Scancode / Unicode), `Lang.h` |
| `src/driver/` (`Screen2PC.Driver.vcxproj`) | UMDF v2 `IddCx 1.2` virtual display driver (`DriverProtocol.h` incl. `PlanZeroGapMonitorTransition`, `Driver.h/.cpp`, `Screen2PCDriver.inf`) |
| `src/driversetup/` (`Screen2PC.DriverSetup.vcxproj`) | Driver installer helper (`Screen2PC.DriverSetup.exe`) |
| `src/sender/` (`Screen2PC.Sender.vcxproj`) | Surface Sender app (`SenderEngine.*` incl. ECDH/AES-GCM, Auto-Hybrid codec, zero-gap `SwitchDisplayMode` & `SDC_TOPOLOGY_EXTERNAL`, `DxgiCapture.*` incl. CCD virtual/internal output classification, `GpuDeltaAnalyzer.*`, `PowerPolicy.*` incl. `ES_DISPLAY_REQUIRED` & `BatteryProfileSwitcher`, `VirtualDisplayCtl.*`, Win11 Mica + Direct2D 5-tab `main.cpp`) |
| `src/receiver/` (`Screen2PC.Receiver.vcxproj`) | PC Receiver app — 100% driver-free & hook-free (`ReceiverEngine.*`, `D3D11Renderer.*`, Win11 Mica + Direct2D 5-tab `main.cpp` incl. spatial topology map & `RegisterHotKey` panic release) |
| `src/tests/` (`Screen2PC.Tests.vcxproj`) | Automated unit & integration test suite (`Screen2PC.Tests.exe`, **31 suites**) |
| `scripts/` | `install_driver.ps1`, `uninstall_driver.ps1`, `generate_icons.py` |
| `installer/` | `Screen2PC.iss` — Inno Setup 6 Windows x64 installer (`Screen2PC-Setup-x64.exe`, Laptop/PC roles, autostart, driver/firewall setup) |
| `.github/workflows/ci.yml` | Windows-2022 CI: MSBuild `Release\|x64`, `Screen2PC.Tests.exe`, `infverif`, `Inf2Cat`, Inno Setup, Artifact & GitHub Release |

---

## 5. Key Hotkeys & Config
- **Customizable Hotkeys (`Hotkeys.*`, interactive capture + conflict detection in Settings):**
  - *Sender defaults:* `Ctrl+Shift+K` (global KVM toggle `HotkeyToggleKvm`), `Ctrl+Shift+C` (`HotkeyToggleConnect`), `Ctrl+Shift+D` (`HotkeyToggleDim`).
  - *Receiver defaults:* `Ctrl+Alt+K` (`HotkeyToggleKvm`), `F11` (`HotkeyToggleFullscreen`), `ESC` (`HotkeyExitFullscreenKvm`), `Ctrl+Alt+H` (`HotkeyToggleHud`), `Ctrl+Alt+Backspace` (global hook-free `RegisterHotKey` `HotkeyPanicRelease`). `X` / `Alt+F4` still hides main windows to tray and hides Stream windows without disconnecting.
- **Config INI paths:** `%APPDATA%\Screen2PC\sender.ini` and `%APPDATA%\Screen2PC\receiver.ini`.
