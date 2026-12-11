#include "ReceiverEngine.h"
#include "D3D11Renderer.h"
#include "../common/CodecH264.h"
#include "../common/CodecDelta.h"
#include "../common/KvmInput.h"
#include "../common/Lang.h"
#include "../common/Logger.h"
#include "../common/UdpVideoFec.h"

#include <bcrypt.h>
#include <objbase.h>
#include <ole2.h>
#include <algorithm>
#include <chrono>
#include <cstring>

namespace s2p {

namespace {

struct ComScope {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComScope() {
        if (SUCCEEDED(hr)) {
            CoUninitialize();
        }
    }
};

struct OleScope {
    HRESULT hr = OleInitialize(nullptr);
    ~OleScope() {
        if (SUCCEEDED(hr)) {
            OleUninitialize();
        }
    }
};

struct EnumMonEntry {
    MonitorDesc desc{};
    HMONITOR hMon = nullptr;
};

BOOL CALLBACK MonitorEnumCb(HMONITOR hMon, HDC, LPRECT, LPARAM data) {
    auto* list = reinterpret_cast<std::vector<EnumMonEntry>*>(data);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) return TRUE;

    EnumMonEntry entry{};
    entry.hMon = hMon;
    MonitorDesc& md = entry.desc;
    md.left = mi.rcMonitor.left;
    md.top = mi.rcMonitor.top;
    md.right = mi.rcMonitor.right;
    md.bottom = mi.rcMonitor.bottom;
    md.width = static_cast<uint32_t>(std::max<LONG>(1, mi.rcMonitor.right - mi.rcMonitor.left));
    md.height = static_cast<uint32_t>(std::max<LONG>(1, mi.rcMonitor.bottom - mi.rcMonitor.top));
    md.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) ? 1 : 0;
    md.refreshHz = 60;

    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
        if (dm.dmPelsWidth > 0 && dm.dmPelsHeight > 0) {
            md.width = dm.dmPelsWidth;
            md.height = dm.dmPelsHeight;
        }
        if (dm.dmDisplayFrequency >= 24) {
            md.refreshHz = dm.dmDisplayFrequency;
        }
    }

    wcsncpy_s(md.friendlyName, _countof(md.friendlyName), mi.szDevice, _TRUNCATE);
    list->push_back(entry);
    return TRUE;
}

std::vector<EnumMonEntry> EnumerateLocalMonitorEntries() {
    std::vector<EnumMonEntry> entries;
    EnumDisplayMonitors(nullptr, nullptr, MonitorEnumCb, reinterpret_cast<LPARAM>(&entries));
    // Sort primary monitor first, then left-to-right
    std::sort(entries.begin(), entries.end(), [](const EnumMonEntry& a, const EnumMonEntry& b) {
        if (a.desc.isPrimary != b.desc.isPrimary) return a.desc.isPrimary > b.desc.isPrimary;
        if (a.desc.left != b.desc.left) return a.desc.left < b.desc.left;
        return a.desc.top < b.desc.top;
    });
    if (entries.size() > kMaxMonitors) {
        entries.resize(kMaxMonitors);
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        entries[i].desc.index = static_cast<uint32_t>(i);
    }
    return entries;
}

void CopyWideSafe(wchar_t* dst, size_t dstChars, const std::wstring& src) {
    if (!dst || dstChars == 0) return;
    wcsncpy_s(dst, dstChars, src.c_str(), _TRUNCATE);
}

void FillRandomNonce(uint8_t* dst, size_t len) {
    if (!dst || len == 0) return;
    if (BCRYPT_SUCCESS(BCryptGenRandom(nullptr, dst, static_cast<ULONG>(len), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        return;
    }
    uint64_t t = GetTickCount64();
    for (size_t i = 0; i < len; ++i) {
        t ^= (t << 13);
        t ^= (t >> 7);
        dst[i] = static_cast<uint8_t>((t >> ((i & 7) * 8)) & 0xFFu);
    }
}

bool WaitAndRecvRaw(TcpSocket& sock,
                    PacketHeader& hdr,
                    std::vector<uint8_t>& payload,
                    uint16_t& outRemoteVer,
                    bool& outVerMismatch,
                    int maxWaitMs,
                    const std::atomic<bool>& stop) {
    outRemoteVer = 0;
    outVerMismatch = false;
    int waited = 0;
    while (waited < maxWaitMs && !stop.load() && sock.IsValid()) {
        int step = std::min(100, maxWaitMs - waited);
        int wr = sock.WaitReadable(step);
        if (wr < 0) return false;
        if (wr > 0) {
            return sock.RecvPacketRaw(hdr, payload, outRemoteVer, outVerMismatch);
        }
        waited += step;
    }
    return false;
}

} // namespace

ReceiverEngine::~ReceiverEngine() {
    Stop();
}

void ReceiverEngine::SetConfigIniPath(const std::wstring& iniPath) {
    std::lock_guard<std::mutex> lock(m_cfgMutex);
    m_configIniPath = iniPath;
}

void ReceiverEngine::SetPinCallbacks(PinShowCallback onShow, PinDismissCallback onDismiss) {
    std::lock_guard<std::mutex> lock(m_cfgMutex);
    m_onPinShow = std::move(onShow);
    m_onPinDismiss = std::move(onDismiss);
}

void ReceiverEngine::SetVersionMismatchCallback(VersionMismatchCallback cb) {
    std::lock_guard<std::mutex> lock(m_cfgMutex);
    m_onVersionMismatch = std::move(cb);
}

void ReceiverEngine::SetHudSyncCallback(HudSyncCallback cb) {
    std::lock_guard<std::mutex> lock(m_hudSyncMutex);
    m_hudSyncCb = std::move(cb);
}

void ReceiverEngine::NotifyHudSync() {
    HudSyncCallback cb;
    {
        std::lock_guard<std::mutex> lock(m_hudSyncMutex);
        cb = m_hudSyncCb;
    }
    if (cb) {
        cb();
    }
}

std::vector<TrustedDeviceEntry> ReceiverEngine::GetTrustedDevices() const {
    std::wstring ini;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        ini = m_configIniPath;
    }
    return LoadTrustedDevices(ini);
}

bool ReceiverEngine::RemoveTrustedDeviceByKey(const std::wstring& key) {
    std::wstring ini;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        ini = m_configIniPath;
    }
    return RemoveTrustedDevice(ini, key);
}

bool ReceiverEngine::ClearAllTrustedDevices() {
    std::wstring ini;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        ini = m_configIniPath;
    }
    return ClearTrustedDevices(ini);
}

bool ReceiverEngine::SendWakeOnLanToLaptop(const TrustedDeviceEntry& laptop) const {
    uint8_t mac[6]{};
    if (!ParseMacAddress(laptop.macStr, mac)) {
        return false;
    }
    return SendWakeOnLan(mac, WideToUtf8(laptop.lastIp));
}

namespace {

bool ParseMacText(const std::wstring& macStr, uint8_t outMac[6]) {
    std::wstring clean;
    clean.reserve(12);
    for (wchar_t c : macStr) {
        if ((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F')) {
            clean.push_back(c);
        }
    }
    if (clean.size() != 12) return false;
    return ParseHex(clean, outMac, 6) && !IsAllZero(outMac, 6);
}

} // namespace

std::vector<RemoteLaptopProbeResult> ReceiverEngine::ProbeRemoteLaptops(uint32_t timeoutMs) const {
    std::vector<RemoteLaptopProbeResult> results;
    std::wstring ini;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        ini = m_configIniPath;
    }

    UdpSocket udp;
    if (!udp.Bind(0, true)) {
        return results;
    }

    const uint32_t nonce = static_cast<uint32_t>(GetTickCount64() ^ (GetCurrentProcessId() << 12));
    struct {
        PacketHeader hdr;
        RemoteConnectReqPayload body;
    } pkt{};
    pkt.hdr = MakeHeader(MsgType::RemoteConnectReq, sizeof(RemoteConnectReqPayload));
    pkt.body.nonce = nonce;
    pkt.body.controlPort = kPortControl;
    pkt.body.flags = kRemoteConnectFlagProbe;
    CopyWideSafe(pkt.body.pcName, _countof(pkt.body.pcName), GetHostComputerName());
    GetLocalPrimaryMac(pkt.body.pcMac);
    LoadOrCreateLocalDeviceId(ini, pkt.body.pcDeviceId, L"Receiver");
    pkt.body.pcVersion = CurrentAppVersionTuple();

    udp.Broadcast(kPortRemoteConnect, &pkt, sizeof(pkt));
    auto trusted = LoadTrustedDevices(ini);
    for (const auto& td : trusted) {
        std::string ip = WideToUtf8(td.lastIp);
        if (!ip.empty()) {
            udp.SendTo(ip, kPortRemoteConnect, &pkt, sizeof(pkt));
        }
    }

    const ULONGLONG deadline = GetTickCount64() + std::max<uint32_t>(150, timeoutMs);
    uint8_t buf[1024]{};
    while (GetTickCount64() < deadline) {
        std::string fromIp;
        uint16_t fromPort = 0;
        int n = udp.RecvFrom(buf, sizeof(buf), fromIp, fromPort, 80);
        if (n <= 0) continue;
        if (static_cast<size_t>(n) < sizeof(PacketHeader) + sizeof(RemoteConnectRespPayload)) continue;

        PacketHeader hdr{};
        std::memcpy(&hdr, buf, sizeof(hdr));
        if (hdr.magic != kProtocolMagic || hdr.version != kProtocolVersion ||
            hdr.type != static_cast<uint16_t>(MsgType::RemoteConnectResp)) {
            continue;
        }
        RemoteConnectRespPayload resp{};
        std::memcpy(&resp, buf + sizeof(PacketHeader), sizeof(resp));
        if (resp.nonce != nonce) continue;
        resp.laptopName[_countof(resp.laptopName) - 1] = L'\0';

        RemoteLaptopProbeResult r;
        r.ip = fromIp;
        r.laptopName = resp.laptopName[0] ? std::wstring(resp.laptopName) : Utf8ToWide(fromIp);
        if (!IsAllZero(resp.laptopMac, 6)) {
            r.macStr = FormatMacAddress(resp.laptopMac);
        }
        if (!IsAllZero(resp.laptopDeviceId, 16)) {
            r.deviceIdHex = FormatHex(resp.laptopDeviceId, 16);
        }
        r.allowRemoteConnect = (resp.allowRemoteConnect != 0);
        r.isConnected = (resp.isConnected != 0);
        r.isTrusted = (resp.isTrusted != 0);
        r.version = resp.laptopVersion;

        bool dup = false;
        for (const auto& existing : results) {
            if ((!r.deviceIdHex.empty() && _wcsicmp(existing.deviceIdHex.c_str(), r.deviceIdHex.c_str()) == 0) ||
                (!r.macStr.empty() && _wcsicmp(existing.macStr.c_str(), r.macStr.c_str()) == 0) ||
                existing.ip == r.ip) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            results.push_back(std::move(r));
        }
    }
    return results;
}

