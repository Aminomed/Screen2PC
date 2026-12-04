<div align="center">

<img src="src/common/assets/Screen2PC.ico" width="84" height="84" alt="Screen2PC Logo" />

# Screen2PC

### Turn your Gaming PC's monitors, HDR display, speakers, mouse & keyboard into an ultra-low-latency wireless extension for your Windows Laptop.

**100% Local LAN · Zero Cloud · Zero PC Drivers · Pure C++20 & Windows 11 Mica**

[Download Latest Release](https://github.com/Aminomed/Screen2PC/releases/latest) · [Screenshots](#screenshots) · [Why Screen2PC?](#why-screen2pc) · [Quickstart](#quickstart) · [Architecture](#under-the-hood--architecture--low-latency-pipeline) · [Deutsch](README.de.md)

[![Build & Test](https://github.com/Aminomed/Screen2PC/actions/workflows/ci.yml/badge.svg)](https://github.com/Aminomed/Screen2PC/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/Aminomed/Screen2PC?label=Release&color=2563eb)](https://github.com/Aminomed/Screen2PC/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-22c55e.svg)](LICENSE)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0078D6)
![Language](https://img.shields.io/badge/C%2B%2B-20%20(Zero%20Runtimes)-f97316)

<br />

<img src="docs/images/receiver-overview.png" width="92%" alt="Screen2PC v2.0 Windows 11 Mica Dashboard" />

</div>

---

## Why Screen2PC?

Most wireless display tools force you to choose between laggy Miracast, cloud logins, or installing invasive kernel drivers on your main Gaming PC. **Screen2PC** is built from the ground up in pure **C++20** for people who want **native-feeling multi-monitor + KVM** over Wi-Fi / Gigabit LAN without compromising their Gaming PC:

| Feature | **Screen2PC `v2.0`** | Windows Miracast | spacedesk | Parsec / Moonlight |
| :--- | :---: | :---: | :---: | :---: |
| **Gaming PC stays 100% driver-free & anti-cheat safe** | ✅ **Yes (User-Mode)** | ✅ Yes | ❌ Installs PC driver | ✅ Yes |
| **True 10-bit `scRGB` HDR & >60 Hz (120/170 Hz / G-Sync)** | ✅ **Yes** | ❌ 60 Hz SDR cap | ⚠️ Limited | ⚠️ Stream-only |
| **1–2 Real Virtual Monitors (`IddCx 1.2`) on Laptop** | ✅ **Yes (Extend / Mirror)** | ✅ Yes | ✅ Yes | ⚠️ Needs dummy plug |
| **1000 Hz Raw-Input KVM + Hook-Free Edge-KVM** | ✅ **Yes (Zero Hooks)** | ⚠️ Basic UIBC | ⚠️ Basic | ✅ Game-focused |
| **100% Local LAN (Zero Cloud, Zero Account)** | ✅ **Yes** | ✅ Yes | ✅ Yes | ❌ Cloud login (Parsec) |
| **Lossless `DLT3` QOI Text Mode + HEVC 10-Bit + RS-FEC** | ✅ **Yes** | ❌ | ❌ | ❌ |
| **WASAPI Audio + Drag & Drop File Transfer + WoL** | ✅ **Built-in** | ❌ | ❌ | ❌ |
| **Footprint** | **~few MB RAM (Pure C++20)** | Built-in | Heavy service | Electron / Runtime |

---

## Key Features (`v2.0.0`)

* **Windows 11 Mica + Direct2D/DirectWrite 5-Tab UI:** Hardware-accelerated, flicker-free Win11 Mica UI (`Dashboard`, `Monitors`, `File Transfer`, `Settings`, `Diagnostics`) with **System / Dark / Light** theme switching, **Auto / EN / DE** language switching, **4 live KPI Sparklines** (`FPS`, `Encode/Decode Latency`, `Bitrate`, `Jitter / FEC`), and an embedded diagnostic log viewer.
* **1 to 2 Virtual Displays (`IddCx 1.2`) + Crisp Cursor Capture:** Extend your Laptop desktop onto all PC monitors, Monitor 1 only, Monitor 2 only, or Mirror your Laptop screen — switchable live while connected. Combines DXGI Desktop Duplication with a dual-pass Win32 cursor fallback (`PollWin32CursorFallback`) so even XOR / I-Beam text cursors in Word and code editors stay crisp without cursor flicker or double cursors.
* **1-Click Desktop Profiles (`Work / Text`, `Video / Cinema`, `Battery / Mobile`, `Custom`):** Instantly switch tuned presets of Codec, Smooth VSync, Audio, Display Mode, FPS cap, and Laptop Screen Dimming — synchronized live across Laptop, PC, and the In-Stream Quick-HUD.
* **Quad-Codec Pipeline + Quality-First `Auto | Erweitert` Switch:**
  * **H.264 Low-Latency (`AMF+CS` / `QuickSync` / `NVENC` / `NVDEC Direct`):** 0 B-frames, 0-frame DPB reorder delay.
  * **HEVC (H.265) 8-Bit Low-Latency (`AMF+CS` / `NVDEC Direct`):** Direct AMD `amfrt64.dll` encode with `cs_5_0` `BGRA → NV12` compute shader conversion, BT.709 Studio colorimetry, `MaxQP <= 30`, VBAQ, and clamped CAS micro-contrast.
  * **HEVC 10-Bit (`Main10` / `P010`):** End-to-end 10-bit pipeline (`AMF Main10 P010` → `NVDEC P016` → `DXGI_FORMAT_P010` shader) guarded by AMF `GetCaps()` hardware capability detection, with instant fallback to 8-bit HEVC.
  * **Delta Lossless (`DLT3`, RGB 4:4:4):** GPU Compute (`cs_5_0` 64×64 tile diff) + pure-C++20 **QOI** lossless hybrid + XOR/LZ4 + DXGI `MoveRects` — **100% lossless and razor-sharp even while scrolling webpages**.
  * **`Auto | Erweitert` Mode Switch & Zero-Encode Idle-Skip:** In `Auto` mode, peak crisp bitrate is prioritized and FPS adapts dynamically (**hard `>= 20 FPS` floor**) with phase-locked QPC pacing; `Erweitert` exposes manual `15–200 Mbps` & `Auto / 30 / 60 / 90 / 120 FPS`. Idle screens (0 GPU tiles changed) skip encode & Wi-Fi transmission completely.
* **10-Control Frosted Auto-Hide Quick-HUD + Network Quality Badge:** Compact translucent D3D11 bar inside the stream window featuring a live **Network Quality dot (`Good / Fair / Poor` from Jitter + FEC stats)**, **FPS, Latency, Bitrate & Codec**, and 10 interactive controls: **`Profile`**, **`Codec`**, **`FPS`**, **`Smooth`**, **`Audio/Mute`**, **inline `Volume` slider**, **`KVM`**, **`Fullscreen/Window`**, **`Auto / Pin`**, and **`Hide`**.
* **WASAPI Loopback Audio + Live Volume & Output Device Selector (`UDP 48219`):** Streams Laptop audio in `48 kHz` Stereo 16-bit PCM (`5 ms` packets) with `> 200 ms` silence gating, selectable PC **WASAPI output device**, live **0–100% Volume slider**, and instant Mute.
* **Driver-Free 1000 Hz KVM, Seamless Edge-KVM & Interactive Custom Hotkeys:** Raw Input (`WM_INPUT` + `ClipCursor` + `SetCursor(nullptr)`) mouse & keyboard control with independent **KVM Mouse & Scroll Speed** sliders (`25–500%`), customizable Sender/Receiver shortcuts with live conflict detection (`Hotkeys.*`), and **Edge-KVM (`Off / Left / Right / Top / Bottom`)** — glide smoothly across your chosen screen edge to switch between Laptop and PC (**100% User-Mode, zero hooks**).
* **UDP Video + Reed-Solomon FEC (`48216–48217`) & Auto-Reconnect:** GF(2⁸) Cauchy RS-FEC parity recovers Wi-Fi packet loss without TCP head-of-line blocking, paired with automatic TCP fallback for oversized frames and seamless socket reconnect.
* **PC-Initiated Remote Connect (`UDP 48218`) & Wake-on-LAN (`UDP 9`):** Wake sleeping/offline trusted devices via **Wake-on-LAN** Magic Packets and connect directly from the Receiver Dashboard or PC System Tray.
* **True `scRGB` HDR & Inline Per-Monitor Color Calibration:** 16-bit floating-point `scRGB` (`R16G16B16A16_FLOAT`) with `DISPLAYCONFIG_SDR_WHITE_LEVEL` matching + visual monitor cards with inline Brightness, Gamma, Contrast, Saturation & RGB Gain sliders.
* **Stream-Window OLE Drag & Drop, Toast & Transfer History (`TCP 48214`):** Sync clipboard text/images (`CF_DIB`), or drop files and entire folders onto the Transfer tab **or directly onto any open Stream window (`IDropTarget`)** with drop overlay, bottom-right progress toast, Cancel, and persistent **Transfer History** with *"Open in Explorer"*.
* **Laptop Lid-Close Guard, Screen Dimming, Installer & Auto-Updater:** Safe sleep bypass on lid close (`PowrProf` + atomic crash-safe INI restore), optional Laptop screen blackout (`ESC`/double-click to wake), Inno Setup x64 installer, battery-safe Task Scheduler autostart, and 1-click GitHub Auto-Updater.

---

## Screenshots

| Laptop Sender — Dashboard, Profiles & Live Sparklines | PC Receiver — Visual Monitor Cards & Inline HDR Calibration |
| :---: | :---: |
| ![Sender Dashboard](docs/images/sender-connection.png) | ![Receiver Monitors](docs/images/receiver-monitors.png) |

| In-Stream 10-Control Frosted Quick-HUD & OLE Drag-Drop | PC Receiver — File Transfer & Persistent History |
| :---: | :---: |
| ![In-Stream Quick-HUD](docs/images/stream-hud.png) | ![Receiver Transfer](docs/images/receiver-transfer.png) |

| Laptop Sender — Light Mica Theme & Custom Hotkeys | PC Receiver — Edge-KVM, Quick-HUD & Hotkeys |
| :---: | :---: |
| ![Sender Settings Light](docs/images/sender-settings.png) | ![Receiver Settings](docs/images/receiver-settings.png) |

---

## Supported Hardware & Requirements

Screen2PC runs on any modern **64-bit Windows 10/11 PC and Laptop** on the same local network, automatically activating vendor-specific GPU fast paths where available:

| Component | Laptop (Sender — `Screen2PC.Sender.exe`) | Gaming / Desktop PC (Receiver — `Screen2PC.Receiver.exe`) |
| :--- | :--- | :--- |
| **Operating System** | **Windows 10 x64 (1809+)** or **Windows 11 x64** *(Win 11 Mica recommended)* | **Windows 10 x64 (1809+)** or **Windows 11 x64** *(100% portable & driver-free)* |
| **CPU / RAM** | Any `x64` Intel or AMD CPU · **4 GB+ RAM** | Any `x64` Intel or AMD CPU · **4 GB+ RAM** |
| **GPU & Codecs** | **Any Direct3D 11 (`cs_5_0`) GPU:**<br>• **AMD Ryzen / Radeon:** Direct **AMD AMF (`amfrt64.dll`)** for `H.264`, `HEVC` & `HEVC 10-Bit (P010)` + `cs_5_0` color conversion & idle-skip.<br>• **Intel / Nvidia:** Hardware **Media Foundation MFT** (QuickSync / NVENC) + GPU Compute **`Delta Lossless (DLT3)`**. | **Any Direct3D 11 (`11_0` / `11_1`) GPU:**<br>• **Nvidia GTX / RTX:** Direct **NVDEC (`nvcuvid.dll`)** zero-delay hardware decoding for `H.264`, `HEVC 8-Bit` & **`HEVC 10-Bit (P010)`** — *no MS Store HEVC Extension needed!*<br>• **AMD / Intel:** Zero-copy **DXVA2 / Media Foundation** + direct `NV12`/`P010` → `scRGB` HDR shader. |
| **Network** | Same local subnet (**Wi-Fi 5/6/6E** or LAN) | Same local subnet (**Gigabit Ethernet** recommended, or fast Wi-Fi) |
| **Permissions** | **Admin once** to install `IddCx` virtual display driver *(Mirror mode works without driver)* | **Standard user** sufficient *(optional Admin once for Windows Firewall ports)* |

---

## Quickstart

### Option A: Windows Installer (Recommended)
1. **Download:** Grab `Screen2PC-Setup-x64.exe` from the [**Latest Release**](https://github.com/Aminomed/Screen2PC/releases/latest) on both your **PC** and **Laptop**.
2. **On your Gaming PC:** Run the installer and select **PC (Receiver)** — stays **100% driver-free**, configures private-LAN firewall rules, and optionally enables tray autostart.
3. **On your Laptop:** Run the installer and select **Laptop (Sender)** — installs the `Screen2PC.Driver` UMDF v2 virtual display driver (**no Test-Signing required**) and optionally sets up battery-safe autostart.
4. **First-Time Pairing:** Open **Screen2PC Sender** on your Laptop, select your PC, click **Connect (`Ctrl+Shift+K`)**, and enter the 6-digit PIN shown on your PC. Once paired, future connections work automatically from either the **Laptop** or with **1 click from your PC / PC Tray** (including **Wake-on-LAN**).

### Option B: Portable ZIP
* Download `Screen2PC-Windows-x64.zip` from the [**Latest Release**](https://github.com/Aminomed/Screen2PC/releases/latest) and extract it on both devices.
* On your **Gaming PC**, run `Screen2PC.Receiver.exe` (zero install; optionally click **Open Firewall Ports (Admin)** in Settings).
* On your **Laptop**, run `scripts\install_driver.ps1` as Admin once (for extended virtual monitors), then start `Screen2PC.Sender.exe`.

> **Note on Windows SmartScreen:** Because Screen2PC is an independent open-source project without an EV code-signing certificate, Windows SmartScreen may show *"Windows protected your PC"* on first launch. Click **More info → Run anyway**, or build directly from source using Visual Studio 2022 / GitHub Actions.

---

## Security & Privacy

* **100% Local Network Only:** Desktop frames, audio, KVM input, clipboard, and files never leave your LAN. The only optional outbound request is the GitHub Releases API check for updates (toggleable in Settings).
* **Cryptographic 6-Digit PIN + Mutual Trust Lists:** Unknown senders are challenged with a `BCryptGenRandom` 6-digit PIN (`Pairing.cpp`, constant-time verification). An active session is never replaced until protocol `v3` version and PIN/MAC trust succeed. Remote connect triggers (UDP `48218`) are strictly verified against the Laptop's `TrustedDevices` list.
* **Path-Traversal Protection:** File/folder transfers sanitize all relative paths (`SanitizeRelativePath`), block `..` / UNC / drive-letter escapes, and write only inside `%USERPROFILE%\Downloads\Screen2PC`.
* **Clean Uninstall:** Uninstall via Windows **Apps & Features** or run `scripts\uninstall_driver.ps1` (Admin) on your Laptop.

---

<details>
<summary><strong>Under the Hood — Architecture & Low-Latency Pipeline</strong></summary>

```mermaid
flowchart LR
    subgraph Laptop["Laptop (Screen2PC.Sender.exe + IddCx 1.2)"]
        VDD["IddCx 1.2 Virtual Displays"] --> DXGI["DXGI Desktop Duplication + Win32 Cursor"]
        DXGI --> GPU["GPU Compute: cs_5_0 Tile Diff & BGRA→NV12/P010"]
        GPU --> ENC["AMD AMF Direct / MF MFT / DLT3 QOI"]
        AUD["WASAPI Loopback Audio"] --> AUDS["AudioSender (5 ms PCM16)"]
    end

    ENC -- "UDP 48216–48217 (RS-FEC) + TCP 48212–48213" --> DEC
    AUDS -- "UDP 48219" --> AUDR
    KVM_PC -- "UDP 48215 + TCP 48211" --> KVM_L["SendInput (1000 Hz)"]
    CTRL["TCP 48211 Control · TCP 48214 Files · UDP 48210/48218/9"] <--> CTRL_PC["Control / FileTransfer / WoL"]

    subgraph PC["Gaming PC (Screen2PC.Receiver.exe — 100% Driver-Free)"]
        DEC["Nvidia NVDEC Direct / MF DXVA"] --> REN["D3D11Renderer (NV12/P010 → scRGB HDR, Quick-HUD, OLE Drop)"]
        AUDR["AudioReceiver (WASAPI Shared)"]
        KVM_PC["WM_INPUT Raw Input + Hook-Free Edge-KVM"]
    end
```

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

</details>

---

## Building from Source

* **Requirements:** Visual Studio 2022 (`v143` C++20), Windows 11 SDK + WDK NuGet (`10.0.26100.2454` via `packages.config`).
* Open `Screen2PC.sln`, restore NuGet packages, and build **`Release | x64`**.
* Run `out\Release\x64\Screen2PC.Tests.exe` to execute all **25 automated unit & integration test suites**.

---

## License

Licensed under the [MIT License](LICENSE). If Screen2PC helps your setup, consider giving it a ⭐ on GitHub!
