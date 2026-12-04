<div align="center">

<img src="src/common/assets/Screen2PC.ico" width="72" height="72" alt="Screen2PC Logo" />

# Screen2PC

**Nutze die Monitore, das HDR-Display, die Lautsprecher sowie Maus & Tastatur deines Gaming-PCs als kabellose, extrem latenzarme Erweiterung für deinen Windows-Laptop — 100 % lokal im LAN, ohne Cloud, ohne PC-Treiber.**

**Sprache:** [English](README.md) | **Deutsch**

[![Build & Test](https://github.com/Aminomed/Screen2PC/actions/workflows/ci.yml/badge.svg)](https://github.com/Aminomed/Screen2PC/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/Aminomed/Screen2PC?label=Download)](https://github.com/Aminomed/Screen2PC/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0078D6)
![Language](https://img.shields.io/badge/C%2B%2B-20%20(Zero%20Runtimes)-orange)

</div>

---

## Warum Screen2PC?

Windows *Drahtlose Anzeige / Miracast* kämpft oft mit Wi-Fi-Direct-Abbrüchen, 30/60-Hz-Limits, fehlendem Multi-Monitor-HDR und spürbarem Input-Lag. **Screen2PC** löst das direkt über dein vorhandenes Heimnetz (WLAN / Gigabit-LAN):

* **Dein Gaming-PC bleibt 100 % treiberfrei & Anti-Cheat-sicher:** `Screen2PC.Receiver.exe` läuft komplett im User-Mode. Es werden **keine** Kernel-/UMDF-Treiber, **keine** globalen Hooks (`SetWindowsHookEx`) und **kein** Test-Signing auf dem PC installiert.
* **Dein Laptop erhält 1–2 echte virtuelle Monitore (`IddCx 1.2` + Hardware-Cursor):** Windows erkennt die PC-Monitore (z. B. `2560×1440 @ 170 Hz HDR` + `1920×1080 @ 75 Hz SDR`) als native erweiterte Bildschirme mit eigenem Hardware-Mauszeiger — oder spiegelt das Laptop-Display komplett treiberfrei.
* **Ressourcensparendes reines C++20:** Kein Electron, keine .NET-Runtime, kein WebView2 (minimaler RAM-Bedarf, Sofortstart, keine GC-Mikroruckler).

---

## Unterstützte PCs, Laptops & Hardwareanforderungen

Screen2PC läuft auf praktisch jedem modernen **64-Bit-Windows-10/11-PC und -Laptop** im selben Heimnetz und aktiviert je nach verbauter GPU automatisch den schnellsten Hardware-Pfad:

| Komponente | Laptop (Sender — `Screen2PC.Sender.exe`) | Gaming-/Desktop-PC (Empfänger — `Screen2PC.Receiver.exe`) |
| :--- | :--- | :--- |
| **Betriebssystem** | **Windows 10 x64 (1809+ / Build 17763+)** oder **Windows 11 x64** *(Win 11 empfohlen)* | **Windows 10 x64 (1809+)** oder **Windows 11 x64** *(100 % portabel & treiberfrei)* |
| **CPU / Architektur** | Beliebiger `x64`-Prozessor von AMD oder Intel *(kein ARM64, kein 32-Bit x86)* | Beliebiger `x64`-Prozessor von AMD oder Intel *(kein ARM64, kein 32-Bit x86)* |
| **Arbeitsspeicher** | **4 GB+ RAM** *(läuft flüssig auch auf kompakten 8-GB-Laptops)* | **4 GB+ RAM** *(Eigenverbrauch nur wenige MB)* |
| **GPU & Codecs** | **Jede Direct3D-11-GPU (`cs_5_0`):**<br>• **AMD Ryzen / Radeon iGPU & dGPU:** Direkter **AMD AMF (`amfrt64.dll`)** für `H.264`, `HEVC` & **`HEVC 10-Bit (P010)`** + `cs_5_0` GPU-Farbkonvertierung & Idle-Skip.<br>• **Intel UHD / Iris Xe / Arc & Nvidia GeForce/RTX:** Hardware-**Media-Foundation-MFT** (QuickSync / NVENC) für `H.264`/`HEVC` + GPU-Compute **`Delta Lossless (DLT3)`**.<br>• **Ältere GPUs ohne HW-HEVC:** Automatischer Fallback auf `H.264`, Software-MFT oder `Delta Lossless`. | **Jede Direct3D-11-GPU (`11_0` / `11_1`):**<br>• **Nvidia GTX / RTX:** Direktes **NVDEC (`nvcuvid.dll`)** Zero-Delay-Hardware-Decoding für `H.264`, `HEVC 8-Bit` & **`HEVC 10-Bit (P016 → P010)`** — *keine Microsoft-Store-HEVC-Erweiterung nötig!*<br>• **AMD Radeon / Intel UHD / Iris Xe / Arc:** Zero-Copy **DXVA2 / Media Foundation** Hardware-Decoding + direkter `NV12`/`P010` → `scRGB`-Shader.<br>• **Monitore:** 1–2 SDR- oder **HDR10**-Monitore; **G-Sync Compatible / FreeSync** im Smooth-Modus unterstützt. |
| **Netzwerk** | Gleiches lokales Subnetz (**WLAN 5/6/6E** oder LAN) | Gleiches lokales Subnetz (**Gigabit-LAN** empfohlen, oder schnelles WLAN) |
| **Rechte** | **1× Admin** zur Installation des `IddCx`-Display-Treibers *(Spiegeln geht auch ohne Treiber)* | **Standard-Benutzer** reicht aus *(optional 1× Admin für Firewall-Freigabe / Installer)* |
| **Audio (Optional)** | Jedes Windows-Wiedergabegerät *(Abgriff per WASAPI-Loopback)* | Beliebige PC-Lautsprecher / Headsets *(Wiedergabe per WASAPI Shared)* |

---

## Screenshots

> *Hinweis: Die Screenshots zeigen das frühere v1.5-Design; **Screen2PC `v2.0.0`** bringt eine komplett neu gestaltete **Windows-11-Mica- + Direct2D/DirectWrite-Oberfläche mit 5 Tabs** (`Dashboard`, `Monitore`, `Dateitransfer`, `Einstellungen`, `Diagnose`), 4 Live-KPI-Sparklines, 1-Klick-Desktop-Profilen, Inline-Farbkalibrierung, Wake-on-LAN, interaktiven Hotkeys sowie dem automatisch ausblendenden 10-Control-Quick-HUD.*

| PC Receiver — Übersicht & Live-Telemetrie | Laptop Sender — Verbindung & Live-Qualität |
| :---: | :---: |
| ![Receiver Overview](docs/images/receiver-overview.png) | ![Sender Connection](docs/images/sender-connection.png) |

| PC Receiver — Drag & Drop Datei-/Ordner-Transfer | Laptop Sender — Energie, Zuklappen-Guard & KVM |
| :---: | :---: |
| ![Receiver Transfer](docs/images/receiver-transfer.png) | ![Sender Settings](docs/images/sender-settings.png) |

| In-Stream-Quick-HUD (`FPS \| Latenz \| Mbit/s \| Codec \| KVM`) | PC Receiver — Einstellungen & Overlay-Schalter |
| :---: | :---: |
| ![In-Stream Quick-HUD](docs/images/stream-hud.png) | ![Receiver Settings](docs/images/receiver-settings.png) |

---

## Alle Features im Überblick

* **Windows-11-Mica + Direct2D/DirectWrite 5-Tab-UI (`v2.0.0`):** Hardwarebeschleunigte, flackerfreie Win11-Mica-Oberfläche (`Dashboard`, `Monitore`, `Dateitransfer`, `Einstellungen`, `Diagnose`) mit **System / Dunkel / Hell**-Theme, **Auto / DE / EN**-Sprachwechsel, **4 Live-KPI-Sparklines** (`FPS`, `Encode/Decode-Latenz`, `Bitrate`, `Jitter / FEC`) und integriertem Diagnose-Log-Viewer.
* **1 bis 2 virtuelle Monitore (`IddCx 1.2`) + scharfe Cursor-Erfassung:** Erweitern auf alle PC-Monitore, nur Monitor 1, nur Monitor 2 oder Laptop-Display spiegeln — live umschaltbar. Kombiniert DXGI Desktop Duplication mit einem Dual-Pass-Win32-Cursor-Fallback (`PollWin32CursorFallback`), sodass Text-/I-Beam-Mauszeiger etwa in Word oder Code-Editoren ohne Doppel- oder Flacker-Cursor gestochen scharf sichtbar bleiben.
* **1-Klick-Desktop-Profile (`Arbeit / Text`, `Video / Kino`, `Akku / Mobil`, `Benutzerdefiniert`):** Schaltet abgestimmte Kombinationen aus Codec, Smooth-VSync, Audio, Monitor-Modus, FPS-Limit und Laptop-Abdunkelung sofort um — live synchronisiert zwischen Sender, Receiver und Quick-HUD.
* **Quad-Codec-Pipeline + Qualitäts-Schalter `Auto | Erweitert`:**
  * **H.264 Low-Latency (`AMF+CS` / `QuickSync` / `NVENC` / `NVDEC Direct`):** Extrem latenzarmer Hardware-Encode/-Decode mit 0 B-Frames und 0-Frame-DPB-Delay.
  * **HEVC (H.265) 8-Bit Low-Latency (`AMF+CS` / `NVDEC Direct`):** Direkter AMD-`amfrt64.dll`-Encoder mit `cs_5_0`-Compute-Shader (`BGRA → NV12`), BT.709-Studio-Farbraum, `MaxQP <= 30`, VBAQ und geklemmtem CAS-Micro-Contrast.
  * **HEVC 10-Bit (`Main10` / `P010`):** Durchgängige 10-Bit-Pipeline (`AMF Main10 P010` → `NVDEC P016` → `DXGI_FORMAT_P010` `R16_UNORM`/`R16G16_UNORM`-Shader) mit vorgeschaltetem AMF-`GetCaps()`-Hardware-Check — fällt automatisch auf 8-Bit HEVC zurück, falls die GPU kein 10-Bit-VCN unterstützt.
  * **Delta Lossless (`DLT3`, RGB 4:4:4):** GPU-Compute (`cs_5_0` 64×64-Tile-Diff) + reiner C++20-**QOI**-Lossless-Hybrid + XOR/LZ4 + DXGI `MoveRects` — **100 % verlustfrei und gestochen scharf selbst beim Scrollen von Webseiten**.
  * **`Auto | Erweitert`-Schalter & Zero-Encode Idle-Skip:** Im `Auto`-Modus werden manuelle Bitraten-/FPS-Felder ausgeblendet, die höchstmögliche scharfe Bitrate gehalten und dynamisch die **FPS (mit hartem `>= 20 FPS`-Minimum)** inkl. phasengesperrtem QPC-Pacing angepasst. Auf `Erweitert` klappen manuelle `15–200 Mbit/s` & `Auto / 30 / 60 / 90 / 120 FPS` aus. Bei 0 geänderten GPU-Tiles überspringen H.264/HEVC/HEVC10 Encode und WLAN-Versand komplett.
* **WASAPI-Loopback-Audio + Live-Lautstärke & Ausgabegeräte-Wahl (`UDP 48219`):** Überträgt den gesamten Laptop-Ton als `48 kHz` Stereo 16-Bit PCM in `5-ms`-UDP-Paketen (240 Frames) mit Silence-Gating (`> 200 ms`), auswählbarem PC-**WASAPI-Ausgabegerät**, stufenloser **0–100 %-Lautstärke** und direktem Stummschalten in Receiver-App und Quick-HUD.
* **10-Control Frosted Auto-Hide Quick-HUD + Netzwerk-Qualitätsampel:** Halbtransparente D3D11-Leiste oben im Streamfenster mit **Netzwerk-Qualitätspunkt (`Gut / Mittel / Schlecht` aus Jitter + FEC-Statistik)**, **FPS, Latenz, Bitrate, Jitter/FEC & Codec** sowie 10 klickbaren Controls: **`Profil`**, **`Codec`**, **`FPS`**, **`Smooth`**, **`Ton/Stumm`**, **Inline-`Lautstärke`-Regler**, **`KVM`**, **`Vollbild/Fenster`**, **`Auto / Pin`** (Auto-Hide) und **`Ausblenden`**.
* **Smooth-Modus (VSync / G-Sync) + Waitable Presentation:** Live umschaltbar zwischen minimaler Latenz per `ALLOW_TEARING` (`Present(0, DXGI_PRESENT_ALLOW_TEARING)`) und dem **Smooth-Modus (`SmoothVSync`, `Present(1, 0)`)** für butterweiches VSync / G-Sync Compatible & FreeSync im Fenster- und Vollbildmodus.
* **Treiberfreies 1000-Hz-KVM, Edge-KVM & interaktive Custom-Hotkeys:** Raw Input (`WM_INPUT` + `ClipCursor` + `SetCursor(nullptr)`), unabhängige **KVM-Maus- & Scroll-Tempo-Regler** (`25–500 %`), frei belegbare Sender-/Receiver-Tastenkürzel inkl. Konfliktprüfung (`Hotkeys.*`) sowie **Edge-KVM (`Aus / Links / Rechts / Oben / Unten`)** — an der gewählten Kante (`>= 24 px` / `>= 70 ms`) nahtlos zurück auf den PC und wieder zurück auf den Laptop (**100 % User-Mode, ohne Hooks**).
* **UDP-Video + Reed-Solomon-FEC (`48216–48217`) & nahtloser Auto-Reconnect:** Überträgt Frames per UDP mit GF(2⁸)-Cauchy-RS-FEC-Parität (ohne TCP-Head-of-Line-Blocking) + automatischem TCP-Fallback für Groß-Frames und nahtlosem Stream-Reconnect ohne Schließen der Streamfenster.
* **PC-seitiges Fernverbinden (`UDP 48218`) & Wake-on-LAN (`UDP 9`):** Vertraute Geräte im Schlaf-/Offline-Modus direkt per **Wake-on-LAN** Magic Packet (UDP Port 9) wecken und vom Receiver-Dashboard oder System-Tray aus verbinden.
* **Echtes `scRGB`-HDR & Inline-Farbkalibrierung pro Monitor:** 16-Bit-Floating-Point `scRGB` (`R16G16B16A16_FLOAT`) mit `DISPLAYCONFIG_SDR_WHITE_LEVEL`-Abgleich + visuelle Monitorkarten mit direkten Inline-Reglern für Helligkeit, Gamma, Kontrast, Sättigung & RGB-Gain.
* **Streamfenster OLE Drag & Drop, Transfer-Toast & Verlauf (`TCP 48214`):** Synchronisiert Text & Bilder (`CF_DIB`), Dateien oder ganze Ordner lassen sich sowohl ins **Dateitransfer-Tab** als auch **direkt auf jedes offene Streamfenster (`IDropTarget`)** ziehen — inkl. zentriertem Drop-Overlay, Fortschritts-Toast unten rechts, Abbruch-Button und persistentem **Transfer-Verlauf** mit *„Im Explorer öffnen“*.
* **Laptop-Zuklappen-Schutz, Abdunkelung, Installer & Auto-Updater:** Pausiert optional Windows-Standby beim Zuklappen (`PowrProf` + crash-sicheres INI-Restore), dunkelt physische Laptop-Displays ab (`ESC`/Doppelklick zum Aufwecken), inkl. zweisprachigem Inno-Setup-x64-Installer (`Screen2PC-Setup-x64.exe`), akkufestem Aufgabenplanungs-Autostart und 1-Klick-GitHub-Auto-Updater.

---

## Schnellstart

### Option A: Windows-Installer (Empfohlen)
1. **Download:** Lade `Screen2PC-Setup-x64.exe` aus dem [aktuellen Release](https://github.com/Aminomed/Screen2PC/releases/latest) auf **PC** und **Laptop** herunter.
2. **Auf dem Gaming-PC:** Starte den Installer und wähle die Rolle **PC (Empfänger)** — bleibt **100 % treiberfrei**, richtet die privaten LAN-Firewall-Regeln ein (`TCP 48211–48215`, `UDP 48210, 48215–48217, 48219`) und aktiviert optional den Tray-Autostart.
3. **Auf dem Laptop:** Starte den Installer und wähle die Rolle **Laptop (Sender)** — installiert automatisch den UMDF-v2-Virtual-Display-Treiber `Screen2PC.Driver` (**kein Windows-Test-Signing nötig**), öffnet UDP `48218` für PC-seitiges Fernverbinden und richtet optional den akkufesten Autostart ein.
4. **Erste Kopplung:** Öffne **Screen2PC Sender** am Laptop, wähle deinen PC, klicke **Verbinden (`Ctrl+Shift+K`)** und gib die 6-stellige PIN vom PC-Bildschirm ein. Danach vertrauen sich beide Geräte dauerhaft — künftige Verbindungen klappen automatisch vom **Laptop** oder per **1-Klick direkt vom PC / PC-Tray**.

### Option B: Portables ZIP
* Lade `Screen2PC-Windows-x64.zip` aus dem [aktuellen Release](https://github.com/Aminomed/Screen2PC/releases/latest) herunter und entpacke das Archiv auf beiden Geräten.
* Auf dem **Gaming-PC** starte `Screen2PC.Receiver.exe` (keine Installation nötig; optional unter Einstellungen **Firewall-Ports öffnen (Admin)** klicken).
* Auf dem **Laptop** führe einmalig `scripts\install_driver.ps1` als Admin aus (für erweiterte virtuelle Monitore) und starte dann `Screen2PC.Sender.exe`.

> **Hinweis zu Windows SmartScreen:** Da Screen2PC ein unabhängiges Open-Source-Projekt ohne teures EV-Code-Signing-Zertifikat ist, kann beim ersten Start eine SmartScreen-Warnung erscheinen (*„Weitere Informationen → Trotzdem ausführen“*). Alternativ lässt sich alles jederzeit direkt aus dem Quellcode über Visual Studio 2022 / GitHub Actions selbst bauen.

---

## Sicherheit & Datenschutz

* **100 % lokales Netz:** Bilddaten, Audio, KVM-Eingaben, Zwischenablage und Dateien verlassen niemals dein lokales LAN/WLAN. Die einzige optionale Internet-Anfrage ist die Update-Prüfung gegen GitHub Releases (in den Einstellungen abschaltbar).
* **Kryptographische 6-stellige PIN + gegenseitige Vertrauenslisten:** Unbekannte Sender müssen eine per `BCryptGenRandom` erzeugte PIN eingeben (`Pairing.cpp`, Constant-Time-Prüfung). Eine laufende Session wird erst nach bestandener Protokoll-`v3`- und PIN/MAC-Prüfung abgelöst. Fernverbindungs-Trigger vom PC (UDP `48218`) werden strikt gegen die `TrustedDevices`-Liste des Laptops geprüft und lassen sich jederzeit in den Einstellungen deaktivieren.
* **Path-Traversal-Schutz:** Alle relativen Dateipfade werden bereinigt (`SanitizeRelativePath`), `..` / UNC / Laufwerkspfade werden blockiert; Downloads landen ausschließlich in `%USERPROFILE%\Downloads\Screen2PC`.
* **Saubere Deinstallation:** Über Windows **Apps & Features** (bei Nutzung von `Screen2PC-Setup-x64.exe`) oder per `scripts\uninstall_driver.ps1` (Admin) am Laptop restlos entfernbar.

---

<details>
<summary><strong>Under the Hood — Architektur & Low-Latency-Technik (Geek-Deep-Dive)</strong></summary>

### Stack & Ressourcenbedarf
* **Sprache:** Reines **C++20** (`stdcpp20`, `x64`, `/MT` Static-CRT, Visual Studio 2022 `v143`) — null Drittanbieter-Runtimes.
* **APIs:** Win32 (`Per-Monitor DPI v2`), **Direct2D 1.1 / DirectWrite + Win11 Mica (`DWMWA_SYSTEMBACKDROP_TYPE`, ohne `WS_EX_COMPOSITED`)**, **`OLE32` (`IDropTarget`)**, D3D11 + Compute-Shader (`cs_5_0`), DXGI 1.6 (`IDXGIOutput6`, `ALLOW_TEARING`, Waitable SwapChain), Direct AMD AMF (`amfrt64.dll`), Direct Nvidia NVDEC (`nvcuda.dll` + `nvcuvid.dll`), Media Foundation (`CODECAPI_AVLowLatencyMode`, `FastDecodeMode`), WASAPI (`Loopback` + `Shared Render`), Winsock2, `IPHelper`, `BCrypt`, `PowrProf`, WinHTTP, UMDF v2 (`IddCx 1.2`).

### Netzwerk-Ports (`src/common/Protocol.h` — Protokoll `v3`)
| Port | Protokoll | Zweck |
| :--- | :--- | :--- |
| `9` | UDP | **Wake-on-LAN (`WakeOnLan.*`):** Broadcast-Magic-Packet zum Wecken vertrauter Laptop-/PC-Netzwerkkarten |
| `48210` | UDP | LAN-Discovery (`DiscoverReq` / `DiscoverResp` / `VersionMismatch`) |
| `48211` | TCP | Control-Kanal (Auth, `StartSession`, `ReconfigureStream`, `HudStreamControl`, `ClipboardSync`, zuverlässiger KVM-Fallback, Heartbeat) |
| `48212–48213` | TCP | Videostream pro Monitor + Cursor-Shapes + Groß-Frame-Fallback (`> 256 KB`, `64 KB`/`128 KB`-Puffer) |
| `48214` | TCP | Dedizierter rekursiver Datei-/Ordner-Transfer (`64 KB`-Chunks, CRC32-geprüft) |
| `48215` | UDP | **Realtime-KVM- & Cursor-Kanal** (`THREAD_PRIORITY_HIGHEST`, `kMouseMove` UDP-only, Tasten/Scroll per Dual UDP+TCP dedupliziert) |
| `48216–48217` | UDP | **Video + GF(2⁸)-Cauchy-RS-FEC-Kanal** (`1360 B`-Shards, repariert WLAN-Paketverluste ohne TCP-Head-of-Line-Blocking) |
| `48218` | UDP | **PC-seitiges Fernverbinden & Online-Probe** (geprüft gegen Laptop-`[TrustedDevices]` + `AllowRemoteConnect`) |
| `48219` | UDP | **WASAPI-Loopback-Audio-Kanal** (`kPortAudioUdp`, 48 kHz Stereo 16-Bit PCM, `5 ms` = 240 Frames / 960 B + Header, `> 200 ms` Silence-Gating) |

### Low-Latency-Techniken
1. **Sub-Millisekunden-Maus (`WM_INPUT` + UDP) & hookfreies Edge-KVM:** Rohe HID-Mausdeltas werden ohne Timer-Batching sofort (`<= 1 ms` / 1000 Hz) über UDP `48215` gesendet, inkl. Sub-Pixel-Akkumulatoren (`KvmInput`). Das konfigurierbare `EdgeKvmMode` löst Capture bei `>= 24 px` / `>= 70 ms` Kanten-Overshoot sauber und fängt den Cursor nach 450 ms Cooldown wieder ein — ganz ohne globale Hooks.
2. **Direct AMD AMF (`amfrt64.dll`) + `cs_5_0`-Farbkonvertierung & Zero-Encode Idle-Skip:** Lädt `amfrt64.dll` direkt per C-ABI (`AMFVideoEncoderVCE_AVC` / `AMFVideoEncoderHW_HEVC` für 8-Bit `NV12` & 10-Bit `Main10`/`P010`, vor `Init()` per `GetCaps()` geprüft), konvertiert `BGRA → NV12/P010` per `cs_5_0`-Compute-Shader (`m_csYuvTex` + `CopyResource`), nutzt `ULTRA_LOW_LATENCY`, 0 B-Frames, `MaxQP <= 28..30`, VBAQ, 6-Frame-VBV, 3-Slot-`AllocSurface`-Ring, `SwitchToThread`-Kurzspin, `GpuDeltaAnalyzer::HasAnyChange`-Idle-Skip sowie qualitätsorientierte dynamische FPS (`>= 20 FPS`-Floor) und phasengesperrtes QPC-Pacing (`AdvancePhaseLockedPacingQpc`).
3. **Direct Nvidia NVDEC (`nvcuvid.dll`) + Zero-Alloc MF-DXVA-Fallback:** Lädt auf Nvidia-GPUs dynamisch `nvcuda.dll` + `nvcuvid.dll` für `0`-Frame-Delay-Decoding von H.264, HEVC 8-Bit (`NV12`) und HEVC 10-Bit (`P016 → DXGI_FORMAT_P010`) ohne MS-Store-HEVC-Erweiterung; auf AMD/Intel übernimmt ein Zero-Alloc-Media-Foundation-DXVA-Pfad (wiederverwendete `IMFSample`/`IMFMediaBuffer`).
4. **Doppelgepufferter `NV12`/`P010`-Shader-Pfad & Waitable `FLIP_DISCARD`:** `D3D11Renderer` dekodiert außerhalb von `m_gpuMutex` in `BackNv12Texture()`, tauscht atomar, wandelt in `PSMainNv12` (`R8`/`R8G8` bzw. `R16_UNORM`/`R16G16_UNORM`, BT.709 Studio → `scRGB` HDR/SDR, +0,25-Texel-Chroma-Alignment & geklemmtem CAS), wartet per `MsgWaitForMultipleObjectsEx` auf `FRAME_LATENCY_WAITABLE_OBJECT` (MaxFrameLatency `1`, `2 ms` Timeout) mit non-blocking UDP-Drain und schaltet live zwischen `ALLOW_TEARING` und `SmoothVSync` (`Present(1, 0)`).
5. **GPU-Compute-Delta + `DLT3`-QOI-Hybrid:** Ein `cs_5_0`-Compute-Shader vergleicht `64×64`-Tiles direkt auf der GPU (~3,6 KB Tile-Flag-Readback, 0 Pixel-Readback bei Stillstand), komprimiert große Änderungen verlustfrei per pure-C++20-QOI sowie kleine UI-Diffs per XOR+LZ4 + `MoveRects` und lädt nur die geänderte Bounding-Box (`D3D11_BOX`) hoch — Text bleibt selbst beim Scrollen 100 % gestochen scharf.
6. **Scharfe DXGI-Cursor-Erfassung & Dual-Pass-Win32-Fallback:** `DxgiCapture` erfasst Cursor-Position und -Form direkt über DXGI Desktop Duplication, ergänzt durch `PollWin32CursorFallback` (`GetCursorInfo` + Dual-Pass `DrawIconEx` + 96-DPI-Normierung), damit XOR-/I-Beam-Textcursor ohne Flackern und Doppel-Mauszeiger sichtbar bleiben.
7. **10-Control Frosted Auto-Hide Quick-HUD, OLE Drop & WASAPI-Audio:** Das Quick-HUD wird als gecachte premultiplied GDI-DIB → D3D11-Textur direkt in `D3D11Renderer::Present()` gerendert, sodass DWM im Hardware-Independent-Flip (`ALLOW_TEARING`) bleibt; `StreamDropTarget` (`OLE32`) realisiert direktes Drag & Drop ins Streamfenster inkl. Fortschritts-Toast, und `AudioSender`/`AudioReceiver` streamen `5-ms`-PCM16-Pakete mit Silence-Gating, Lautstärke-Regelung und auswählbarem WASAPI-Ausgabegerät.

</details>

---

## Selbst kompilieren

* **Voraussetzungen:** Visual Studio 2022 (`v143` C++20), Windows 11 SDK + WDK NuGet (`10.0.26100.2454` über `packages.config`).
* `Screen2PC.sln` öffnen, NuGet-Pakete wiederherstellen und **`Release | x64`** bauen.
* `out\Release\x64\Screen2PC.Tests.exe` führt alle **25 automatisierten Unit- & Integrationstest-Suiten** aus.

---

## Lizenz

Veröffentlicht unter der [MIT-Lizenz](LICENSE).