RemoteConnectTriggerResult ReceiverEngine::RequestLaptopConnect(const TrustedDeviceEntry& laptop, uint32_t timeoutMs) const {
    RemoteConnectTriggerResult res;
    res.laptopName = laptop.name;
    res.laptopIp = WideToUtf8(laptop.lastIp);

    std::wstring ini;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        ini = m_configIniPath;
    }

    UdpSocket udp;
    if (!udp.Bind(0, true)) {
        res.message = L"Konnte UDP-Socket fuer Verbindungsanfrage nicht oeffnen.";
        return res;
    }

    const uint32_t nonce = static_cast<uint32_t>(GetTickCount64() ^ (GetCurrentProcessId() << 12) ^ 0x5A3C91E7u);
    struct {
        PacketHeader hdr;
        RemoteConnectReqPayload body;
    } pkt{};
    pkt.hdr = MakeHeader(MsgType::RemoteConnectReq, sizeof(RemoteConnectReqPayload));
    pkt.body.nonce = nonce;
    pkt.body.controlPort = kPortControl;
    pkt.body.flags = kRemoteConnectFlagNone;
    CopyWideSafe(pkt.body.pcName, _countof(pkt.body.pcName), GetHostComputerName());

    if (res.laptopIp.empty() || !GetMacForTargetIp(res.laptopIp, pkt.body.pcMac)) {
        GetLocalPrimaryMac(pkt.body.pcMac);
    }
    LoadOrCreateLocalDeviceId(ini, pkt.body.pcDeviceId, L"Receiver");
    if (!laptop.deviceIdHex.empty()) {
        ParseHex(laptop.deviceIdHex, pkt.body.targetLaptopDeviceId, 16);
    }
    if (!laptop.macStr.empty()) {
        ParseMacText(laptop.macStr, pkt.body.targetLaptopMac);
    }
    pkt.body.pcVersion = CurrentAppVersionTuple();

    // Send both unicast (fast direct path) and broadcast (handles DHCP IP changes on Wi-Fi)
    if (!res.laptopIp.empty()) {
        udp.SendTo(res.laptopIp, kPortRemoteConnect, &pkt, sizeof(pkt));
    }
    udp.Broadcast(kPortRemoteConnect, &pkt, sizeof(pkt));

    const ULONGLONG deadline = GetTickCount64() + std::max<uint32_t>(300, timeoutMs);
    uint8_t buf[1024]{};
    while (GetTickCount64() < deadline) {
        std::string fromIp;
        uint16_t fromPort = 0;
        int n = udp.RecvFrom(buf, sizeof(buf), fromIp, fromPort, 100);
        if (n <= 0) continue;
        if (static_cast<size_t>(n) < sizeof(PacketHeader) + sizeof(RemoteConnectRespPayload)) continue;

        PacketHeader hdr{};
        std::memcpy(&hdr, buf, sizeof(hdr));
        if (hdr.magic != kProtocolMagic || hdr.version != kProtocolVersion ||
            hdr.type != static_cast<uint16_t>(MsgType::RemoteConnectResp)) {
            continue;
        }
        RemoteConnectRespPayload resp{};
        std::memcpy(&resp, buf + sizeof(PacketHeader), sizeof(resp));
        if (resp.nonce != nonce) continue;
        resp.laptopName[_countof(resp.laptopName) - 1] = L'\0';

        res.responded = true;
        res.status = static_cast<RemoteConnectStatus>(resp.status);
        res.laptopIp = fromIp;
        if (resp.laptopName[0]) {
            res.laptopName = resp.laptopName;
        }
        res.accepted = (res.status == kRemoteConnectAccepted);

        switch (res.status) {
        case kRemoteConnectAccepted:
            res.message = L"Anfrage bestaetigt — " + res.laptopName + L" verbindet jetzt...";
            break;
        case kRemoteConnectAlreadyConnected:
            res.message = res.laptopName + L" ist bereits verbunden.";
            break;
        case kRemoteConnectDisabled:
            res.message = res.laptopName + L" erlaubt derzeit keine PC-Verbindungsanfragen (Einstellungen am Laptop pruefen).";
            break;
        case kRemoteConnectNotTrusted:
            res.message = L"Dieser PC ist auf " + res.laptopName + L" noch nicht als vertraut gelistet (bitte einmal vom Laptop aus verbinden).";
            break;
        case kRemoteConnectBusy:
            res.message = res.laptopName + L" stellt bereits eine Verbindung her.";
            break;
        default:
            res.message = L"Unbekannte Antwort vom Laptop.";
            break;
        }
        return res;
    }

    res.message = L"Keine Antwort von " + (res.laptopName.empty() ? L"Laptop" : res.laptopName) +
                  L" (Laptop im Standby, offline oder Screen2PC Sender laeuft nicht).";
    return res;
}

void ReceiverEngine::ShowHiddenStreamWindows() {
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (auto& w : m_workers) {
        w->showRequested.store(true, std::memory_order_release);
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SignalWake();
        }
    }
}

bool ReceiverEngine::HasHiddenStreamWindows() const {
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        if (w->hiddenByUser.load(std::memory_order_acquire)) {
            return true;
        }
    }
    return false;
}

std::vector<MonitorDesc> ReceiverEngine::EnumerateLocalMonitors() {
    auto entries = EnumerateLocalMonitorEntries();
    std::vector<MonitorDesc> list;
    list.reserve(entries.size());
    for (const auto& e : entries) {
        list.push_back(e.desc);
    }
    return list;
}

std::vector<MonitorDesc> ReceiverEngine::EnumerateLocalMonitorsWithHdr(std::vector<MonitorHdrInfo>& outHdr) {
    auto entries = EnumerateLocalMonitorEntries();
    std::vector<MonitorDesc> list;
    list.reserve(entries.size());
    outHdr.clear();
    outHdr.reserve(entries.size());

    for (const auto& e : entries) {
        list.push_back(e.desc);
        MonitorHdrInfo hdrInfo{};
        D3D11Renderer::QueryMonitorHdrInfo(e.hMon, hdrInfo);
        outHdr.push_back(std::move(hdrInfo));
    }
    return list;
}

void ReceiverEngine::RefreshLocalMonitorInfo() {
    std::vector<MonitorHdrInfo> hdr;
    auto mons = EnumerateLocalMonitorsWithHdr(hdr);
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_status.localMonitors = std::move(mons);
    m_status.localMonitorHdr = std::move(hdr);
}

void ReceiverEngine::SetMonitorColorConfig(uint32_t monitorIndex, const MonitorColorConfig& cfg) {
    if (monitorIndex >= kMaxMonitors) return;
    MonitorColorConfig clamped = cfg;
    ClampColorConfig(clamped);
    {
        std::lock_guard<std::mutex> lock(m_colorMutex);
        m_colorConfigs[monitorIndex] = clamped;
    }
    m_colorGeneration[monitorIndex].fetch_add(1, std::memory_order_release);
}

MonitorColorConfig ReceiverEngine::GetMonitorColorConfig(uint32_t monitorIndex) const {
    if (monitorIndex >= kMaxMonitors) return MonitorColorConfig{};
    std::lock_guard<std::mutex> lock(m_colorMutex);
    return m_colorConfigs[monitorIndex];
}

void ReceiverEngine::SetKvmMouseSpeedPct(uint32_t pct) {
    uint32_t clamped = KvmInput::ClampSpeedPct(pct);
    m_kvmMouseSpeedPct.store(clamped);
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetKvmMouseSpeedPct(clamped);
        }
    }
}

void ReceiverEngine::SetKvmScrollSpeedPct(uint32_t pct) {
    uint32_t clamped = KvmInput::ClampSpeedPct(pct);
    m_kvmScrollSpeedPct.store(clamped);
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetKvmScrollSpeedPct(clamped);
        }
    }
}

void ReceiverEngine::SetStreamHudEnabled(bool enabled) {
    m_streamHudEnabled.store(enabled);
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetHudVisible(enabled);
        }
    }
}

void ReceiverEngine::SetHudAutoHide(bool autoHide) {
    m_hudAutoHide.store(autoHide);
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetHudAutoHide(autoHide);
        }
    }
}

void ReceiverEngine::SetSmoothVSync(bool enabled) {
    m_smoothVSync.store(enabled);
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetSmoothVSync(enabled);
        }
    }
}

void ReceiverEngine::SetAudioEnabled(bool enabled) {
    m_audioEnabled.store(enabled);
    m_audioReceiver.SetEnabled(enabled);
}

void ReceiverEngine::SetAudioMuted(bool muted) {
    m_audioMuted.store(muted);
    m_audioReceiver.SetMuted(muted);
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetHudAudioMuted(muted);
        }
    }
    NotifyHudSync();
}

void ReceiverEngine::SetAudioVolumePct(uint32_t pct) {
    uint32_t clamped = std::clamp<uint32_t>(pct, 0u, 100u);
    m_audioVolumePct.store(clamped);
    m_audioReceiver.SetVolumePct(clamped);
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetHudAudioVolumePct(clamped);
        }
    }
}

void ReceiverEngine::SetAudioOutputDeviceId(const std::wstring& deviceId) {
    m_audioReceiver.SetOutputDeviceId(deviceId);
}

void ReceiverEngine::SetActiveProfile(DesktopProfileId id) {
    m_activeProfile.store(static_cast<uint8_t>(id));
    const std::wstring lbl = DesktopProfileCompactTag(id, lang::IsEnglish());
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetHudProfileLabel(lbl);
        }
    }
}

void ReceiverEngine::ApplyDesktopProfile(DesktopProfileId id) {
    m_activeProfile.store(static_cast<uint8_t>(id));
    const std::wstring lbl = DesktopProfileCompactTag(id, lang::IsEnglish());
    if (id != DesktopProfileId::Custom) {
        const auto spec = GetDesktopProfileSpec(id);
        SetSmoothVSync(spec.smoothVSync);
        SetAudioEnabled(spec.audioEnabled);
        SetKvmEnabled(spec.kvmEnabled);
        m_activeCodec.store(static_cast<uint8_t>(spec.codec));
        m_activeTargetFps.store(spec.targetFps);
        SendHudStreamControl(spec.codec,
                             spec.targetFps,
                             static_cast<uint8_t>(id),
                             spec.audioEnabled ? 1u : 2u,
                             spec.dimLaptop ? 1u : 2u);
    }
    {
        std::lock_guard<std::mutex> wl(m_workersMutex);
        for (const auto& w : m_workers) {
            std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
            if (w->activeRenderer) {
                w->activeRenderer->SetHudProfileLabel(lbl);
            }
        }
    }
    NotifyHudSync();
}

void ReceiverEngine::SetReceiverHotkeys(const ReceiverHotkeys& hk) {
    {
        std::lock_guard<std::mutex> lock(m_hotkeysMutex);
        m_hotkeys = hk;
    }
    m_hotkeysGen.fetch_add(1, std::memory_order_release);
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetHotkeys(hk);
        }
    }
}

ReceiverHotkeys ReceiverEngine::GetReceiverHotkeys() const {
    std::lock_guard<std::mutex> lock(m_hotkeysMutex);
    return m_hotkeys;
}

void ReceiverEngine::SetEdgeKvmMode(EdgeKvmMode mode) {
    m_edgeKvmMode.store(static_cast<uint8_t>(mode));
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetEdgeKvmMode(mode);
        }
    }
}

void ReceiverEngine::SetKvmKeyboardMode(KvmKeyboardMode mode) {
    m_kvmKeyboardMode.store(static_cast<uint8_t>(mode), std::memory_order_relaxed);
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        if (w->activeRenderer) {
            w->activeRenderer->SetKvmKeyboardMode(mode);
        }
    }
}

void ReceiverEngine::ForcePanicReleaseAll() {
    m_kvmEnabled.store(false);
    {
        std::lock_guard<std::mutex> wl(m_workersMutex);
        for (const auto& w : m_workers) {
            std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
            if (w->activeRenderer) {
                w->activeRenderer->ForcePanicRelease();
            }
        }
    }
    NotifyHudSync();
}

void ReceiverEngine::SendNetworkFeedback(uint32_t monitorIndex,
                                         uint8_t qualityLevel,
                                         double jitterMs,
                                         uint32_t fecRecoveredDelta,
                                         uint32_t fecDroppedDelta,
                                         double streamMbps) {
    const NetworkQualityLevel qLvl = static_cast<NetworkQualityLevel>(std::min<uint8_t>(2u, qualityLevel));
    double totalStreamMbps = 0.0;
    {
        std::lock_guard<std::mutex> wl(m_workersMutex);
        for (const auto& w : m_workers) {
            std::lock_guard<std::mutex> sl(w->statsMutex);
            totalStreamMbps += w->stats.mbps;
        }
    }
    if (totalStreamMbps <= 0.0) {
        totalStreamMbps = streamMbps;
    }

    FecRedundancyLevel recFec = FecRedundancyLevel::Normal;
    if (qLvl == NetworkQualityLevel::Poor || fecDroppedDelta > 0) {
        recFec = FecRedundancyLevel::High;
    } else if (qLvl == NetworkQualityLevel::Good && jitterMs < 3.0 && fecRecoveredDelta == 0) {
        recFec = FecRedundancyLevel::Minimal;
    }
    m_fecLevel.store(static_cast<uint8_t>(recFec), std::memory_order_relaxed);

    const uint64_t qosBps = ComputeAdaptiveTransferLimitBps(true, qLvl, jitterMs, totalStreamMbps);
    m_fileTransfer.SetMaxSendBytesPerSec(qosBps);
    m_fileQosLimitBps.store(qosBps, std::memory_order_relaxed);

    NetworkFeedbackPayload fb{};
    fb.monitorIndex = monitorIndex;
    fb.qualityLevel = static_cast<uint8_t>(qLvl);
    fb.recommendedFec = static_cast<uint8_t>(recFec);
    const double scaledJitter = std::clamp(jitterMs * 10.0, 0.0, 65535.0);
    fb.jitterMsX10 = static_cast<uint16_t>(scaledJitter);
    fb.fecRecoveredDelta = fecRecoveredDelta;
    fb.fecDroppedDelta = fecDroppedDelta;

    std::lock_guard<std::mutex> lock(m_ctrlSendMutex);
    if (m_activeCtrlSock.IsValid()) {
        m_activeCtrlSock.SendPacket(MsgType::NetworkFeedback, &fb, sizeof(fb));
    }
}

void ReceiverEngine::SendHudStreamControl(CodecType codec,
                                          uint32_t targetFps,
                                          uint8_t profileId,
                                          uint8_t audioControl,
                                          uint8_t dimControl) {
    HudStreamControlPayload req{};
    req.codec = static_cast<uint8_t>(codec);
    req.profileId = profileId;
    req.audioControl = audioControl;
    req.dimControl = dimControl;
    req.targetFps = targetFps;
    std::lock_guard<std::mutex> lock(m_ctrlSendMutex);
    if (m_activeCtrlSock.IsValid()) {
        m_activeCtrlSock.SendPacket(MsgType::HudStreamControl, &req, sizeof(req));
    }
}

