<div align="center">

<img src="src/common/assets/Screen2PC.ico" width="84" height="84" alt="Screen2PC Logo" />

# Screen2PC

### Nutze die Monitore, das HDR-Display, die Lautsprecher sowie Maus & Tastatur deines Gaming-PCs als kabellose, extrem latenzarme Erweiterung für deinen Windows-Laptop.

**100 % lokales LAN · Keine Cloud · Keine PC-Treiber · Reines C++20 & Windows 11 Mica**

[Aktuellen Release laden](https://github.com/Aminomed/Screen2PC/releases/latest) · [Screenshots](#screenshots) · [Warum Screen2PC?](#warum-screen2pc) · [Schnellstart](#schnellstart) · [Architektur](#under-the-hood--architektur--low-latency-technik) · [English](README.md)

[![Build & Test](https://github.com/Aminomed/Screen2PC/actions/workflows/ci.yml/badge.svg)](https://github.com/Aminomed/Screen2PC/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/Aminomed/Screen2PC?label=Release&color=2563eb)](https://github.com/Aminomed/Screen2PC/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-22c55e.svg)](LICENSE)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-0078D6)
![Language](https://img.shields.io/badge/C%2B%2B-20%20(Zero%20Runtimes)-f97316)

<br />

<img src="docs/images/receiver-overview.png" width="92%" alt="Screen2PC v2.0 Windows 11 Mica Dashboard" />

</div>

---

## Warum Screen2PC?

Viele Tools für kabellose Zweitmonitore zwingen zu Kompromissen wie ruckeligem Miracast, Cloud-Konten oder invasiven Kernel-Treibern auf dem Haupt-PC. **Screen2PC** ist von Grund auf in reinem **C++20** entwickelt — für alle, die sich **natives Multi-Monitor-Feeling + KVM** über WLAN / Gigabit-LAN wünschen, ohne ihren Gaming-PC anzutasten:

| Feature | **Screen2PC `v2.0`** | Windows Miracast | spacedesk | Parsec / Moonlight |
| :--- | :---: | :---: | :---: | :---: |
| **Gaming-PC bleibt 100 % treiberfrei & Anti-Cheat-sicher** | ✅ **Ja (User-Mode)** | ✅ Ja | ❌ Installiert PC-Treiber | ✅ Ja |
| **Echtes 10-Bit `scRGB`-HDR & >60 Hz (120/170 Hz / G-Sync)** | ✅ **Ja** | ❌ 60-Hz-SDR-Limit | ⚠️ Eingeschränkt | ⚠️ Nur Stream |
| **1–2 echte virtuelle Monitore (`IddCx 1.2`) am Laptop** | ✅ **Ja (Erweitern / Spiegeln)** | ✅ Ja | ✅ Ja | ⚠️ Braucht Dummy-Plug |
| **1000-Hz-Raw-Input-KVM + hookfreies Edge-KVM** | ✅ **Ja (Ohne Hooks)** | ⚠️ Basis-UIBC | ⚠️ Basis | ✅ Game-fokussiert |
| **100 % lokales LAN (Keine Cloud, kein Account)** | ✅ **Ja** | ✅ Ja | ✅ Ja | ❌ Cloud-Login (Parsec) |
| **Verlustfreies `DLT3`-QOI für Text + HEVC 10-Bit + RS-FEC** | ✅ **Ja** | ❌ | ❌ | ❌ |
| **WASAPI-Audio + Drag & Drop Dateitransfer + WoL** | ✅ **Integriert** | ❌ | ❌ | ❌ |
| **Ressourcenbedarf** | **Nur wenige MB RAM (C++20)** | System-Feature | Schwerer Dienst | Electron / Runtime |

---

## Alle Features im Überblick (`v2.0.0`)

* **Windows-11-Mica + Direct2D/DirectWrite 5-Tab-UI:** Hardwarebeschleunigte, flackerfreie Win11-Mica-Oberfläche (`Dashboard`, `Monitore`, `Dateitransfer`, `Einstellungen`, `Diagnose`) mit **System / Dunkel / Hell**-Theme, **Auto / DE / EN**-Sprachwechsel, **4 Live-KPI-Sparklines** (`FPS`, `Encode/Decode-Latenz`, `Bitrate`, `Jitter / FEC`) und integriertem Diagnose-Log-Viewer.
* **1 bis 2 virtuelle Monitore (`IddCx 1.2`) + scharfe Cursor-Erfassung:** Erweitern auf alle PC-Monitore, nur Monitor 1, nur Monitor 2 oder Laptop-Display spiegeln — live umschaltbar. Kombiniert DXGI Desktop Duplication mit einem Dual-Pass-Win32-Cursor-Fallback (`PollWin32CursorFallback`), sodass Text-/I-Beam-Mauszeiger etwa in Word oder Code-Editoren ohne Doppel- oder Flacker-Cursor gestochen scharf sichtbar bleiben.
* **1-Klick-Desktop-Profile (`Arbeit / Text`, `Video / Kino`, `Akku / Mobil`, `Benutzerdefiniert`):** Schaltet abgestimmte Presets aus Codec, Smooth-VSync, Audio, Monitor-Modus, FPS-Limit und Laptop-Abdunkelung sofort um — live synchronisiert zwischen Laptop, PC und In-Stream-Quick-HUD.
* **Quad-Codec-Pipeline + Qualitäts-Schalter `Auto | Erweitert`:**
  * **H.264 Low-Latency (`AMF+CS` / `QuickSync` / `NVENC` / `NVDEC Direct`):** 0 B-Frames, 0-Frame-DPB-Delay.
  * **HEVC (H.265) 8-Bit Low-Latency (`AMF+CS` / `NVDEC Direct`):** Direkter AMD-`amfrt64.dll`-Encoder mit `cs_5_0`-Compute-Shader (`BGRA → NV12`), BT.709-Studio-Farbraum, `MaxQP <= 30`, VBAQ und geklemmtem CAS-Micro-Contrast.
  * **HEVC 10-Bit (`Main10` / `P010`):** Durchgängige 10-Bit-Pipeline (`AMF Main10 P010` → `NVDEC P016` → `DXGI_FORMAT_P010`-Shader) mit vorgeschaltetem AMF-`GetCaps()`-Hardware-Check und automatischem Fallback auf 8-Bit HEVC.
  * **Delta Lossless (`DLT3`, RGB 4:4:4):** GPU-Compute (`cs_5_0` 64×64-Tile-Diff) + reiner C++20-**QOI**-Lossless-Hybrid + XOR/LZ4 + DXGI `MoveRects` — **100 % verlustfrei und gestochen scharf selbst beim Scrollen von Webseiten**.
  * **`Auto | Erweitert`-Schalter & Zero-Encode Idle-Skip:** Im `Auto`-Modus wird die höchstmögliche scharfe Bitrate gehalten und dynamisch die **FPS (mit hartem `>= 20 FPS`-Minimum)** inkl. phasengesperrtem QPC-Pacing angepasst; `Erweitert` bietet manuelle `15–200 Mbit/s` & `Auto / 30 / 60 / 90 / 120 FPS`. Bei Stillstand (0 geänderte GPU-Tiles) entfallen Encode und WLAN-Versand komplett.
* **10-Control Frosted Auto-Hide Quick-HUD + Netzwerk-Qualitätsampel:** Halbtransparente D3D11-Leiste oben im Streamfenster mit **Netzwerk-Qualitätspunkt (`Gut / Mittel / Schlecht` aus Jitter + FEC-Statistik)**, **FPS, Latenz, Bitrate & Codec** sowie 10 klickbaren Controls: **`Profil`**, **`Codec`**, **`FPS`**, **`Smooth`**, **`Ton/Stumm`**, **Inline-`Lautstärke`-Regler**, **`KVM`**, **`Vollbild/Fenster`**, **`Auto / Pin`** und **`Ausblenden`**.
* **WASAPI-Loopback-Audio + Live-Lautstärke & Ausgabegeräte-Wahl (`UDP 48219`):** Überträgt den gesamten Laptop-Ton als `48 kHz` Stereo 16-Bit PCM (`5-ms`-Pakete) mit Silence-Gating (`> 200 ms`), auswählbarem PC-**WASAPI-Ausgabegerät**, stufenloser **0–100 %-Lautstärke** und direktem Stummschalten.
* **Treiberfreies 1000-Hz-KVM, Edge-KVM & interaktive Custom-Hotkeys:** Raw Input (`WM_INPUT` + `ClipCursor` + `SetCursor(nullptr)`), unabhängige **KVM-Maus- & Scroll-Tempo-Regler** (`25–500 %`), frei belegbare Sender-/Receiver-Tastenkürzel inkl. Konfliktprüfung (`Hotkeys.*`) sowie **Edge-KVM (`Aus / Links / Rechts / Oben / Unten`)** — an der gewählten Bildschirmkante nahtlos zwischen Laptop und PC wechseln (**100 % User-Mode, ohne Hooks**).
* **UDP-Video + Reed-Solomon-FEC (`48216–48217`) & nahtloser Auto-Reconnect:** GF(2⁸)-Cauchy-RS-FEC repariert WLAN-Paketverluste ohne TCP-Head-of-Line-Blocking, kombiniert mit TCP-Fallback für Groß-Frames und nahtlosem Socket-Reconnect.
* **PC-seitiges Fernverbinden (`UDP 48218`) & Wake-on-LAN (`UDP 9`):** Vertraute Geräte im Schlaf-/Offline-Modus direkt per **Wake-on-LAN** Magic Packet wecken und vom Receiver-Dashboard oder System-Tray aus verbinden.
* **Echtes `scRGB`-HDR & Inline-Farbkalibrierung pro Monitor:** 16-Bit-Floating-Point `scRGB` (`R16G16B16A16_FLOAT`) mit `DISPLAYCONFIG_SDR_WHITE_LEVEL`-Abgleich + visuelle Monitorkarten mit direkten Inline-Reglern für Helligkeit, Gamma, Kontrast, Sättigung & RGB-Gain.
* **Streamfenster OLE Drag & Drop, Transfer-Toast & Verlauf (`TCP 48214`):** Synchronisiert Text & Bilder (`CF_DIB`); Dateien oder ganze Ordner lassen sich ins Dateitransfer-Tab **oder direkt auf jedes offene Streamfenster (`IDropTarget`)** ziehen — inkl. Drop-Overlay, Fortschritts-Toast unten rechts, Abbruch und persistentem **Transfer-Verlauf** mit *„Im Explorer öffnen“*.
* **Laptop-Zuklappen-Schutz, Abdunkelung, Installer & Auto-Updater:** Sicherer Standby-Bypass beim Zuklappen (`PowrProf` + atomares INI-Restore), optionale Laptop-Display-Abdunkelung (`ESC`/Doppelklick zum Aufwecken), Inno-Setup-x64-Installer, akkufester Aufgabenplanungs-Autostart und 1-Klick-GitHub-Auto-Updater.

---

## Screenshots

| Laptop Sender — Dashboard, Profile & Live-Sparklines | PC Receiver — Visuelle Monitorkarten & Inline-HDR-Regler |
| :---: | :---: |
| ![Sender Dashboard](docs/images/sender-connection.png) | ![Receiver Monitors](docs/images/receiver-monitors.png) |

| In-Stream 10-Control Frosted Quick-HUD & OLE Drag-Drop | PC Receiver — Dateitransfer & Verlauf |
| :---: | :---: |
| ![In-Stream Quick-HUD](docs/images/stream-hud.png) | ![Receiver Transfer](docs/images/receiver-transfer.png) |

| Laptop Sender — Helles Mica-Design & Custom-Hotkeys | PC Receiver — Edge-KVM, Quick-HUD & Hotkeys |
| :---: | :---: |
| ![Sender Settings Light](docs/images/sender-settings.png) | ![Receiver Settings](docs/images/receiver-settings.png) |

---

## Unterstützte Hardware & Voraussetzungen

Screen2PC läuft auf praktisch jedem modernen **64-Bit-Windows-10/11-PC und -Laptop** im selben Heimnetz und aktiviert je nach verbauter GPU automatisch den schnellsten Hardware-Pfad:

| Komponente | Laptop (Sender — `Screen2PC.Sender.exe`) | Gaming-/Desktop-PC (Empfänger — `Screen2PC.Receiver.exe`) |
| :--- | :--- | :--- |
| **Betriebssystem** | **Windows 10 x64 (1809+)** oder **Windows 11 x64** *(Win 11 Mica empfohlen)* | **Windows 10 x64 (1809+)** oder **Windows 11 x64** *(100 % portabel & treiberfrei)* |
| **CPU / RAM** | Beliebige `x64`-CPU (AMD / Intel) · **4 GB+ RAM** | Beliebige `x64`-CPU (AMD / Intel) · **4 GB+ RAM** |
| **GPU & Codecs** | **Jede Direct3D-11-GPU (`cs_5_0`):**<br>• **AMD Ryzen / Radeon:** Direkter **AMD AMF (`amfrt64.dll`)** für `H.264`, `HEVC` & `HEVC 10-Bit (P010)` + `cs_5_0`-Farbkonvertierung & Idle-Skip.<br>• **Intel / Nvidia:** Hardware-**Media-Foundation-MFT** (QuickSync / NVENC) + GPU-Compute **`Delta Lossless (DLT3)`**. | **Jede Direct3D-11-GPU (`11_0` / `11_1`):**<br>• **Nvidia GTX / RTX:** Direktes **NVDEC (`nvcuvid.dll`)** Zero-Delay-Hardware-Decoding für `H.264`, `HEVC 8-Bit` & **`HEVC 10-Bit (P010)`** — *keine MS-Store-HEVC-Erweiterung nötig!*<br>• **AMD / Intel:** Zero-Copy **DXVA2 / Media Foundation** + direkter `NV12`/`P010` → `scRGB`-HDR-Shader. |
| **Netzwerk** | Gleiches lokales Subnetz (**WLAN 5/6/6E** oder LAN) | Gleiches lokales Subnetz (**Gigabit-LAN** empfohlen, oder schnelles WLAN) |
| **Rechte** | **1× Admin** zur Installation des `IddCx`-Display-Treibers *(Spiegeln geht auch ohne Treiber)* | **Standard-Benutzer** reicht aus *(optional 1× Admin für Firewall-Freigabe)* |

---

## Schnellstart

### Option A: Windows-Installer (Empfohlen)
1. **Download:** Lade `Screen2PC-Setup-x64.exe` aus dem [**aktuellen Release**](https://github.com/Aminomed/Screen2PC/releases/latest) auf **PC** und **Laptop** herunter.
2. **Auf dem Gaming-PC:** Starte den Installer und wähle **PC (Empfänger)** — bleibt **100 % treiberfrei**, richtet die privaten LAN-Firewall-Regeln ein und aktiviert optional den Tray-Autostart.
3. **Auf dem Laptop:** Starte den Installer und wähle **Laptop (Sender)** — installiert den UMDF-v2-Virtual-Display-Treiber `Screen2PC.Driver` (**kein Windows-Test-Signing nötig**) und richtet optional den akkufesten Autostart ein.
4. **Erste Kopplung:** Öffne **Screen2PC Sender** am Laptop, wähle deinen PC, klicke **Verbinden (`Ctrl+Shift+K`)** und gib die 6-stellige PIN vom PC-Bildschirm ein. Danach vertrauen sich beide Geräte dauerhaft — künftige Verbindungen klappen automatisch vom **Laptop** oder per **1-Klick direkt vom PC / PC-Tray** (inkl. **Wake-on-LAN**).

### Option B: Portables ZIP
* Lade `Screen2PC-Windows-x64.zip` aus dem [**aktuellen Release**](https://github.com/Aminomed/Screen2PC/releases/latest) herunter und entpacke das Archiv auf beiden Geräten.
* Auf dem **Gaming-PC** starte `Screen2PC.Receiver.exe` (keine Installation nötig; optional unter Einstellungen **Firewall-Ports öffnen (Admin)** klicken).
* Auf dem **Laptop** führe einmalig `scripts\install_driver.ps1` als Admin aus (für erweiterte virtuelle Monitore) und starte dann `Screen2PC.Sender.exe`.

> **Hinweis zu Windows SmartScreen:** Da Screen2PC ein unabhängiges Open-Source-Projekt ohne EV-Code-Signing-Zertifikat ist, kann beim ersten Start eine SmartScreen-Warnung erscheinen (*„Weitere Informationen → Trotzdem ausführen“*). Alternativ lässt sich alles direkt aus dem Quellcode über Visual Studio 2022 / GitHub Actions selbst bauen.

---

## Sicherheit & Datenschutz

* **100 % lokales Netz:** Bilddaten, Audio, KVM-Eingaben, Zwischenablage und Dateien verlassen niemals dein lokales LAN/WLAN. Die einzige optionale Internet-Anfrage ist die Update-Prüfung gegen GitHub Releases (in den Einstellungen abschaltbar).
* **Kryptographische 6-stellige PIN + gegenseitige Vertrauenslisten:** Unbekannte Sender müssen eine per `BCryptGenRandom` erzeugte PIN eingeben (`Pairing.cpp`, Constant-Time-Prüfung). Eine laufende Session wird erst nach bestandener Protokoll-`v3`- und PIN/MAC-Prüfung abgelöst. Fernverbindungs-Trigger (UDP `48218`) werden strikt gegen die `TrustedDevices`-Liste des Laptops geprüft.
* **Path-Traversal-Schutz:** Alle relativen Dateipfade werden bereinigt (`SanitizeRelativePath`), `..` / UNC / Laufwerkspfade werden blockiert; Downloads landen ausschließlich in `%USERPROFILE%\Downloads\Screen2PC`.
* **Saubere Deinstallation:** Über Windows **Apps & Features** oder per `scripts\uninstall_driver.ps1` (Admin) am Laptop restlos entfernbar.

---

<details>
<summary><strong>Under the Hood — Architektur & Low-Latency-Technik</strong></summary>

```mermaid
flowchart LR
    subgraph Laptop["Laptop (Screen2PC.Sender.exe + IddCx 1.2)"]
        VDD["IddCx 1.2 Virtuelle Monitore"] --> DXGI["DXGI Desktop Duplication + Win32 Cursor"]
        DXGI --> GPU["GPU Compute: cs_5_0 Tile Diff & BGRA→NV12/P010"]
        GPU --> ENC["AMD AMF Direct / MF MFT / DLT3 QOI"]
        AUD["WASAPI Loopback Audio"] --> AUDS["AudioSender (5 ms PCM16)"]
    end

    ENC -- "UDP 48216–48217 (RS-FEC) + TCP 48212–48213" --> DEC
    AUDS -- "UDP 48219" --> AUDR
    KVM_PC -- "UDP 48215 + TCP 48211" --> KVM_L["SendInput (1000 Hz)"]
    CTRL["TCP 48211 Control · TCP 48214 Files · UDP 48210/48218/9"] <--> CTRL_PC["Control / FileTransfer / WoL"]

    subgraph PC["Gaming-PC (Screen2PC.Receiver.exe — 100 % Treiberfrei)"]
        DEC["Nvidia NVDEC Direct / MF DXVA"] --> REN["D3D11Renderer (NV12/P010 → scRGB HDR, Quick-HUD, OLE Drop)"]
        AUDR["AudioReceiver (WASAPI Shared)"]
        KVM_PC["WM_INPUT Raw Input + Hookfreies Edge-KVM"]
    end
```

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

</details>

---

## Selbst kompilieren

* **Voraussetzungen:** Visual Studio 2022 (`v143` C++20), Windows 11 SDK + WDK NuGet (`10.0.26100.2454` über `packages.config`).
* `Screen2PC.sln` öffnen, NuGet-Pakete wiederherstellen und **`Release | x64`** bauen.
* `out\Release\x64\Screen2PC.Tests.exe` führt alle **25 automatisierten Unit- & Integrationstest-Suiten** aus.

---

## Lizenz

Veröffentlicht unter der [MIT-Lizenz](LICENSE). Wenn dir Screen2PC gefällt, lass gerne einen ⭐ auf GitHub da!