bool ReceiverEngine::Start(bool startFullscreen) {
    Stop();
    m_stop = false;
    m_startFullscreen = startFullscreen;

    std::vector<MonitorHdrInfo> hdr;
    auto mons = EnumerateLocalMonitorsWithHdr(hdr);
    auto ips = GetLocalIPv4Addresses();

    if (!m_discoverySock.Bind(kPortDiscovery, true)) {
        Logger::Instance().Warn("RCV-UDP", L"Could not bind UDP discovery port " + std::to_wstring(kPortDiscovery));
    }
    if (!m_realtimeUdpSock.Bind(kPortRealtimeUdp, true)) {
        Logger::Instance().Warn("RCV-UDP", L"Could not bind realtime UDP port " + std::to_wstring(kPortRealtimeUdp));
    }
    if (!m_controlListenSock.Listen(kPortControl, 4)) {
        Logger::Instance().Error("RCV-TCP", L"Failed to listen on control port " + std::to_wstring(kPortControl));
        m_discoverySock.Close();
        m_realtimeUdpSock.Close();
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_status = ReceiverStatus{};
        m_status.running = true;
        m_status.localMonitors = mons;
        m_status.localMonitorHdr = hdr;
        m_status.localIps = ips;
        m_status.stateText = L"Bereit - Warte auf Verbindung vom Surface (Port " +
                             std::to_wstring(kPortControl) + L")";
    }

    m_running = true;
    m_discoveryThread = std::thread(&ReceiverEngine::DiscoveryLoop, this);
    if (m_realtimeUdpSock.IsValid()) {
        m_realtimeUdpThread = std::thread(&ReceiverEngine::RealtimeUdpLoop, this);
    }
    m_controlThread = std::thread(&ReceiverEngine::ControlAcceptLoop, this);
    Logger::Instance().Info("RCV-OK", L"Receiver listening on UDP " + std::to_wstring(kPortDiscovery) +
                            L"/" + std::to_wstring(kPortRealtimeUdp) +
                            L" / TCP " + std::to_wstring(kPortControl));
    return true;
}

void ReceiverEngine::Stop() {
    m_stop = true;
    m_running = false;
    DisconnectSession();

    m_discoverySock.Close();
    m_realtimeUdpSock.Close();
    m_controlListenSock.Close();

    if (m_discoveryThread.joinable()) m_discoveryThread.join();
    if (m_realtimeUdpThread.joinable()) m_realtimeUdpThread.join();
    if (m_controlThread.joinable()) m_controlThread.join();

    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_status.running = false;
    m_status.sessionActive = false;
    m_status.hasHiddenStreams = false;
    m_status.stateText = L"Gestoppt";
}

void ReceiverEngine::DiscoveryLoop() {
    uint8_t buf[2048]{};
    while (!m_stop && m_discoverySock.IsValid()) {
        std::string senderIp;
        uint16_t senderPort = 0;
        int n = m_discoverySock.RecvFrom(buf, sizeof(buf), senderIp, senderPort, 250);
        if (n <= 0) continue;
        if (static_cast<size_t>(n) < sizeof(PacketHeader) + sizeof(DiscoverReqPayload)) continue;

        PacketHeader hdr{};
        std::memcpy(&hdr, buf, sizeof(hdr));
        if (hdr.magic != kProtocolMagic || hdr.payloadSize > kMaxFrameBytes) continue;
        if (hdr.type != static_cast<uint16_t>(MsgType::DiscoverReq)) continue;

        if (hdr.version != kProtocolVersion) {
            VersionMismatchPayload vm{};
            vm.protocolVersion = kProtocolVersion;
            vm.appVersion = CurrentAppVersionTuple();
            CopyWideSafe(vm.message, _countof(vm.message), GetHostComputerName());

            struct {
                PacketHeader hdr;
                VersionMismatchPayload body;
            } vmReply{};
            vmReply.hdr = MakeHeader(MsgType::VersionMismatch, sizeof(VersionMismatchPayload));
            vmReply.body = vm;
            m_discoverySock.SendTo(senderIp, senderPort, &vmReply, sizeof(vmReply));
            continue;
        }

        DiscoverReqPayload req{};
        std::memcpy(&req, buf + sizeof(PacketHeader), sizeof(req));

        auto mons = EnumerateLocalMonitors();
        DiscoverRespPayload resp{};
        resp.senderNonce = req.senderNonce;
        resp.controlPort = kPortControl;
        resp.streamBasePort = kPortStreamBase;
        resp.monitorCount = static_cast<uint32_t>(std::min<size_t>(mons.size(), kMaxMonitors));
        CopyWideSafe(resp.pcName, _countof(resp.pcName), GetHostComputerName());
        for (uint32_t i = 0; i < resp.monitorCount; ++i) {
            resp.monitors[i] = mons[i];
        }
        resp.receiverVersion = CurrentAppVersionTuple();

        struct {
            PacketHeader hdr;
            DiscoverRespPayload body;
        } reply{};
        reply.hdr = MakeHeader(MsgType::DiscoverResp, sizeof(DiscoverRespPayload));
        reply.body = resp;
        m_discoverySock.SendTo(senderIp, senderPort, &reply, sizeof(reply));
    }
}

void ReceiverEngine::RealtimeUdpLoop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    uint8_t buf[512]{};
    std::vector<uint8_t> plainBuf;
    while (!m_stop && m_realtimeUdpSock.IsValid()) {
        std::string senderIp;
        uint16_t senderPort = 0;
        int n = m_realtimeUdpSock.RecvFrom(buf, sizeof(buf), senderIp, senderPort, 100);
        if (n <= 0) continue;

        std::shared_ptr<SessionCrypto> sessionCrypto;
        {
            std::lock_guard<std::mutex> cm(m_cryptoMutex);
            sessionCrypto = m_sessionCrypto;
        }
        const uint8_t* pktPtr = buf;
        size_t pktLen = static_cast<size_t>(n);
        if (sessionCrypto && sessionCrypto->IsValid()) {
            if (!sessionCrypto->DecryptUdpDatagram(
                    CryptoChannel::RealtimeUdp, /*expectFromSender=*/true, buf, pktLen, plainBuf)) {
                continue;
            }
            pktPtr = plainBuf.data();
            pktLen = plainBuf.size();
        }
        if (pktLen < sizeof(PacketHeader) + sizeof(CursorUpdateHeader)) continue;

        PacketHeader hdr{};
        std::memcpy(&hdr, pktPtr, sizeof(hdr));
        if (hdr.magic != kProtocolMagic || hdr.version != kProtocolVersion) continue;
        if (hdr.type != static_cast<uint16_t>(MsgType::CursorUpdate) ||
            hdr.payloadSize < sizeof(CursorUpdateHeader)) continue;

        if (hdr.reserved != 0) {
            uint32_t prev = m_lastCursorUdpSeq.load(std::memory_order_relaxed);
            if (static_cast<int32_t>(hdr.reserved - prev) <= 0) {
                continue;
            }
            m_lastCursorUdpSeq.store(hdr.reserved, std::memory_order_relaxed);
        }

        CursorUpdateHeader ch{};
        std::memcpy(&ch, pktPtr + sizeof(PacketHeader), sizeof(ch));

        std::lock_guard<std::mutex> wl(m_workersMutex);
        D3D11Renderer* targetRenderer = nullptr;
        std::unique_lock<std::mutex> rl;
        for (auto& w : m_workers) {
            if (w->targetMonitorIndex == ch.monitorIndex || w->monitorIndex == ch.monitorIndex) {
                rl = std::unique_lock<std::mutex>(w->rendererPtrMutex);
                targetRenderer = w->activeRenderer;
                break;
            }
        }
        if (!targetRenderer && !m_workers.empty()) {
            rl = std::unique_lock<std::mutex>(m_workers.front()->rendererPtrMutex);
            targetRenderer = m_workers.front()->activeRenderer;
        }
        if (targetRenderer) {
            targetRenderer->QueueCursorUpdate(ch.visible != 0, ch.x, ch.y, false, 0, 0, 0, 0, 0, 0, nullptr, 0);
        }
    }
}

void ReceiverEngine::ControlAcceptLoop() {
    while (!m_stop && m_controlListenSock.IsValid()) {
        std::string peerIp;
        TcpSocket client = m_controlListenSock.Accept(&peerIp, 250);
        if (!client.IsValid()) continue;

        Logger::Instance().Info("RCV-CONN", L"Incoming control connection from " + Utf8ToWide(peerIp));
        HandleControlClient(std::move(client), peerIp);
    }
}

void ReceiverEngine::HandleControlClient(TcpSocket clientSock, const std::string& peerIp) {
    // IMPORTANT: Never disconnect an active session until version check + PIN/MAC auth succeed.
    clientSock.TuneLowLatency(128 * 1024, 128 * 1024);
    clientSock.SetTimeouts(3000, 1000);

    std::wstring iniPath;
    PinShowCallback onPinShow;
    PinDismissCallback onPinDismiss;
    VersionMismatchCallback onVerMismatch;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        iniPath = m_configIniPath;
        onPinShow = m_onPinShow;
        onPinDismiss = m_onPinDismiss;
        onVerMismatch = m_onVersionMismatch;
    }

    PacketHeader hdr{};
    std::vector<uint8_t> payload;
    uint16_t remoteProtoVer = 0;
    bool rawVerMismatch = false;
    if (!WaitAndRecvRaw(clientSock, hdr, payload, remoteProtoVer, rawVerMismatch, 3500, m_stop)) {
        if (rawVerMismatch) {
            std::wstring msg = L"Surface nutzt Protokoll v" + std::to_wstring(remoteProtoVer) +
                               L", dieser PC erwartet Protokoll v" + std::to_wstring(kProtocolVersion) +
                               L" (App v" + FormatVersionTuple(CurrentAppVersionTuple()) +
                               L"). Bitte beide Apps per GitHub-Updater aktualisieren.";
            VersionMismatchPayload vm{};
            vm.protocolVersion = kProtocolVersion;
            vm.appVersion = CurrentAppVersionTuple();
            CopyWideSafe(vm.message, _countof(vm.message), msg);
            clientSock.SendPacket(MsgType::VersionMismatch, &vm, sizeof(vm));
            Logger::Instance().Warn("RCV-VER", msg);
            if (onVerMismatch) {
                onVerMismatch(remoteProtoVer, AppVersionTuple{}, msg);
            }
        } else {
            Logger::Instance().Warn("RCV-CTL", L"Expected HelloSender packet (timed out or closed).");
        }
        return;
    }

    if (hdr.type != static_cast<uint16_t>(MsgType::HelloSender) ||
        payload.size() < sizeof(HelloSenderPayload)) {
        Logger::Instance().Warn("RCV-CTL", L"Expected HelloSender packet.");
        return;
    }

    HelloSenderPayload helloSender{};
    std::memcpy(&helloSender, payload.data(), sizeof(helloSender));
    helloSender.senderName[_countof(helloSender.senderName) - 1] = L'\0';

    HelloCryptoExt senderCrypto{};
    bool senderWantsCrypto = false;
    if (payload.size() >= sizeof(HelloSenderPayload) + sizeof(HelloCryptoExt)) {
        std::memcpy(&senderCrypto, payload.data() + sizeof(HelloSenderPayload), sizeof(senderCrypto));
        senderWantsCrypto = EcdhKeyPair::IsValidCryptoExt(senderCrypto) && ((senderCrypto.flags & 1u) != 0);
    }

    // Resolve MAC from LAN ARP cache first, falling back to sender-supplied MAC
    uint8_t resolvedMac[6]{};
    if (!ResolvePeerMacFromIp(peerIp, resolvedMac) || IsAllZero(resolvedMac, 6)) {
        std::memcpy(resolvedMac, helloSender.senderMac, 6);
    }

    TrustedDeviceEntry matchedTrust{};
    bool trusted = false;
    if (!iniPath.empty()) {
        trusted = IsDeviceTrusted(iniPath, resolvedMac, helloSender.senderDeviceId, &matchedTrust);
    }

    if (trusted) {
        Logger::Instance().Info("RCV-AUTH",
            L"Trusted device auto-approved: " +
            (helloSender.senderName[0] ? std::wstring(helloSender.senderName) : Utf8ToWide(peerIp)) +
            L" (" + (!matchedTrust.macStr.empty() ? matchedTrust.macStr : matchedTrust.key) + L")");
        if (!iniPath.empty() && matchedTrust.lastIp != Utf8ToWide(peerIp) &&
            MakeTrustedDeviceKey(resolvedMac, helloSender.senderDeviceId) == matchedTrust.key) {
            SaveTrustedDevice(iniPath,
                              helloSender.senderName[0] ? std::wstring(helloSender.senderName) : matchedTrust.name,
                              resolvedMac,
                              helloSender.senderDeviceId,
                              peerIp);
        }
    } else {
        const std::string expectedPin = GeneratePin6();
        auto pinSession = std::make_shared<PinPopupSession>();
        pinSession->req.pinCode = expectedPin;
        pinSession->req.senderName = helloSender.senderName[0] ? std::wstring(helloSender.senderName) : L"Surface";
        pinSession->req.senderIp = peerIp;
        std::memcpy(pinSession->req.senderMac, resolvedMac, 6);
        std::memcpy(pinSession->req.senderDeviceId, helloSender.senderDeviceId, 16);
        pinSession->req.senderVersion = helloSender.senderVersion;

        if (onPinShow) {
            onPinShow(pinSession);
        }

        PairChallengePayload challenge{};
        FillRandomNonce(challenge.nonce, sizeof(challenge.nonce));
        CopyWideSafe(challenge.pcName, _countof(challenge.pcName), GetHostComputerName());
        challenge.pcVersion = CurrentAppVersionTuple();

        if (!clientSock.SendPacket(MsgType::PairChallenge, &challenge, sizeof(challenge))) {
            if (onPinDismiss) onPinDismiss();
            return;
        }

        Logger::Instance().Info("RCV-AUTH",
            L"PIN challenge issued for " + pinSession->req.senderName + L" (" + Utf8ToWide(peerIp) + L").");

        uint8_t remainingAttempts = 3;
        bool authed = false;
        const auto authDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);

        while (!m_stop && !pinSession->rejected.load() &&
               std::chrono::steady_clock::now() < authDeadline &&
               clientSock.IsValid()) {
            int wr = clientSock.WaitReadable(50);
            if (wr < 0) {
                break;
            }
            if (wr == 0) {
                continue;
            }

            PacketHeader phdr{};
            std::vector<uint8_t> ppayload;
            uint16_t pVer = 0;
            bool pMismatch = false;
            if (!clientSock.RecvPacketRaw(phdr, ppayload, pVer, pMismatch)) {
                if (pMismatch && onVerMismatch) {
                    onVerMismatch(pVer, AppVersionTuple{}, L"Versionskonflikt waehrend PIN-Pruefung.");
                }
                break;
            }

            if (phdr.type != static_cast<uint16_t>(MsgType::PairVerify) ||
                ppayload.size() < sizeof(PairVerifyPayload)) {
                break;
            }

            PairVerifyPayload pv{};
            std::memcpy(&pv, ppayload.data(), sizeof(pv));
            pv.pinCode[sizeof(pv.pinCode) - 1] = '\0';
            pv.senderName[_countof(pv.senderName) - 1] = L'\0';

            if (ConstantTimePinEquals(pv.pinCode, expectedPin.c_str(), 6)) {
                bool remember = pinSession->remember.load();
                uint8_t effectiveMac[6]{};
                if (!IsAllZero(resolvedMac, 6)) {
                    std::memcpy(effectiveMac, resolvedMac, 6);
                } else if (!IsAllZero(pv.senderMac, 6)) {
                    std::memcpy(effectiveMac, pv.senderMac, 6);
                } else {
                    std::memcpy(effectiveMac, helloSender.senderMac, 6);
                }
                const uint8_t* effectiveId = !IsAllZero(pv.senderDeviceId, 16)
                                                 ? pv.senderDeviceId
                                                 : helloSender.senderDeviceId;
                std::wstring devName = helloSender.senderName[0]
                                           ? std::wstring(helloSender.senderName)
                                           : (pv.senderName[0] ? std::wstring(pv.senderName) : Utf8ToWide(peerIp));

                bool saved = false;
                if (remember && !iniPath.empty()) {
                    saved = SaveTrustedDevice(iniPath, devName, effectiveMac, effectiveId, peerIp);
                }

                PairResultPayload pr{};
                pr.accepted = 1;
                pr.remembered = saved ? 1 : 0;
                pr.remainingAttempts = remainingAttempts;
                CopyWideSafe(pr.message, _countof(pr.message),
                             saved ? L"Gekoppelt und MAC gespeichert." : L"Gekoppelt.");
                if (clientSock.SendPacket(MsgType::PairResult, &pr, sizeof(pr))) {
                    authed = true;
                }
                Logger::Instance().Info("RCV-AUTH",
                    L"PIN verified for " + devName + (saved ? L" (MAC/Device saved to trusted list)." : L" (one-time session)."));
                break;
            }

            if (remainingAttempts > 0) {
                --remainingAttempts;
            }
            PairResultPayload pr{};
            pr.accepted = 0;
            pr.remembered = 0;
            pr.remainingAttempts = remainingAttempts;
            CopyWideSafe(pr.message, _countof(pr.message),
                         remainingAttempts > 0
                             ? L"Falsche PIN - bitte erneut versuchen."
                             : L"Zu viele falsche PIN-Eingaben.");
            clientSock.SendPacket(MsgType::PairResult, &pr, sizeof(pr));
            Logger::Instance().Warn("RCV-AUTH",
                L"Invalid PIN attempt from " + Utf8ToWide(peerIp) +
                L", remaining=" + std::to_wstring(remainingAttempts));
            if (remainingAttempts == 0) {
                break;
            }
        }

        if (!authed && pinSession->rejected.load() && clientSock.IsValid()) {
            PairResultPayload pr{};
            pr.accepted = 0;
            pr.remainingAttempts = 0;
            CopyWideSafe(pr.message, _countof(pr.message), L"Verbindung am PC abgelehnt.");
            clientSock.SendPacket(MsgType::PairResult, &pr, sizeof(pr));
            Logger::Instance().Warn("RCV-AUTH", L"Pairing request rejected by PC user.");
        }

        if (onPinDismiss) {
            onPinDismiss();
        }
        if (!authed) {
            clientSock.Close();
            return;
        }
    }

    // Authenticated! Now tear down any previous session cleanly before starting the new one.
    DisconnectSession();
    m_sessionStop = false;

    std::vector<MonitorHdrInfo> hdrList;
    auto mons = EnumerateLocalMonitorsWithHdr(hdrList);
    HelloReceiverPayload helloBase{};
    CopyWideSafe(helloBase.pcName, _countof(helloBase.pcName), GetHostComputerName());
    helloBase.monitorCount = static_cast<uint32_t>(std::min<size_t>(mons.size(), kMaxMonitors));
    for (uint32_t i = 0; i < helloBase.monitorCount; ++i) {
        helloBase.monitors[i] = mons[i];
    }
    helloBase.receiverVersion = CurrentAppVersionTuple();

    HelloReceiverIdentityExt idExt{};
    idExt.magic = kHelloReceiverExtMagic;
    if (!GetMacForTargetIp(peerIp, idExt.receiverMac)) {
        GetLocalPrimaryMac(idExt.receiverMac);
    }
    LoadOrCreateLocalDeviceId(iniPath, idExt.receiverDeviceId, L"Receiver");

    EcdhKeyPair ecdh;
    const bool wantCrypto = m_encryptionEnabled.load() && senderWantsCrypto && ecdh.Generate();
    HelloCryptoExt cryptoExt{};
    ecdh.FillCryptoExt(wantCrypto, cryptoExt);

    std::shared_ptr<SessionCrypto> sessionCrypto;
    if (wantCrypto) {
        sessionCrypto = ecdh.DeriveSessionCrypto(senderCrypto.ecdhPub, senderCrypto.nonce, /*isSender=*/false);
        if (!sessionCrypto || !sessionCrypto->IsValid()) {
            Logger::Instance().Error("RCV-CRY", L"ECDH session key derivation failed.");
            return;
        }
    }

    std::vector<uint8_t> helloBuf(sizeof(helloBase) + sizeof(idExt) + sizeof(cryptoExt));
    std::memcpy(helloBuf.data(), &helloBase, sizeof(helloBase));
    std::memcpy(helloBuf.data() + sizeof(helloBase), &idExt, sizeof(idExt));
    std::memcpy(helloBuf.data() + sizeof(helloBase) + sizeof(idExt), &cryptoExt, sizeof(cryptoExt));

    if (!clientSock.SendPacket(MsgType::HelloReceiver, helloBuf.data(), static_cast<uint32_t>(helloBuf.size()))) {
        return;
    }

    const bool linkEncrypted = (sessionCrypto && sessionCrypto->IsValid());
    {
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        m_sessionCrypto = sessionCrypto;
    }
    if (linkEncrypted) {
        clientSock.SetCrypto(sessionCrypto, CryptoChannel::ControlTcp, false);
        Logger::Instance().Info("RCV-CRY", L"LAN AES-256-GCM encryption negotiated (ECDH P-256).");
    } else {
        Logger::Instance().Info("RCV-CRY", m_encryptionEnabled.load()
            ? L"Peer did not enable encryption (running in compatibility mode)."
            : L"LAN encryption disabled by local setting.");
    }

    // Wait for StartSession (allow up to 15s for Sender SetupVirtualDisplays / SetDisplayConfig)
    if (!WaitAndRecvRaw(clientSock, hdr, payload, remoteProtoVer, rawVerMismatch, 15000, m_stop) ||
        hdr.type != static_cast<uint16_t>(MsgType::StartSession) ||
        payload.size() < sizeof(StartSessionPayload)) {
        Logger::Instance().Warn("RCV-CTL", L"Expected StartSession packet.");
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        m_sessionCrypto.reset();
        return;
    }

    StartSessionPayload startReq{};
    std::memcpy(&startReq, payload.data(), sizeof(startReq));
    uint32_t streamCount = std::min<uint32_t>(startReq.streamCount, static_cast<uint32_t>(kMaxMonitors));

    SessionAckPayload ack{};
    if (streamCount == 0 || mons.empty()) {
        ack.accepted = 0;
        ack.errorCode = 1;
        CopyWideSafe(ack.message, _countof(ack.message), L"Keine Zielmonitore verfuegbar.");
        clientSock.SendPacket(MsgType::SessionAck, &ack, sizeof(ack));
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        m_sessionCrypto.reset();
        return;
    }

    // Bind all stream listening sockets BEFORE sending SessionAck so Sender never gets ECONNREFUSED
    bool allListening = true;
    for (uint32_t i = 0; i < streamCount; ++i) {
        const auto& spec = startReq.streams[i];
        uint32_t targetIdx = std::min<uint32_t>(spec.monitorIndex, static_cast<uint32_t>(mons.size() - 1));
        const auto& md = mons[targetIdx];

        auto w = std::make_unique<StreamReceiverWorker>();
        w->monitorIndex = i;
        w->targetMonitorIndex = targetIdx;
        w->port = static_cast<uint16_t>(kPortStreamBase + i);
        w->expectedPeerIp = peerIp;
        w->targetMonitorRect = RECT{ md.left, md.top, md.right, md.bottom };
        w->expectedWidth = spec.width ? spec.width : md.width;
        w->expectedHeight = spec.height ? spec.height : md.height;
        uint32_t monHz = (md.refreshHz >= 24 && md.refreshHz <= 240) ? md.refreshHz : 60u;
        w->targetFps = (spec.targetFps >= 15 && spec.targetFps <= 240) ? spec.targetFps : monHz;
        w->desiredTargetFps.store(w->targetFps);
        w->startFullscreen = m_startFullscreen.load();
        w->stats.monitorIndex = i;
        w->stats.width = w->expectedWidth;
        w->stats.height = w->expectedHeight;

        if (!w->listenSock.Listen(w->port, 2)) {
            Logger::Instance().Error("RCV-STRM", L"Failed to listen on stream port " + std::to_wstring(w->port));
            allListening = false;
            break;
        }
        const uint16_t udpVideoPort = static_cast<uint16_t>(kPortVideoUdpBase + i);
        if (w->videoUdpSock.Bind(udpVideoPort)) {
            w->videoUdpSock.SetBufferSizes(256 * 1024, 8 * 1024 * 1024);
            w->videoUdpSock.SetNonBlocking(true);
        } else {
            Logger::Instance().Warn("RCV-STRM", L"Could not bind video UDP port " + std::to_wstring(udpVideoPort));
        }

        StreamReceiverWorker* raw = w.get();
        w->thread = std::thread([this, raw]() { RunStreamWorker(raw); });
        {
            std::lock_guard<std::mutex> wl(m_workersMutex);
            m_workers.push_back(std::move(w));
        }
    }

    if (!allListening) {
        StopStreamWorkers();
        ack.accepted = 0;
        ack.errorCode = 2;
        CopyWideSafe(ack.message, _countof(ack.message), L"Stream-Port konnte nicht geoeffnet werden.");
        clientSock.SendPacket(MsgType::SessionAck, &ack, sizeof(ack));
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        m_sessionCrypto.reset();
        return;
    }

    if (!m_fileListenSock.Listen(kPortFileTransfer, 2)) {
        Logger::Instance().Warn("FILE-RX", L"Could not listen on file transfer port " + std::to_wstring(kPortFileTransfer));
    }

    ack.accepted = 1;
    CopyWideSafe(ack.message, _countof(ack.message), L"OK");
    if (!clientSock.SendPacket(MsgType::SessionAck, &ack, sizeof(ack))) {
        m_fileListenSock.Close();
        StopStreamWorkers();
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        m_sessionCrypto.reset();
        return;
    }

    m_fileTransfer.SetMaxSendBytesPerSec(0);
    m_fecLevel.store(static_cast<uint8_t>(FecRedundancyLevel::Normal), std::memory_order_relaxed);
    m_fileQosLimitBps.store(0, std::memory_order_relaxed);
    m_fileTransfer.SetClipboardFilesReceivedCallback([this](const std::vector<std::wstring>& localPaths) {
        if (m_clipboardEnabled.load()) {
            m_clipboard.ApplyRemoteFiles(localPaths);
        }
    });

    if (m_fileListenSock.IsValid()) {
        m_fileAcceptThread = std::thread([this, sessionCrypto]() {
            TcpSocket fsock;
            for (int iter = 0; iter < 50 && !m_stop && !m_sessionStop && m_fileListenSock.IsValid(); ++iter) {
                fsock = m_fileListenSock.Accept(nullptr, 100);
                if (fsock.IsValid()) break;
            }
            m_fileListenSock.Close();
            if (fsock.IsValid() && !m_stop && !m_sessionStop) {
                m_fileTransfer.Start(std::move(fsock), L"", sessionCrypto, false);
            }
        });
    }

    clientSock.SetTimeouts(4000, 4000);
    {
        std::lock_guard<std::mutex> lock(m_ctrlSendMutex);
        m_activeCtrlSock = std::move(clientSock);
    }
    {
        std::lock_guard<std::mutex> pl(m_peerIpMutex);
        m_activePeerIp = peerIp;
    }
    m_mouseUdpSeq = 0;
    m_mouseBtnSeq = 0;
    m_lastCursorUdpSeq = 0;

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_status.sessionActive = true;
        m_status.encrypted = linkEncrypted;
        m_status.encryptionLabel = linkEncrypted ? L"AES-256-GCM" : L"";
        m_status.senderName = helloSender.senderName[0] ? std::wstring(helloSender.senderName) : Utf8ToWide(peerIp);
        m_status.senderIp = peerIp;
        m_status.senderVersion = helloSender.senderVersion;
        m_status.localMonitors = mons;
        m_status.localMonitorHdr = hdrList;
        m_status.stateText = L"Verbunden mit " + m_status.senderName + L" (" + Utf8ToWide(peerIp) +
                             L") - " + std::to_wstring(streamCount) + L" Display(s)";
    }

    m_activeCodec.store(startReq.streams[0].codec);
    m_activeTargetFps.store(0); // 0 = Auto until user cycles FPS
    m_audioReceiver.SetCrypto(sessionCrypto);
    m_audioReceiver.SetEnabled(m_audioEnabled.load());
    m_audioReceiver.SetMuted(m_audioMuted.load());
    m_audioReceiver.SetVolumePct(m_audioVolumePct.load());
    m_audioReceiver.Start(kPortAudioUdp);

    m_clipboard.SetEnabled(m_clipboardEnabled.load());
    m_clipboard.SetFileCopyCallback([this](const std::vector<std::wstring>& paths) {
        if (m_clipboardEnabled.load() && !m_sessionStop && m_fileTransfer.IsConnected()) {
            m_fileTransfer.QueueClipboardPaths(paths);
        }
    });
    m_clipboard.Start([this](uint32_t kind, uint64_t hash64, const std::vector<uint8_t>& data) {
        SendClipboardData(kind, hash64, data);
    });

    auto lastHeartbeat = std::chrono::steady_clock::now();
    while (!m_stop && !m_sessionStop && m_activeCtrlSock.IsValid()) {
        int wr = m_activeCtrlSock.WaitReadable(50);
        if (wr < 0) {
            Logger::Instance().Warn("RCV-CTL", L"Control socket closed during wait.");
            break;
        }
        if (wr == 0) {
            if (std::chrono::steady_clock::now() - lastHeartbeat > std::chrono::seconds(8)) {
                Logger::Instance().Warn("RCV-CTL", L"Heartbeat timeout from sender.");
                break;
            }
            continue;
        }

        PacketHeader chdr{};
        std::vector<uint8_t> cpayload;
        if (m_activeCtrlSock.RecvPacket(chdr, cpayload)) {
            lastHeartbeat = std::chrono::steady_clock::now();
            if (chdr.type == static_cast<uint16_t>(MsgType::StopSession)) {
                Logger::Instance().Info("RCV-CTL", L"Sender closed session.");
                break;
            } else if (chdr.type == static_cast<uint16_t>(MsgType::ReconfigureStream) &&
                       cpayload.size() >= sizeof(ReconfigureStreamPayload)) {
                ReconfigureStreamPayload rc{};
                std::memcpy(&rc, cpayload.data(), sizeof(rc));
                Logger::Instance().Info("RCV-CTL",
                    L"Live stream reconfigure stream=" + std::to_wstring(rc.streamIndex) +
                    L" codec=" + std::to_wstring(rc.codec) +
                    L" bitrate=" + std::to_wstring(rc.bitrateMbps) + L" Mbit/s" +
                    L" fps=" + std::to_wstring(rc.targetFps));
                std::lock_guard<std::mutex> wl(m_workersMutex);
                for (auto& w : m_workers) {
                    if (w->monitorIndex == rc.streamIndex && rc.targetFps >= 15 && rc.targetFps <= 240) {
                        w->desiredTargetFps.store(rc.targetFps);
                    }
                }
            } else if (chdr.type == static_cast<uint16_t>(MsgType::ClipboardSync) &&
                       cpayload.size() >= sizeof(ClipboardHeader)) {
                ClipboardHeader ch{};
                std::memcpy(&ch, cpayload.data(), sizeof(ch));
                if (ch.dataSize > 0 && ch.dataSize <= kMaxClipboardBytes &&
                    cpayload.size() >= sizeof(ch) + ch.dataSize) {
                    m_clipboard.ApplyRemote(ch.kind, ch.hash64, cpayload.data() + sizeof(ch), ch.dataSize);
                }
            }
        } else {
            int err = WSAGetLastError();
            if (err != WSAETIMEDOUT) {
                Logger::Instance().Warn("RCV-CTL", L"Control connection closed, wsa=" + std::to_wstring(err));
                break;
            }
        }
    }

    DisconnectSession();
}

void ReceiverEngine::SendClipboardData(uint32_t kind, uint64_t hash64, const std::vector<uint8_t>& data) {
    if (!m_clipboardEnabled.load() || m_sessionStop || data.empty() || data.size() > kMaxClipboardBytes) return;
    std::lock_guard<std::mutex> lock(m_ctrlSendMutex);
    if (!m_activeCtrlSock.IsValid()) return;
    ClipboardHeader ch{ kind, hash64, static_cast<uint32_t>(data.size()) };
    std::vector<uint8_t> pkt(sizeof(ch) + data.size());
    std::memcpy(pkt.data(), &ch, sizeof(ch));
    std::memcpy(pkt.data() + sizeof(ch), data.data(), data.size());
    m_activeCtrlSock.SendPacket(MsgType::ClipboardSync, pkt.data(), static_cast<uint32_t>(pkt.size()));
}

void ReceiverEngine::SendKvmMouse(const KvmMouseEvent& ev) {
    if (!m_kvmEnabled.load() || m_sessionStop) return;

    std::string peerIp;
    {
        std::lock_guard<std::mutex> pl(m_peerIpMutex);
        peerIp = m_activePeerIp;
    }
    std::shared_ptr<SessionCrypto> sessionCrypto;
    {
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        sessionCrypto = m_sessionCrypto;
    }

    if (ev.action == kMouseMove) {
        if (m_realtimeUdpSock.IsValid() && !peerIp.empty()) {
            struct {
                PacketHeader hdr;
                KvmMouseEvent body;
            } pkt{};
            pkt.hdr = MakeHeader(MsgType::KvmMouse, sizeof(KvmMouseEvent),
                                 ++m_mouseUdpSeq);
            pkt.body = ev;
            if (sessionCrypto && sessionCrypto->IsValid()) {
                std::vector<uint8_t> enc;
                if (sessionCrypto->EncryptUdpDatagram(
                        CryptoChannel::RealtimeUdp, /*isSender=*/false, &pkt, sizeof(pkt), enc)) {
                    m_realtimeUdpSock.SendTo(peerIp, kPortRealtimeUdp, enc.data(), enc.size());
                }
            } else {
                m_realtimeUdpSock.SendTo(peerIp, kPortRealtimeUdp, &pkt, sizeof(pkt));
            }
            return;
        }
        std::lock_guard<std::mutex> lock(m_ctrlSendMutex);
        if (!m_activeCtrlSock.IsValid()) return;
        m_activeCtrlSock.SendPacket(MsgType::KvmMouse, &ev, sizeof(ev));
        return;
    }

    uint32_t seq = ++m_mouseBtnSeq;
    if (m_realtimeUdpSock.IsValid() && !peerIp.empty()) {
        struct {
            PacketHeader hdr;
            KvmMouseEvent body;
        } pkt{};
        pkt.hdr = MakeHeader(MsgType::KvmMouse, sizeof(KvmMouseEvent), seq);
        pkt.body = ev;
        if (sessionCrypto && sessionCrypto->IsValid()) {
            std::vector<uint8_t> enc;
            if (sessionCrypto->EncryptUdpDatagram(
                    CryptoChannel::RealtimeUdp, /*isSender=*/false, &pkt, sizeof(pkt), enc)) {
                m_realtimeUdpSock.SendTo(peerIp, kPortRealtimeUdp, enc.data(), enc.size());
            }
        } else {
            m_realtimeUdpSock.SendTo(peerIp, kPortRealtimeUdp, &pkt, sizeof(pkt));
        }
    }
    std::lock_guard<std::mutex> lock(m_ctrlSendMutex);
    if (!m_activeCtrlSock.IsValid()) return;
    m_activeCtrlSock.SendPacket(MsgType::KvmMouse, &ev, sizeof(ev), seq);
}

void ReceiverEngine::SendKvmKey(const KvmKeyEvent& ev) {
    if (!m_kvmEnabled.load() || m_sessionStop) return;
    std::lock_guard<std::mutex> lock(m_ctrlSendMutex);
    if (!m_activeCtrlSock.IsValid()) return;
    m_activeCtrlSock.SendPacket(MsgType::KvmKey, &ev, sizeof(ev));
}

void ReceiverEngine::RequestKeyframe(uint32_t monitorIndex) {
    std::lock_guard<std::mutex> lock(m_ctrlSendMutex);
    if (!m_activeCtrlSock.IsValid()) return;
    RequestKeyframePayload req{ monitorIndex };
    m_activeCtrlSock.SendPacket(MsgType::RequestKeyframe, &req, sizeof(req));
}

void ReceiverEngine::RunStreamWorker(StreamReceiverWorker* w) {
    OleScope oleScope;

    std::shared_ptr<SessionCrypto> sessionCrypto;
    {
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        sessionCrypto = m_sessionCrypto;
    }
    const CryptoChannel streamCh = (w->monitorIndex == 0) ? CryptoChannel::Stream0Tcp : CryptoChannel::Stream1Tcp;
    const CryptoChannel videoUdpCh = (w->monitorIndex == 0) ? CryptoChannel::VideoUdp0 : CryptoChannel::VideoUdp1;
    const bool expectEncrypted = (sessionCrypto && sessionCrypto->IsValid());

    TcpSocket sock;
    for (int iter = 0; iter < 50 && !m_stop && !m_sessionStop && !w->stop && w->listenSock.IsValid(); ++iter) {
        std::string acceptedIp;
        TcpSocket candidate = w->listenSock.Accept(&acceptedIp, 100);
        if (candidate.IsValid()) {
            if (!w->expectedPeerIp.empty() && !acceptedIp.empty() && acceptedIp != w->expectedPeerIp) {
                Logger::Instance().Warn("RCV-STRM",
                    L"Rejected unexpected initial stream connection from " + Utf8ToWide(acceptedIp) +
                    L" on port " + std::to_wstring(w->port));
                candidate.Close();
                continue;
            }
            sock = std::move(candidate);
            break;
        }
    }
    w->listenSock.Close();
    if (!sock.IsValid()) {
        Logger::Instance().Warn("RCV-STRM", L"Timed out or canceled waiting for stream connection on port " + std::to_wstring(w->port));
        return;
    }
    // Asymmetric low-latency stream socket (small SNDBUF, tight 128KB RCVBUF to prevent multi-frame queue bloat)
    sock.TuneLowLatency(64 * 1024, 128 * 1024);
    sock.SetTimeouts(6000, 6000);
    if (expectEncrypted) {
        sock.SetCrypto(sessionCrypto, streamCh, false);
    }

    const uint32_t colorIdx = std::min<uint32_t>(w->targetMonitorIndex, kMaxMonitors - 1);
    uint64_t lastColorGen = m_colorGeneration[colorIdx].load(std::memory_order_acquire);
    uint64_t lastHotkeysGen = m_hotkeysGen.load(std::memory_order_acquire);

    D3D11Renderer renderer;
    renderer.SetColorConfig(GetMonitorColorConfig(colorIdx));
    if (!renderer.Create(w->monitorIndex, w->targetMonitorRect, w->expectedWidth, w->expectedHeight, w->startFullscreen)) {
        Logger::Instance().Error("RCV-RND", L"Failed to create D3D11Renderer for monitor " + std::to_wstring(w->monitorIndex));
        return;
    }

    {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        w->activeRenderer = &renderer;
    }

    bool lastGlobalKvm = m_kvmEnabled.load();
    renderer.SetKvmEnabled(lastGlobalKvm);
    renderer.SetKvmKeyboardMode(GetKvmKeyboardMode());
    renderer.SetHudVisible(m_streamHudEnabled.load());
    renderer.SetHudAutoHide(m_hudAutoHide.load());
    renderer.SetSmoothVSync(m_smoothVSync.load());
    renderer.SetEdgeKvmMode(GetEdgeKvmMode());
    renderer.SetHudAudioMuted(m_audioMuted.load());
    renderer.SetHudAudioVolumePct(m_audioVolumePct.load());
    renderer.SetHudEncrypted(expectEncrypted);
    renderer.SetHudProfileLabel(DesktopProfileCompactTag(GetActiveProfile(), lang::IsEnglish()));
    renderer.SetHotkeys(GetReceiverHotkeys());
    renderer.SetKvmMouseSpeedPct(m_kvmMouseSpeedPct.load());
    renderer.SetKvmScrollSpeedPct(m_kvmScrollSpeedPct.load());
    renderer.SetHudActionCallback([this](D3D11Renderer::HudAction action, uint32_t value) {
        if (action == D3D11Renderer::HudAction::CycleCodec) {
            CodecType cur = static_cast<CodecType>(m_activeCodec.load());
            CodecType next = CodecType::Auto;
            if (cur == CodecType::Auto) next = CodecType::HEVC;
            else if (cur == CodecType::HEVC) next = CodecType::HEVC10;
            else if (cur == CodecType::HEVC10) next = CodecType::H264;
            else if (cur == CodecType::H264) next = CodecType::DeltaLossless;
            else next = CodecType::Auto;
            m_activeCodec.store(static_cast<uint8_t>(next));
            SetActiveProfile(DesktopProfileId::Custom);
            SendHudStreamControl(next, 0xFFFFFFFFu, static_cast<uint8_t>(DesktopProfileId::Custom));
            NotifyHudSync();
        } else if (action == D3D11Renderer::HudAction::CycleFps) {
            constexpr uint32_t kCycle[] = { 0u, 30u, 60u, 90u, 120u };
            uint32_t cur = m_activeTargetFps.load();
            uint32_t next = 30u;
            for (size_t i = 0; i < _countof(kCycle); ++i) {
                if (kCycle[i] == cur) {
                    next = kCycle[(i + 1) % _countof(kCycle)];
                    break;
                }
            }
            m_activeTargetFps.store(next);
            SetActiveProfile(DesktopProfileId::Custom);
            SendHudStreamControl(static_cast<CodecType>(0xFF), next, static_cast<uint8_t>(DesktopProfileId::Custom));
            NotifyHudSync();
        } else if (action == D3D11Renderer::HudAction::ToggleSmooth) {
            SetSmoothVSync(!IsSmoothVSync());
            NotifyHudSync();
        } else if (action == D3D11Renderer::HudAction::ToggleAudioMute) {
            SetAudioMuted(!IsAudioMuted());
        } else if (action == D3D11Renderer::HudAction::CycleProfile) {
            DesktopProfileId cur = GetActiveProfile();
            DesktopProfileId next = DesktopProfileId::WorkText;
            if (cur == DesktopProfileId::WorkText) next = DesktopProfileId::VideoCinema;
            else if (cur == DesktopProfileId::VideoCinema) next = DesktopProfileId::BatteryMobile;
            else next = DesktopProfileId::WorkText;
            ApplyDesktopProfile(next);
        } else if (action == D3D11Renderer::HudAction::SetAudioVolume) {
            SetAudioVolumePct(value);
            if (value > 0 && IsAudioMuted()) {
                SetAudioMuted(false);
            } else {
                NotifyHudSync();
            }
        } else if (action == D3D11Renderer::HudAction::ToggleAutoHide) {
            SetHudAutoHide(!IsHudAutoHide());
            NotifyHudSync();
        }
    });
    renderer.SetKvmCallbacks(
        [this](const KvmMouseEvent& ev) { SendKvmMouse(ev); },
        [this](const KvmKeyEvent& ev) { SendKvmKey(ev); },
        [this, &lastGlobalKvm](bool enabled) {
            lastGlobalKvm = enabled;
            m_kvmEnabled = enabled;
        });
    renderer.SetFileDropCallback([this](const std::vector<std::wstring>& files) {
        SendFiles(files);
    });

    std::atomic<bool> recvStop{ false };
    std::atomic<bool> streamEnded{ false };
    std::mutex sockLifecycleMutex;

    // Dedicated recv + decode worker thread: never stalls on Present(), Win32 resizing, or RawInput
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    std::thread recvDecodeThread([&]() {
        ComScope decodeCom;
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        LARGE_INTEGER qpcFreqLi{};
        QueryPerformanceFrequency(&qpcFreqLi);
        const int64_t qpcFreq = std::max<int64_t>(1, qpcFreqLi.QuadPart);

        H264Decoder h264;
        uint32_t h264W = 0, h264H = 0;
        uint64_t h264DeviceGen = renderer.DeviceGeneration();
        bool h264InitFailed = false;
        bool decodedAnyH264 = false;
        uint32_t consecutiveH264Fails = 0;
        uint32_t needMoreInputStreak = 0;
        auto lastKeyframeReq = std::chrono::steady_clock::time_point{};
        DeltaDecoder delta;
        UdpVideoFecReceiver udpFecRecv;
        std::vector<uint8_t> cpuBgra;
        std::vector<uint8_t> udpDecompPayload;
        std::vector<uint8_t> udpPlainBuf;
        uint8_t udpBuf[2048]{};
        std::string udpPeerIp;
        uint16_t udpPeerPort = 0;
        uint64_t lastDecodedFrameIdx = 0;

        auto maybeRequestKeyframe = [&]() {
            auto now = std::chrono::steady_clock::now();
            if (lastKeyframeReq.time_since_epoch().count() == 0 ||
                now - lastKeyframeReq >= std::chrono::milliseconds(1000)) {
                RequestKeyframe(w->monitorIndex);
                lastKeyframeReq = now;
            }
        };

        auto windowStart = std::chrono::steady_clock::now();
        uint64_t windowFrames = 0;
        uint64_t windowBytes = 0;
        double windowDecodeMsSum = 0.0;
        uint64_t windowDecodeCount = 0;
        uint64_t totalFrames = 0;
        JitterEstimator frameJitter;
        uint64_t prevFecRecov = 0;
        uint64_t prevFecDrop = 0;

        while (!m_stop && !m_sessionStop && !w->stop && !recvStop) {
            bool streamInterrupted = false;
            while (!m_stop && !m_sessionStop && !w->stop && !recvStop && !streamInterrupted) {
                WSAPOLLFD fds[2]{};
                ULONG nfds = 0;
                if (sock.IsValid()) {
                    fds[nfds].fd = sock.Handle();
                    fds[nfds].events = POLLRDNORM;
                    ++nfds;
                }
                if (w->videoUdpSock.IsValid()) {
                    fds[nfds].fd = w->videoUdpSock.Handle();
                    fds[nfds].events = POLLRDNORM;
                    ++nfds;
                }
                if (nfds == 0) {
                    streamInterrupted = true;
                    break;
                }
                int pr = WSAPoll(fds, nfds, 16);
                if (pr < 0) {
                    streamInterrupted = true;
                    break;
                }
                if (pr == 0) {
                    if (w->videoUdpSock.IsValid() && udpFecRecv.PruneExpired(GetTickCount64(), 25)) {
                        maybeRequestKeyframe();
                    }
                    continue;
                }
                if (sock.IsValid() && (fds[0].revents & (POLLERR | POLLHUP)) && !(fds[0].revents & POLLRDNORM)) {
                    streamInterrupted = true;
                    break;
                }

            // Drain burst of queued packets so we always render the freshest cursor & video frame
            bool pendingDeltaCommit = false;
            bool deltaUnionFull = false;
            uint32_t deltaUx0 = 0, deltaUy0 = 0, deltaUx1 = 0, deltaUy1 = 0;
            uint32_t deltaLastW = 0, deltaLastH = 0;

            bool pendingGpuCommit = false;
            bool pendingGpuIsNv12 = false;
            bool pendingCpuH264Commit = false;
            uint32_t cpuH264W = 0, cpuH264H = 0;

            auto flushPendingBurstFrames = [&]() {
                if (pendingDeltaCommit && delta.Width() > 0 && delta.Height() > 0) {
                    if (deltaUnionFull || deltaUx1 <= deltaUx0 || deltaUy1 <= deltaUy0) {
                        renderer.QueueCpuFrame(delta.FrameData(), delta.StrideBytes(),
                                               delta.Width(), delta.Height());
                    } else {
                        renderer.QueueCpuFrame(delta.FrameData(), delta.StrideBytes(),
                                               delta.Width(), delta.Height(),
                                               deltaUx0, deltaUy0, deltaUx1 - deltaUx0, deltaUy1 - deltaUy0);
                    }
                    pendingDeltaCommit = false;
                    deltaUnionFull = false;
                }
                if (pendingGpuCommit) {
                    if (pendingGpuIsNv12) {
                        renderer.SwapNv12BuffersAndMarkUpdated();
                    } else {
                        {
                            std::lock_guard<std::mutex> gpuLock(renderer.GpuMutex());
                            if (renderer.Context()) {
                                renderer.Context()->Flush();
                            }
                        }
                        renderer.MarkGpuFrameUpdated(false);
                    }
                    pendingGpuCommit = false;
                } else if (pendingCpuH264Commit && !cpuBgra.empty()) {
                    renderer.QueueCpuFrame(cpuBgra.data(), cpuH264W * 4, cpuH264W, cpuH264H);
                    pendingCpuH264Commit = false;
                }
            };

            auto processVideoFrame = [&](const VideoFrameHeader& vh, const uint8_t* frameData, size_t wireBytes) {
                if (vh.frameIndex > 0 && lastDecodedFrameIdx > 0 && vh.frameIndex <= lastDecodedFrameIdx) {
                    return;
                }
                bool decodedOk = false;
                std::wstring codecLabel;
                bool isDxva = false;
                bool isDirectNv12 = false;
                bool needKeyframeNow = false;
                bool needKeyframeThrottled = false;

                LARGE_INTEGER decStartLi{}, decEndLi{};
                QueryPerformanceCounter(&decStartLi);

                const CodecType frameCodec = static_cast<CodecType>(vh.codec);
                const bool isHybridFrame = (vh.flags & kFrameFlagHybridMode) != 0;
                m_activeCodec.store(isHybridFrame ? static_cast<uint8_t>(CodecType::Auto) : vh.codec,
                                    std::memory_order_relaxed);
                if (frameCodec == CodecType::H264 || frameCodec == CodecType::HEVC || frameCodec == CodecType::HEVC10) {
                    if (pendingDeltaCommit) {
                        flushPendingBurstFrames();
                    }
                    const bool is10Bit = (frameCodec == CodecType::HEVC10) || ((vh.flags & kFrameFlag10Bit) != 0);
                    const wchar_t* cname = (frameCodec == CodecType::HEVC10) ? L"HEVC 10-Bit"
                                         : (frameCodec == CodecType::HEVC)   ? L"HEVC"
                                                                             : L"H.264";
                    uint32_t outW = vh.width, outH = vh.height;
                    bool pushCpuFrame = false;
                    bool pushGpuFrame = false;
                    bool decodedToNv12 = false;

                    {
                        std::unique_lock<std::mutex> gpuLock(renderer.GpuMutex());
                        uint64_t curGen = renderer.DeviceGeneration();
                        if (curGen != h264DeviceGen) {
                            h264.Shutdown();
                            h264DeviceGen = curGen;
                            h264W = 0;
                            h264H = 0;
                            h264InitFailed = false;
                            decodedAnyH264 = false;
                            consecutiveH264Fails = 0;
                            needMoreInputStreak = 0;
                            delta.Reset();
                        }

                        if (!renderer.Device() || !renderer.Context()) {
                            needKeyframeThrottled = true;
                        } else {
                            if (h264W != vh.width || h264H != vh.height ||
                                (h264.IsInitialized() && h264.ActiveCodec() != frameCodec)) {
                                Logger::Instance().Trace("RCV-VID", L"Decoder reinit monitor=" + std::to_wstring(w->monitorIndex) +
                                                                    L" codec=" + std::to_wstring(static_cast<int>(frameCodec)) +
                                                                    L" is10Bit=" + (is10Bit ? L"true" : L"false") +
                                                                    L" size=" + std::to_wstring(vh.width) + L"x" + std::to_wstring(vh.height));
                                h264.Shutdown();
                                h264W = vh.width;
                                h264H = vh.height;
                                h264InitFailed = false;
                                decodedAnyH264 = false;
                                consecutiveH264Fails = 0;
                                needMoreInputStreak = 0;
                            }

                            if (!h264.IsInitialized() && !h264InitFailed) {
                                uint32_t fpsHint = w->desiredTargetFps.load();
                                bool initOk = h264.Init(renderer.Device(), renderer.Context(),
                                                        vh.width, vh.height, true, fpsHint, frameCodec);
                                if (!initOk) {
                                    initOk = h264.Init(renderer.Device(), renderer.Context(),
                                                       vh.width, vh.height, false, fpsHint, frameCodec);
                                }
                                Logger::Instance().Trace("RCV-VID", L"h264.Init monitor=" + std::to_wstring(w->monitorIndex) +
                                                                    L" ok=" + (initOk ? L"true" : L"false") +
                                                                    L" nvdec=" + (h264.IsNvdecActive() ? L"true" : L"false") +
                                                                    L" hw=" + (h264.IsHardwareDxva() ? L"true" : L"false"));
                                if (!initOk) {
                                    h264InitFailed = true;
                                } else {
                                    renderer.EnsureFrameTexture(vh.width, vh.height, is10Bit);
                                }
                            }

                            if (h264.IsInitialized()) {
                                if (h264.IsHardwareDxva()) {
                                    if (renderer.EnsureFrameTexture(vh.width, vh.height, is10Bit)) {
                                        Microsoft::WRL::ComPtr<ID3D11Texture2D> backNv12 =
                                            renderer.HasNv12Pipeline() ? renderer.BackNv12Texture() : nullptr;
                                        if (backNv12) {
                                            // Double-buffered NV12: decode into back buffer WITHOUT holding GpuMutex,
                                            // so D3D11Renderer::Present() and 1000Hz WM_INPUT never block on video decode!
                                            gpuLock.unlock();
                                            decodedOk = h264.Decode(frameData, vh.dataSize, vh.timestampUs,
                                                                    nullptr, nullptr, &outW, &outH,
                                                                    backNv12.Get(), &decodedToNv12);
                                        } else {
                                            decodedOk = h264.Decode(frameData, vh.dataSize, vh.timestampUs,
                                                                    renderer.FrameTexture(), nullptr, &outW, &outH,
                                                                    nullptr, &decodedToNv12);
                                        }
                                        if (decodedOk) {
                                            pushGpuFrame = true;
                                        }
                                    }
                                    if (isHybridFrame) {
                                        codecLabel = (frameCodec == CodecType::HEVC) ? L"Auto (HEVC)" : L"Auto (H.264)";
                                    } else if (h264.IsNvdecActive()) {
                                        codecLabel = std::wstring(cname) + L" (NVDEC Direct)";
                                    } else {
                                        codecLabel = std::wstring(cname) + (decodedToNv12 ? L" (DXVA Direct)" : L" (DXVA)");
                                    }
                                    isDxva = true;
                                    isDirectNv12 = decodedToNv12;
                                } else {
                                    gpuLock.unlock();
                                    decodedOk = h264.Decode(frameData, vh.dataSize, vh.timestampUs,
                                                            nullptr, &cpuBgra, &outW, &outH);
                                    if (decodedOk && !cpuBgra.empty()) {
                                        pushCpuFrame = true;
                                    }
                                    codecLabel = isHybridFrame
                                        ? ((frameCodec == CodecType::HEVC) ? L"Auto (HEVC)" : L"Auto (H.264)")
                                        : (std::wstring(cname) + L" (CPU)");
                                }

                                if (decodedOk) {
                                    decodedAnyH264 = true;
                                    consecutiveH264Fails = 0;
                                    needMoreInputStreak = 0;
                                } else if (h264.WasLastCallNeedMoreInput() && ++needMoreInputStreak <= 25) {
                                    // Normal DPB warmup on initial frames; do not trigger DXVA->CPU fallback
                                } else {
                                    ++consecutiveH264Fails;
                                    if (!decodedAnyH264 && h264.IsHardwareDxva() && consecutiveH264Fails >= 4) {
                                        Logger::Instance().Warn("RCV-DEC",
                                            L"Hardware decode failed at runtime; falling back to CPU decoder.");
                                        if (!gpuLock.owns_lock()) gpuLock.lock();
                                        uint32_t fpsHint = w->desiredTargetFps.load();
                                        if (!h264.Init(renderer.Device(), renderer.Context(),
                                                       vh.width, vh.height, false, fpsHint, frameCodec)) {
                                            h264InitFailed = true;
                                        }
                                        consecutiveH264Fails = 0;
                                        needMoreInputStreak = 0;
                                        needKeyframeNow = true;
                                    } else if (consecutiveH264Fails >= 2) {
                                        needKeyframeThrottled = true;
                                    }
                                }
                            } else {
                                needKeyframeThrottled = true;
                            }
                        }
                    } // Unlock m_gpuMutex before queuing/waking/network I/O

                    if (pushGpuFrame) {
                        pendingGpuCommit = true;
                        pendingGpuIsNv12 = decodedToNv12;
                        pendingCpuH264Commit = false;
                    } else if (pushCpuFrame) {
                        pendingCpuH264Commit = true;
                        cpuH264W = outW;
                        cpuH264H = outH;
                        pendingGpuCommit = false;
                    }
                    if (needKeyframeNow) {
                        RequestKeyframe(w->monitorIndex);
                        lastKeyframeReq = std::chrono::steady_clock::now();
                    } else if (needKeyframeThrottled) {
                        maybeRequestKeyframe();
                    }
                } else if (frameCodec == CodecType::DeltaLossless) {
                    if (pendingGpuCommit || pendingCpuH264Commit) {
                        flushPendingBurstFrames();
                    }
                    if (delta.Decode(frameData, vh.dataSize, vh.width, vh.height)) {
                        const DeltaRect& bounds = delta.LastBoundingRect();
                        if (!pendingDeltaCommit || delta.Width() != deltaLastW || delta.Height() != deltaLastH) {
                            deltaLastW = delta.Width();
                            deltaLastH = delta.Height();
                            deltaUnionFull = (bounds.w == 0 || bounds.h == 0);
                            deltaUx0 = bounds.x;
                            deltaUy0 = bounds.y;
                            deltaUx1 = std::min(deltaLastW, bounds.x + bounds.w);
                            deltaUy1 = std::min(deltaLastH, bounds.y + bounds.h);
                        } else if (bounds.w == 0 || bounds.h == 0) {
                            deltaUnionFull = true;
                        } else if (!deltaUnionFull) {
                            deltaUx0 = std::min(deltaUx0, bounds.x);
                            deltaUy0 = std::min(deltaUy0, bounds.y);
                            deltaUx1 = std::max(deltaUx1, std::min(deltaLastW, bounds.x + bounds.w));
                            deltaUy1 = std::max(deltaUy1, std::min(deltaLastH, bounds.y + bounds.h));
                        }
                        pendingDeltaCommit = true;
                        decodedOk = true;
                        codecLabel = isHybridFrame
                            ? L"Auto (Lossless)"
                            : (delta.LastDecodeUsedFastMotion() ? L"Delta Fast-Motion" : L"Delta Lossless");
                    } else {
                        maybeRequestKeyframe();
                    }
                }

                QueryPerformanceCounter(&decEndLi);

                if (decodedOk) {
                    if (vh.frameIndex > 0) lastDecodedFrameIdx = vh.frameIndex;
                    const double arrivalMs = static_cast<double>(decStartLi.QuadPart) * 1000.0 / static_cast<double>(qpcFreq);
                    const uint32_t expectedFps = w->desiredTargetFps.load(std::memory_order_relaxed);
                    const double expectedMs = (expectedFps > 0) ? (1000.0 / static_cast<double>(expectedFps)) : 0.0;
                    frameJitter.Update(arrivalMs, expectedMs);

                    double decMs = static_cast<double>(decEndLi.QuadPart - decStartLi.QuadPart) * 1000.0 / static_cast<double>(qpcFreq);
                    windowDecodeMsSum += decMs;
                    ++windowDecodeCount;
                    ++totalFrames;
                    ++windowFrames;
                    windowBytes += wireBytes;

                    auto now = std::chrono::steady_clock::now();
                    double elapsed = std::chrono::duration<double>(now - windowStart).count();
                    if (elapsed >= 0.5) {
                        const UdpVideoStats fecStats = udpFecRecv.Stats();
                        const uint64_t recovDelta = (fecStats.packetsRecovered >= prevFecRecov)
                            ? (fecStats.packetsRecovered - prevFecRecov) : 0;
                        const uint64_t dropDelta = (fecStats.framesDropped >= prevFecDrop)
                            ? (fecStats.framesDropped - prevFecDrop) : 0;
                        prevFecRecov = fecStats.packetsRecovered;
                        prevFecDrop = fecStats.framesDropped;
                        const double jitterMs = frameJitter.JitterMs();
                        const uint8_t nq = static_cast<uint8_t>(ComputeNetworkQuality(jitterMs, recovDelta, dropDelta));
                        const double winMbps = (static_cast<double>(windowBytes) * 8.0) / (elapsed * 1000000.0);

                        {
                            std::lock_guard<std::mutex> sl(w->statsMutex);
                            w->stats.width = vh.width;
                            w->stats.height = vh.height;
                            w->stats.fps = static_cast<double>(windowFrames) / elapsed;
                            w->stats.mbps = winMbps;
                            w->stats.framesReceived = totalFrames;
                            w->stats.codecName = codecLabel;
                            w->stats.hardwareDxva = isDxva;
                            w->stats.directNv12Active = isDirectNv12;
                            w->stats.avgDecodeMs = windowDecodeCount > 0 ? (windowDecodeMsSum / static_cast<double>(windowDecodeCount)) : 0.0;
                            w->stats.fecPacketsRecovered = fecStats.packetsRecovered;
                            w->stats.fecFramesDropped = fecStats.framesDropped;
                            w->stats.networkJitterMs = jitterMs;
                            w->stats.networkQuality = nq;
                            renderer.SetHudStats(w->stats.fps, w->stats.mbps, w->stats.avgDecodeMs, w->stats.codecName);
                            renderer.SetHudNetworkQuality(nq);
                        }
                        SendNetworkFeedback(w->monitorIndex,
                                            nq,
                                            jitterMs,
                                            static_cast<uint32_t>(std::min<uint64_t>(0xFFFFFFFFULL, recovDelta)),
                                            static_cast<uint32_t>(std::min<uint64_t>(0xFFFFFFFFULL, dropDelta)),
                                            winMbps);
                        windowStart = now;
                        windowFrames = 0;
                        windowBytes = 0;
                        windowDecodeMsSum = 0.0;
                        windowDecodeCount = 0;
                    }
                }
            };

            if (w->videoUdpSock.IsValid()) {
                for (int u = 0; u < 64 && !recvStop && !m_stop && !m_sessionStop && !w->stop; ++u) {
                    int n = w->videoUdpSock.RecvFrom(udpBuf, sizeof(udpBuf), udpPeerIp, udpPeerPort, -1);
                    if (n <= 0) break;
                    const uint8_t* pktPtr = udpBuf;
                    size_t pktLen = static_cast<size_t>(n);
                    if (expectEncrypted) {
                        if (!sessionCrypto->DecryptUdpDatagram(
                                videoUdpCh, /*expectFromSender=*/true, udpBuf, pktLen, udpPlainBuf)) {
                            continue;
                        }
                        pktPtr = udpPlainBuf.data();
                        pktLen = udpPlainBuf.size();
                    }
                    VideoFrameHeader uvh{};
                    bool uNeedKey = false;
                    if (udpFecRecv.OnPacket(pktPtr, pktLen, GetTickCount64(), uvh, udpDecompPayload, uNeedKey)) {
                        if (uvh.dataSize > 0 && udpDecompPayload.size() == uvh.dataSize) {
                            processVideoFrame(uvh, udpDecompPayload.data(), uvh.dataSize + sizeof(VideoFrameHeader));
                        }
                    }
                    if (uNeedKey) {
                        maybeRequestKeyframe();
                    }
                }
                if (udpFecRecv.PruneExpired(GetTickCount64(), 25)) {
                    maybeRequestKeyframe();
                }
            }

                int wr = sock.WaitReadable(0);
                if (wr < 0) {
                    streamInterrupted = true;
                }
                for (int drained = 0; drained < 8 && wr > 0 && !recvStop && !m_stop && !m_sessionStop && !w->stop && !streamInterrupted; ++drained) {
                    PacketHeader hdr{};
                    std::vector<uint8_t> payload;
                    if (!sock.RecvPacket(hdr, payload)) {
                        streamInterrupted = true;
                        break;
                    }

                    if (hdr.type == static_cast<uint16_t>(MsgType::StreamEnd)) {
                        streamInterrupted = true;
                        break;
                    } else if (hdr.type == static_cast<uint16_t>(MsgType::CursorUpdate) &&
                               payload.size() >= sizeof(CursorUpdateHeader)) {
                        CursorUpdateHeader ch{};
                        std::memcpy(&ch, payload.data(), sizeof(ch));
                        const uint8_t* shapePtr = (ch.dataSize > 0 && payload.size() >= sizeof(ch) + ch.dataSize)
                                                      ? (payload.data() + sizeof(ch))
                                                      : nullptr;
                        renderer.QueueCursorUpdate(ch.visible != 0, ch.x, ch.y, ch.shapeChanged != 0, ch.shapeType,
                                                   ch.shapeWidth, ch.shapeHeight, ch.shapePitch, ch.hotX, ch.hotY,
                                                   shapePtr, ch.dataSize);
                    } else if (hdr.type == static_cast<uint16_t>(MsgType::VideoFrame) &&
                               payload.size() >= sizeof(VideoFrameHeader)) {
                        VideoFrameHeader vh{};
                        std::memcpy(&vh, payload.data(), sizeof(vh));
                        if (payload.size() >= sizeof(vh) + vh.dataSize) {
                            processVideoFrame(vh, payload.data() + sizeof(vh), payload.size() + sizeof(PacketHeader));
                        }
                    }

                    wr = sock.WaitReadable(0);
                    if (wr < 0) {
                        streamInterrupted = true;
                        break;
                    }
                }
                flushPendingBurstFrames();
            }

            if (!streamInterrupted || m_stop || m_sessionStop || w->stop || recvStop) {
                break;
            }

            Logger::Instance().Warn("RCV-STRM",
                L"Stream connection interrupted on port " + std::to_wstring(w->port) +
                L" (wsa=" + std::to_wstring(WSAGetLastError()) +
                L"); keeping stream window open and waiting for reconnect...");

            {
                std::lock_guard<std::mutex> sl(sockLifecycleMutex);
                sock.Close();
            }

            {
                std::lock_guard<std::mutex> gpuLock(renderer.GpuMutex());
                h264.Shutdown();
            }
            h264W = 0;
            h264H = 0;
            h264InitFailed = false;
            decodedAnyH264 = false;
            consecutiveH264Fails = 0;
            needMoreInputStreak = 0;
            delta.Reset();
            udpFecRecv.Reset();
            lastDecodedFrameIdx = 0;
            lastKeyframeReq = std::chrono::steady_clock::time_point{};

            if (w->videoUdpSock.IsValid()) {
                for (int u = 0; u < 256 && w->videoUdpSock.WaitReadable(0) > 0; ++u) {
                    if (w->videoUdpSock.RecvFrom(udpBuf, sizeof(udpBuf), udpPeerIp, udpPeerPort, 0) <= 0) break;
                }
            }

            while (!m_stop && !m_sessionStop && !w->stop && !recvStop && !sock.IsValid()) {
                {
                    std::lock_guard<std::mutex> sl(sockLifecycleMutex);
                    if (m_stop || m_sessionStop || w->stop || recvStop) {
                        break;
                    }
                    if (!w->listenSock.IsValid()) {
                        if (!w->listenSock.Listen(w->port, 2)) {
                            // Retry after short sleep outside lock
                        }
                    }
                }
                if (!w->listenSock.IsValid()) {
                    Sleep(100);
                    continue;
                }

                std::string acceptedIp;
                TcpSocket candidate = w->listenSock.Accept(&acceptedIp, 100);
                if (!candidate.IsValid()) {
                    continue;
                }
                if (!w->expectedPeerIp.empty() && !acceptedIp.empty() && acceptedIp != w->expectedPeerIp) {
                    Logger::Instance().Warn("RCV-STRM",
                        L"Rejected unexpected stream reconnect from " + Utf8ToWide(acceptedIp) +
                        L" on port " + std::to_wstring(w->port));
                    candidate.Close();
                    continue;
                }

                std::lock_guard<std::mutex> sl(sockLifecycleMutex);
                if (m_stop || m_sessionStop || w->stop || recvStop) {
                    candidate.Close();
                    break;
                }
                sock = std::move(candidate);
                w->listenSock.Close();
                sock.TuneLowLatency(64 * 1024, 128 * 1024);
                sock.SetTimeouts(6000, 6000);
                if (expectEncrypted) {
                    sock.SetCrypto(sessionCrypto, streamCh, false);
                }
            }

            if (sock.IsValid() && !m_stop && !m_sessionStop && !w->stop && !recvStop) {
                if (w->videoUdpSock.IsValid()) {
                    for (int u = 0; u < 256 && w->videoUdpSock.WaitReadable(0) > 0; ++u) {
                        if (w->videoUdpSock.RecvFrom(udpBuf, sizeof(udpBuf), udpPeerIp, udpPeerPort, 0) <= 0) break;
                    }
                }
                udpFecRecv.Reset();
                lastDecodedFrameIdx = 0;
                RequestKeyframe(w->monitorIndex);
                lastKeyframeReq = std::chrono::steady_clock::now();
                Logger::Instance().Info("RCV-STRM",
                    L"Stream reconnected on port " + std::to_wstring(w->port) + L".");
            }
        }

        streamEnded.store(true);
        {
            std::lock_guard<std::mutex> gpuLock(renderer.GpuMutex());
            h264.Shutdown();
        }
        renderer.SignalWake();
    });

    uint64_t lastToastPollMs = 0;
    uint64_t toastDismissAtMs = 0;
    uint32_t lastToastBatchId = 0;
    bool wasTransferringToast = false;

    // Dedicated UI/Render loop on window-owning thread
    while (!m_stop && !m_sessionStop && !w->stop && !streamEnded) {
        if (w->showRequested.exchange(false, std::memory_order_acquire)) {
            renderer.ShowFromHidden();
        }
        w->hiddenByUser.store(renderer.IsHiddenByUser(), std::memory_order_release);

        bool curGlobalKvm = m_kvmEnabled.load();
        if (curGlobalKvm != lastGlobalKvm) {
            lastGlobalKvm = curGlobalKvm;
            renderer.SetKvmEnabled(curGlobalKvm);
        }
        uint64_t curColorGen = m_colorGeneration[colorIdx].load(std::memory_order_acquire);
        if (curColorGen != lastColorGen) {
            lastColorGen = curColorGen;
            renderer.SetColorConfig(GetMonitorColorConfig(colorIdx));
        }
        uint64_t curHotkeysGen = m_hotkeysGen.load(std::memory_order_acquire);
        if (curHotkeysGen != lastHotkeysGen) {
            lastHotkeysGen = curHotkeysGen;
            renderer.SetHotkeys(GetReceiverHotkeys());
        }

        const uint64_t nowMs = GetTickCount64();
        if (nowMs - lastToastPollMs >= 80) {
            lastToastPollMs = nowMs;
            const FileTransferStats fs = m_fileTransfer.GetStats();
            if (fs.transferring) {
                wasTransferringToast = true;
                toastDismissAtMs = 0;
                int pct = 0;
                if (fs.batchTotalBytes > 0) {
                    pct = static_cast<int>(std::min<uint64_t>(100, (fs.batchCompletedBytes * 100ULL) / fs.batchTotalBytes));
                } else if (fs.currentFileTotal > 0) {
                    pct = static_cast<int>(std::min<uint64_t>(100, (fs.currentFileBytes * 100ULL) / fs.currentFileTotal));
                }
                renderer.SetTransferToast(true, fs.currentFileName, pct, fs.currentSpeedMBps);
            } else if (fs.batchCompleted && fs.batchId != 0 && fs.batchId != lastToastBatchId) {
                lastToastBatchId = fs.batchId;
                wasTransferringToast = false;
                toastDismissAtMs = nowMs + 3500;
                renderer.SetTransferToast(
                    true,
                    fs.currentFileName.empty() ? fs.lastEvent : fs.currentFileName,
                    100,
                    fs.currentSpeedMBps);
            } else if (wasTransferringToast) {
                wasTransferringToast = false;
                toastDismissAtMs = 0;
                renderer.SetTransferToast(false, L"", 0, 0.0);
            } else if (toastDismissAtMs != 0 && nowMs >= toastDismissAtMs) {
                toastDismissAtMs = 0;
                renderer.SetTransferToast(false, L"", 0, 0.0);
            }
        }

        renderer.PumpMessages();

        bool doPresent = renderer.ConsumePendingWork() || renderer.NeedsRepaint();
        renderer.ClearRepaint();
        if (doPresent) {
            renderer.Present();
        }

        if (renderer.ConsumeDeviceLost()) {
            if (!renderer.RecreateDeviceAndResources()) {
                Logger::Instance().Error("RCV-D3D", L"Failed recreating D3D11 device after device lost.");
                break;
            }
            RequestKeyframe(w->monitorIndex);
        }

        if (!renderer.NeedsRepaint() && !w->showRequested.load() &&
            !streamEnded.load() && !m_stop && !m_sessionStop && !w->stop) {
            HANDLE wake = renderer.WakeHandle();
            if (wake) {
                MsgWaitForMultipleObjectsEx(1, &wake, 16, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            } else {
                MsgWaitForMultipleObjectsEx(0, nullptr, 16, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            }
        }
    }

    recvStop.store(true);
    {
        std::lock_guard<std::mutex> sl(sockLifecycleMutex);
        sock.Close();
        w->listenSock.Close();
        w->videoUdpSock.Close();
    }
    if (recvDecodeThread.joinable()) {
        recvDecodeThread.join();
    }

    {
        std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
        w->activeRenderer = nullptr;
    }
    w->hiddenByUser.store(false);
    renderer.Destroy();
}

void ReceiverEngine::StopStreamWorkers() {
    std::vector<std::unique_ptr<StreamReceiverWorker>> toJoin;
    {
        std::lock_guard<std::mutex> wl(m_workersMutex);
        for (auto& w : m_workers) {
            w->stop = true;
            w->listenSock.Close();
            w->videoUdpSock.Close();
            std::lock_guard<std::mutex> rl(w->rendererPtrMutex);
            if (w->activeRenderer) {
                w->activeRenderer->SignalWake();
            }
        }
        toJoin.swap(m_workers);
    }
    for (auto& w : toJoin) {
        if (w->thread.joinable()) w->thread.join();
    }
}

void ReceiverEngine::DisconnectSession() {
    Logger::Instance().Trace("RCV-DSC", L"DisconnectSession begin");
    Logger::Instance().SetThreadBreadcrumb("RcvDisconnect", L"Stopping active session");
    m_sessionStop = true;
    std::lock_guard<std::mutex> dl(m_disconnectMutex);
    m_audioReceiver.Stop();
    m_audioReceiver.SetCrypto(nullptr);
    m_clipboard.Stop();
    m_fileListenSock.Close();
    if (m_fileAcceptThread.joinable()) m_fileAcceptThread.join();
    m_fileTransfer.Stop();
    m_fileTransfer.SetMaxSendBytesPerSec(0);
    {
        std::lock_guard<std::mutex> lock(m_ctrlSendMutex);
        if (m_activeCtrlSock.IsValid()) {
            m_activeCtrlSock.SendPacket(MsgType::StopSession, nullptr, 0);
            m_activeCtrlSock.Close();
        }
    }
    Logger::Instance().SetThreadBreadcrumb("RcvDisconnect", L"StopStreamWorkers");
    StopStreamWorkers();
    {
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        m_sessionCrypto.reset();
    }
    m_fecLevel.store(static_cast<uint8_t>(FecRedundancyLevel::Normal), std::memory_order_relaxed);
    m_fileQosLimitBps.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> pl(m_peerIpMutex);
        m_activePeerIp.clear();
    }

    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_status.sessionActive = false;
    m_status.hasHiddenStreams = false;
    m_status.encrypted = false;
    m_status.encryptionLabel.clear();
    m_status.senderName.clear();
    m_status.senderIp.clear();
    m_status.senderVersion = AppVersionTuple{};
    m_status.streams.clear();
    if (m_running) {
        m_status.stateText = L"Bereit - Warte auf Verbindung vom Laptop (Port " +
                             std::to_wstring(kPortControl) + L")";
    }
    Logger::Instance().ClearThreadBreadcrumb("RcvDisconnect");
    Logger::Instance().Trace("RCV-DSC", L"DisconnectSession done");
}

ReceiverStatus ReceiverEngine::GetStatus() const {
    ReceiverStatus st;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        st = m_status;
    }
    st.fecLevel = m_fecLevel.load(std::memory_order_relaxed);
    st.fileQosLimitBps = m_fileQosLimitBps.load(std::memory_order_relaxed);
    st.fileStats = m_fileTransfer.GetStats();
    st.streams.clear();
    st.hasHiddenStreams = false;
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        ReceiverStreamStats rs;
        {
            std::lock_guard<std::mutex> sl(w->statsMutex);
            rs = w->stats;
        }
        rs.hiddenByUser = w->hiddenByUser.load(std::memory_order_acquire);
        if (rs.hiddenByUser) {
            st.hasHiddenStreams = true;
        }
        st.streams.push_back(std::move(rs));
    }
    return st;
}

} // namespace s2p
