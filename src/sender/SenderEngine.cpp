#include "SenderEngine.h"
#include "GpuDeltaAnalyzer.h"
#include "VirtualDisplayCtl.h"
#include "../common/BitratePresets.h"
#include "../common/DisplayTopology.h"
#include "../common/KvmInput.h"
#include "../common/Logger.h"
#include "../common/UdpVideoFec.h"

#include <objbase.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <optional>
#include <set>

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

uint64_t NowUs() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}

uint32_t ComputeStreamBitrateMbps(uint32_t totalBitrateMbps, uint32_t streamIdx, uint32_t streamCount) {
    if (streamCount <= 1) return totalBitrateMbps;
    uint32_t alloc = (streamIdx == 0)
        ? (totalBitrateMbps * 60u) / 100u
        : (totalBitrateMbps * 40u) / (100u * (streamCount - 1u));
    return std::max<uint32_t>(10u, alloc);
}

AutoBitratePlan ResolveStreamBitratePlan(uint32_t rawBitrateMbps,
                                         uint32_t width,
                                         uint32_t height,
                                         uint32_t effFps,
                                         bool isHevc,
                                         uint32_t streamIdx,
                                         uint32_t streamCount) {
    if (rawBitrateMbps == kBitrateAutoMbps) {
        return ComputeAutoBitratePlan(width, height, effFps, isHevc, streamIdx, streamCount);
    }
    uint32_t fixedBr = ComputeStreamBitrateMbps(rawBitrateMbps, streamIdx, streamCount);
    AutoBitratePlan plan{};
    plan.minMbps = std::max<uint32_t>(16u, fixedBr / 2u);
    plan.startMbps = fixedBr;
    plan.maxMbps = fixedBr;
    return plan;
}

uint32_t ResolveWorkerEffectiveFps(uint32_t fpsSetting, uint32_t monitorHz, uint32_t streamCount) {
    uint32_t eff = ResolveEffectiveFps(fpsSetting, monitorHz);
    if (fpsSetting == 0 && streamCount > 1) {
        eff = std::min<uint32_t>(eff, 60u);
    }
    return eff;
}

void CopyWideSafe(wchar_t* dst, size_t dstChars, const std::wstring& src) {
    if (!dst || dstChars == 0) return;
    wcsncpy_s(dst, dstChars, src.c_str(), _TRUNCATE);
}

void SleepInterruptible(DWORD totalMs, const std::atomic<bool>& stop) {
    DWORD elapsed = 0;
    while (elapsed < totalMs && !stop.load()) {
        DWORD chunk = std::min<DWORD>(25, totalMs - elapsed);
        Sleep(chunk);
        elapsed += chunk;
    }
}

bool WaitForControlPacketRaw(TcpSocket& sock,
                             PacketHeader& hdr,
                             std::vector<uint8_t>& payload,
                             uint16_t& outRemoteVersion,
                             bool& outVersionMismatch,
                             bool& outClosedCleanly,
                             int maxWaitMs,
                             const std::atomic<bool>& stop) {
    outRemoteVersion = 0;
    outVersionMismatch = false;
    outClosedCleanly = false;
    int waited = 0;
    while (waited < maxWaitMs && !stop.load() && sock.IsValid()) {
        int step = std::min(100, maxWaitMs - waited);
        int wr = sock.WaitReadable(step);
        if (wr < 0) {
            return false;
        }
        if (wr > 0) {
            WSASetLastError(0);
            bool ok = sock.RecvPacketRaw(hdr, payload, outRemoteVersion, outVersionMismatch);
            if (!ok && !outVersionMismatch) {
                int err = WSAGetLastError();
                if (err == 0 || err == WSAECONNRESET) {
                    outClosedCleanly = true;
                }
            }
            return ok;
        }
        waited += step;
    }
    return false;
}

} // namespace

SenderEngine::~SenderEngine() {
    StopRemoteConnectListener();
    Disconnect();
}

void SenderEngine::SetConfigIniPath(const std::wstring& iniPath) {
    std::lock_guard<std::mutex> lock(m_cfgIoMutex);
    m_configIniPath = iniPath;
}

void SenderEngine::SetPinPromptCallback(PinPromptCallback cb) {
    std::lock_guard<std::mutex> lock(m_cfgIoMutex);
    m_pinPromptCb = std::move(cb);
}

void SenderEngine::SetRemoteConnectCallback(RemoteConnectCallback cb) {
    std::lock_guard<std::mutex> lock(m_cfgIoMutex);
    m_remoteConnectCb = std::move(cb);
}

void SenderEngine::SetHudStreamControlCallback(HudStreamControlCallback cb) {
    std::lock_guard<std::mutex> lock(m_cfgIoMutex);
    m_hudControlCb = std::move(cb);
}

void SenderEngine::SetAllowRemoteConnect(bool enabled) {
    m_allowRemoteConnect.store(enabled, std::memory_order_release);
}

std::vector<TrustedDeviceEntry> SenderEngine::GetTrustedPcs() const {
    std::wstring ini;
    {
        std::lock_guard<std::mutex> lock(m_cfgIoMutex);
        ini = m_configIniPath;
    }
    return LoadTrustedDevices(ini);
}

bool SenderEngine::RemoveTrustedPcByKey(const std::wstring& key) {
    std::wstring ini;
    {
        std::lock_guard<std::mutex> lock(m_cfgIoMutex);
        ini = m_configIniPath;
    }
    return RemoveTrustedDevice(ini, key);
}

bool SenderEngine::ClearAllTrustedPcs() {
    std::wstring ini;
    {
        std::lock_guard<std::mutex> lock(m_cfgIoMutex);
        ini = m_configIniPath;
    }
    return ClearTrustedDevices(ini);
}

bool SenderEngine::SendWakeOnLanToTrustedPc(const TrustedDeviceEntry& pc) const {
    uint8_t mac[6]{};
    if (!ParseMacAddress(pc.macStr, mac)) {
        return false;
    }
    return SendWakeOnLan(mac, WideToUtf8(pc.lastIp));
}

bool SenderEngine::StartRemoteConnectListener() {
    std::lock_guard<std::mutex> lk(m_remoteListenerMutex);
    if (m_remoteConnectThread.joinable()) {
        return true;
    }
    m_remoteListenerStop = false;
    if (!m_remoteConnectSock.Bind(kPortRemoteConnect, true)) {
        Logger::Instance().Warn("SND-REM",
            L"Could not bind UDP remote-connect port " + std::to_wstring(kPortRemoteConnect));
        return false;
    }
    m_remoteConnectThread = std::thread(&SenderEngine::RemoteConnectListenerLoop, this);
    Logger::Instance().Info("SND-REM",
        L"Remote-connect listener active on UDP " + std::to_wstring(kPortRemoteConnect));
    return true;
}

void SenderEngine::StopRemoteConnectListener() {
    std::lock_guard<std::mutex> lk(m_remoteListenerMutex);
    m_remoteListenerStop = true;
    m_remoteConnectSock.Close();
    if (m_remoteConnectThread.joinable()) {
        m_remoteConnectThread.join();
    }
}

void SenderEngine::RemoteConnectListenerLoop() {
    uint8_t buf[1024]{};
    ULONGLONG lastTriggerMs = 0;

    while (!m_remoteListenerStop.load(std::memory_order_relaxed) && m_remoteConnectSock.IsValid()) {
        std::string srcIp;
        uint16_t srcPort = 0;
        int n = m_remoteConnectSock.RecvFrom(buf, sizeof(buf), srcIp, srcPort, 250);
        if (n <= 0) continue;
        if (static_cast<size_t>(n) < sizeof(PacketHeader) + sizeof(RemoteConnectReqPayload)) continue;

        PacketHeader hdr{};
        std::memcpy(&hdr, buf, sizeof(hdr));
        if (hdr.magic != kProtocolMagic || hdr.version != kProtocolVersion ||
            hdr.type != static_cast<uint16_t>(MsgType::RemoteConnectReq)) {
            continue;
        }

        RemoteConnectReqPayload req{};
        std::memcpy(&req, buf + sizeof(PacketHeader), sizeof(req));
        req.pcName[_countof(req.pcName) - 1] = L'\0';

        std::wstring iniPath;
        RemoteConnectCallback cb;
        {
            std::lock_guard<std::mutex> lk(m_cfgIoMutex);
            iniPath = m_configIniPath;
            cb = m_remoteConnectCb;
        }

        uint8_t localMac[6]{};
        if (!GetMacForTargetIp(srcIp, localMac)) {
            GetLocalPrimaryMac(localMac);
        }
        uint8_t localDevId[16]{};
        LoadOrCreateLocalDeviceId(iniPath, localDevId);

        // If the PC targeted a specific laptop, ignore requests meant for another laptop
        const bool hasTargetId = !IsAllZero(req.targetLaptopDeviceId, 16);
        const bool hasTargetMac = !IsAllZero(req.targetLaptopMac, 6);
        if (hasTargetId || hasTargetMac) {
            bool idMatch = hasTargetId && !IsAllZero(localDevId, 16) &&
                           std::memcmp(req.targetLaptopDeviceId, localDevId, 16) == 0;
            bool macMatch = hasTargetMac && !IsAllZero(localMac, 6) &&
                            std::memcmp(req.targetLaptopMac, localMac, 6) == 0;
            if (!idMatch && !macMatch) {
                continue;
            }
        }

        // Check if requesting PC is in this laptop's trusted PCs list (ARP MAC, reported MAC, or DeviceId)
        uint8_t arpMac[6]{};
        ResolvePeerMacFromIp(srcIp, arpMac);
        bool pcTrusted = false;
        if (!IsAllZero(arpMac, 6)) {
            pcTrusted = IsDeviceTrusted(iniPath, arpMac, req.pcDeviceId);
        }
        if (!pcTrusted && !IsAllZero(req.pcMac, 6)) {
            pcTrusted = IsDeviceTrusted(iniPath, req.pcMac, req.pcDeviceId);
        }
        if (!pcTrusted && !IsAllZero(req.pcDeviceId, 16)) {
            pcTrusted = IsDeviceTrusted(iniPath, nullptr, req.pcDeviceId);
        }

        const bool allowRemote = m_allowRemoteConnect.load(std::memory_order_acquire);
        const bool isConn = m_connected.load(std::memory_order_acquire);
        const bool isBusy = m_connecting.load(std::memory_order_acquire);
        const bool isProbe = (req.flags & kRemoteConnectFlagProbe) != 0;

        RemoteConnectStatus respStatus = kRemoteConnectAccepted;
        if (!allowRemote) {
            respStatus = kRemoteConnectDisabled;
        } else if (!pcTrusted) {
            respStatus = kRemoteConnectNotTrusted;
        } else if (isConn) {
            respStatus = kRemoteConnectAlreadyConnected;
        } else if (isBusy) {
            respStatus = kRemoteConnectBusy;
        }

        struct {
            PacketHeader hdr;
            RemoteConnectRespPayload body;
        } reply{};
        reply.hdr = MakeHeader(MsgType::RemoteConnectResp, sizeof(RemoteConnectRespPayload));
        reply.body.nonce = req.nonce;
        reply.body.status = static_cast<uint8_t>(respStatus);
        reply.body.allowRemoteConnect = allowRemote ? 1 : 0;
        reply.body.isConnected = isConn ? 1 : 0;
        reply.body.isTrusted = pcTrusted ? 1 : 0;
        CopyWideSafe(reply.body.laptopName, _countof(reply.body.laptopName), GetHostComputerName());
        std::memcpy(reply.body.laptopMac, localMac, 6);
        std::memcpy(reply.body.laptopDeviceId, localDevId, 16);
        reply.body.laptopVersion = CurrentAppVersionTuple();

        m_remoteConnectSock.SendTo(srcIp, srcPort, &reply, sizeof(reply));

        if (!isProbe && respStatus == kRemoteConnectAccepted) {
            const ULONGLONG nowMs = GetTickCount64();
            if (nowMs - lastTriggerMs >= 2000) {
                lastTriggerMs = nowMs;
                std::wstring pcNameW = req.pcName[0] ? std::wstring(req.pcName) : Utf8ToWide(srcIp);
                Logger::Instance().Info("SND-REM",
                    L"Accepted remote-connect trigger from trusted PC " + pcNameW + L" (" + Utf8ToWide(srcIp) + L")");
                if (cb) {
                    cb(srcIp, pcNameW);
                }
            }
        }
    }
}

std::vector<RECT> SenderEngine::GetActiveVirtualOutputRects() const {
    std::lock_guard<std::mutex> lock(m_virtualRectsMutex);
    return m_virtualOutputRects;
}

std::vector<DiscoveredPeer> SenderEngine::DiscoverPeers(uint32_t timeoutMs) {
    std::vector<DiscoveredPeer> peers;
    UdpSocket udp;
    if (!udp.CreateForBroadcast()) {
        return peers;
    }

    const uint32_t nonceV2 = static_cast<uint32_t>(GetTickCount64() & 0xFFFFFFFFu);
    const uint32_t nonceV1 = nonceV2 ^ 0xA5A55A5Au;
    const std::wstring hostName = GetHostComputerName();

    struct {
        PacketHeader hdr;
        DiscoverReqPayload body;
    } pktV2{};
    pktV2.hdr = MakeHeader(MsgType::DiscoverReq, sizeof(DiscoverReqPayload));
    pktV2.body.senderNonce = nonceV2;
    CopyWideSafe(pktV2.body.senderName, _countof(pktV2.body.senderName), hostName);

    struct {
        PacketHeader hdr;
        DiscoverReqPayload body;
    } pktV1{};
    pktV1.hdr = MakeHeader(MsgType::DiscoverReq, sizeof(DiscoverReqPayload));
    pktV1.hdr.version = 1;
    pktV1.body.senderNonce = nonceV1;
    CopyWideSafe(pktV1.body.senderName, _countof(pktV1.body.senderName), hostName);

    udp.Broadcast(kPortDiscovery, &pktV2, sizeof(pktV2));
    udp.Broadcast(kPortDiscovery, &pktV1, sizeof(pktV1));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::map<std::string, DiscoveredPeer> byIp;
    std::vector<std::string> order;
    auto upsertPeer = [&](const std::string& ip, DiscoveredPeer&& candidate, bool overwriteExisting) {
        auto it = byIp.find(ip);
        if (it == byIp.end()) {
            order.push_back(ip);
            byIp.emplace(ip, std::move(candidate));
        } else if (overwriteExisting || (it->second.versionMismatch && !candidate.versionMismatch)) {
            it->second = std::move(candidate);
        }
    };

    uint8_t buf[4096]{};
    const size_t minLegacyRespBytes = sizeof(PacketHeader) + sizeof(DiscoverRespPayload) - sizeof(AppVersionTuple);

    while (std::chrono::steady_clock::now() < deadline) {
        auto remMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count());
        if (remMs <= 0) break;

        std::string senderIp;
        uint16_t senderPort = 0;
        int n = udp.RecvFrom(buf, sizeof(buf), senderIp, senderPort, std::min(remMs, 150));
        if (n <= 0 || static_cast<size_t>(n) < sizeof(PacketHeader)) continue;

        PacketHeader hdr{};
        std::memcpy(&hdr, buf, sizeof(hdr));
        if (hdr.magic != kProtocolMagic || hdr.payloadSize > kMaxFrameBytes) continue;

        if (hdr.type == static_cast<uint16_t>(MsgType::VersionMismatch) &&
            static_cast<size_t>(n) >= sizeof(PacketHeader) + sizeof(VersionMismatchPayload)) {
            VersionMismatchPayload vm{};
            std::memcpy(&vm, buf + sizeof(PacketHeader), sizeof(vm));
            vm.message[_countof(vm.message) - 1] = L'\0';
            if (byIp.find(senderIp) == byIp.end()) {
                DiscoveredPeer peer;
                peer.ip = senderIp;
                peer.pcName = vm.message[0] ? std::wstring(vm.message) : (L"PC (" + Utf8ToWide(senderIp) + L")");
                peer.versionMismatch = true;
                peer.remoteProtocolVersion = vm.protocolVersion ? vm.protocolVersion : hdr.version;
                peer.receiverVersion = vm.appVersion;
                upsertPeer(senderIp, std::move(peer), false);
            }
            continue;
        }

        if (hdr.type != static_cast<uint16_t>(MsgType::DiscoverResp) ||
            static_cast<size_t>(n) < minLegacyRespBytes) {
            continue;
        }

        DiscoverRespPayload resp{};
        size_t copyBytes = std::min<size_t>(static_cast<size_t>(n) - sizeof(PacketHeader), sizeof(DiscoverRespPayload));
        std::memcpy(&resp, buf + sizeof(PacketHeader), copyBytes);
        resp.pcName[_countof(resp.pcName) - 1] = L'\0';

        if (hdr.version == kProtocolVersion) {
            if (resp.senderNonce != nonceV2) continue;

            DiscoveredPeer peer;
            peer.ip = senderIp;
            peer.pcName = resp.pcName;
            peer.controlPort = resp.controlPort ? resp.controlPort : kPortControl;
            peer.streamBasePort = resp.streamBasePort ? resp.streamBasePort : kPortStreamBase;
            peer.receiverVersion = resp.receiverVersion;
            peer.remoteProtocolVersion = kProtocolVersion;
            peer.versionMismatch = false;

            uint32_t cnt = std::min<uint32_t>(resp.monitorCount, static_cast<uint32_t>(kMaxMonitors));
            for (uint32_t i = 0; i < cnt; ++i) {
                resp.monitors[i].friendlyName[_countof(resp.monitors[i].friendlyName) - 1] = L'\0';
                peer.monitors.push_back(resp.monitors[i]);
            }
            upsertPeer(senderIp, std::move(peer), true);
        } else {
            if (resp.senderNonce != nonceV1 && resp.senderNonce != nonceV2) continue;

            DiscoveredPeer peer;
            peer.ip = senderIp;
            peer.pcName = resp.pcName[0] ? std::wstring(resp.pcName) : Utf8ToWide(senderIp);
            peer.controlPort = resp.controlPort ? resp.controlPort : kPortControl;
            peer.streamBasePort = resp.streamBasePort ? resp.streamBasePort : kPortStreamBase;
            peer.receiverVersion = resp.receiverVersion;
            peer.remoteProtocolVersion = hdr.version;
            peer.versionMismatch = true;

            uint32_t cnt = std::min<uint32_t>(resp.monitorCount, static_cast<uint32_t>(kMaxMonitors));
            for (uint32_t i = 0; i < cnt; ++i) {
                resp.monitors[i].friendlyName[_countof(resp.monitors[i].friendlyName) - 1] = L'\0';
                peer.monitors.push_back(resp.monitors[i]);
            }
            upsertPeer(senderIp, std::move(peer), false);
        }
    }

    peers.reserve(order.size());
    for (const auto& ip : order) {
        auto it = byIp.find(ip);
        if (it != byIp.end()) {
            peers.push_back(std::move(it->second));
        }
    }
    return peers;
}

bool SenderEngine::Connect(const SenderConfig& cfg) {
    Logger::Instance().SetThreadBreadcrumb("Connect", L"Acquiring lifecycleMutex ip=" + Utf8ToWide(cfg.targetIp));
    Logger::Instance().Trace("SND-CONN", L"Connect() called target=" + Utf8ToWide(cfg.targetIp) +
                                         L" codec=" + std::to_wstring(static_cast<int>(cfg.codec)) +
                                         L" mode=" + std::to_wstring(static_cast<int>(cfg.mode)) +
                                         L" mbps=" + std::to_wstring(cfg.bitrateMbps) +
                                         L" fps=" + std::to_wstring(cfg.targetFps));
    std::lock_guard<std::mutex> lifeLock(m_lifecycleMutex);
    m_abortRequested = false;
    m_preserveVirtualDisplaysOnStop = false;
    return ConnectInternal(cfg, false);
}

bool SenderEngine::SwitchDisplayMode(const SenderConfig& cfg) {
    Logger::Instance().SetThreadBreadcrumb("SwitchMode", L"Acquiring lifecycleMutex mode=" + std::to_wstring(static_cast<int>(cfg.mode)));
    Logger::Instance().Trace("SND-MODE", L"SwitchDisplayMode() called mode=" + std::to_wstring(static_cast<int>(cfg.mode)));
    std::lock_guard<std::mutex> lifeLock(m_lifecycleMutex);
    m_abortRequested = false;
    const bool keepVdd = m_usingExternalDisplays.load() && m_createdVirtualDisplays.load() &&
                         (cfg.mode != DisplayMode::MirrorPrimary);
    struct PreserveResetGuard {
        std::atomic<bool>& flag;
        ~PreserveResetGuard() { flag.store(false); }
    } resetGuard{ m_preserveVirtualDisplaysOnStop };
    m_preserveVirtualDisplaysOnStop = keepVdd;
    return ConnectInternal(cfg, keepVdd);
}

bool SenderEngine::ConnectInternal(const SenderConfig& cfg, bool preserveVirtualDisplays) {
    Logger::Instance().SetThreadBreadcrumb("Connect", L"DisconnectInternal pre-connect");
    DisconnectInternal(preserveVirtualDisplays);

    if (m_abortRequested.load()) {
        if (preserveVirtualDisplays) {
            m_preserveVirtualDisplaysOnStop = false;
            DisconnectInternal(false);
        }
        Logger::Instance().ClearThreadBreadcrumb("Connect");
        return false;
    }

    auto abortAndCleanup = [&](const std::wstring& stateText, const std::wstring& errMsg, bool authRejected = false) {
        m_connecting = false;
        m_preserveVirtualDisplaysOnStop = false;
        m_controlSock.Close();
        if (preserveVirtualDisplays || m_createdVirtualDisplays.load()) {
            DisconnectInternal(false);
        }
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_status.connected = false;
        m_status.connecting = false;
        m_status.usingExternalDisplays = false;
        if (authRejected) m_status.authRejected = true;
        if (!stateText.empty()) m_status.stateText = stateText;
        if (!errMsg.empty()) m_status.lastError = errMsg;
    };

    {
        bool active = VirtualDisplayCtl::IsDriverActive();
        Logger::Instance().Trace("SND-CONN", L"DriverActive=" + std::wstring(active ? L"true" : L"false") +
                                             L" preserveVdd=" + std::wstring(preserveVirtualDisplays ? L"true" : L"false"));
        m_cachedDriverActive.store(active);
        m_lastDriverCheckMs.store(GetTickCount64());
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_cfg = cfg;
        m_status = SenderStatus{};
        m_status.connecting = true;
        m_status.connected = preserveVirtualDisplays;
        m_status.usingExternalDisplays = preserveVirtualDisplays;
        m_status.driverActive = active;
        m_status.peerIp = cfg.targetIp;
        m_status.stateText = preserveVirtualDisplays ? L"Wechsle Anzeigemodus..." : L"Verbinde mit PC...";
    }

    if (!preserveVirtualDisplays) {
        std::lock_guard<std::mutex> vl(m_virtualRectsMutex);
        m_virtualOutputRects.clear();
        m_usingExternalDisplays = false;
        m_createdVirtualDisplays = false;
    } else {
        m_usingExternalDisplays = true;
        m_createdVirtualDisplays = true;
    }
    m_remoteStopped = false;
    m_stop = false;
    m_connected = preserveVirtualDisplays;
    m_connecting = true;

    Logger::Instance().SetThreadBreadcrumb("Connect", L"TCP Connect " + Utf8ToWide(cfg.targetIp) + L":" + std::to_wstring(cfg.controlPort));
    if (!m_controlSock.Connect(cfg.targetIp, cfg.controlPort, 3000, &m_stop)) {
        std::wstring errMsg = L"TCP-Verbindung zum PC (" + Utf8ToWide(cfg.targetIp) + L":" +
                              std::to_wstring(cfg.controlPort) + L") fehlgeschlagen.";
        Logger::Instance().Error("SND-CONN", errMsg);
        abortAndCleanup(L"Verbindung fehlgeschlagen", errMsg);
        Logger::Instance().ClearThreadBreadcrumb("Connect");
        return false;
    }

    m_controlSock.TuneLowLatency(256 * 1024, 256 * 1024);
    m_controlSock.SetTimeouts(3000, 5000);

    std::wstring iniPath;
    {
        std::lock_guard<std::mutex> cl(m_cfgIoMutex);
        iniPath = m_configIniPath;
    }

    HelloSenderPayload helloReq{};
    CopyWideSafe(helloReq.senderName, _countof(helloReq.senderName), GetHostComputerName());
    helloReq.preferredCodec = static_cast<uint8_t>(cfg.codec);
    helloReq.targetBitrateMbps = cfg.bitrateMbps;
    helloReq.targetFps = cfg.targetFps; // 0 = Auto (Monitor-Hz)
    GetMacForTargetIp(cfg.targetIp, helloReq.senderMac);
    if (!iniPath.empty()) {
        LoadOrCreateLocalDeviceId(iniPath, helloReq.senderDeviceId);
    }
    helloReq.senderVersion = CurrentAppVersionTuple();

    EcdhKeyPair ecdh;
    const bool ecdhOk = cfg.encryptionEnabled && ecdh.Generate();
    HelloCryptoExt cryptoExt{};
    ecdh.FillCryptoExt(ecdhOk, cryptoExt);
    std::vector<uint8_t> helloBuf(sizeof(helloReq) + sizeof(cryptoExt));
    std::memcpy(helloBuf.data(), &helloReq, sizeof(helloReq));
    std::memcpy(helloBuf.data() + sizeof(helloReq), &cryptoExt, sizeof(cryptoExt));

    Logger::Instance().SetThreadBreadcrumb("Connect", L"Send HelloSender");
    if (!m_controlSock.SendPacket(MsgType::HelloSender, helloBuf.data(), static_cast<uint32_t>(helloBuf.size()))) {
        Logger::Instance().Error("SND-CONN", L"Handshake senden fehlgeschlagen.");
        abortAndCleanup(L"Verbindung fehlgeschlagen", L"Handshake senden fehlgeschlagen.");
        Logger::Instance().ClearThreadBreadcrumb("Connect");
        return false;
    }

    PacketHeader hdr{};
    std::vector<uint8_t> payload;
    uint16_t remoteProtoVer = 0;
    bool rawVerMismatch = false;
    bool closedCleanly = false;

    auto setVersionMismatchError = [&](uint16_t peerProtoVer, const AppVersionTuple& peerAppVer, const std::wstring& extraMsg) {
        std::wstring msg = L"Versionskonflikt: Laptop nutzt Protokoll v" + std::to_wstring(kProtocolVersion) +
                           L" (App v" + FormatVersionTuple(CurrentAppVersionTuple()) + L")";
        if (peerProtoVer > 0) {
            msg += L", PC meldet Protokoll v" + std::to_wstring(peerProtoVer);
            if (peerAppVer.major > 0 || peerAppVer.minor > 0) {
                msg += L" (App v" + FormatVersionTuple(peerAppVer) + L")";
            }
        } else {
            msg += L", PC verwendet vermutlich eine aeltere inkompatible Version (v1)";
        }
        if (!extraMsg.empty()) {
            msg += L" - " + extraMsg;
        } else {
            msg += L". Bitte beide Geraete ueber den integrierten GitHub-Updater aktualisieren.";
        }
        Logger::Instance().Warn("SND-VER", msg);
        abortAndCleanup(L"Versionskonflikt mit PC", msg);
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_status.versionMismatch = true;
        m_status.remoteProtocolVersion = peerProtoVer;
        m_status.remoteAppVersion = peerAppVer;
    };

    if (!WaitForControlPacketRaw(m_controlSock, hdr, payload, remoteProtoVer, rawVerMismatch, closedCleanly, 5000, m_stop)) {
        if (rawVerMismatch) {
            setVersionMismatchError(remoteProtoVer, AppVersionTuple{}, L"");
            return false;
        }
        if (closedCleanly && !m_stop) {
            setVersionMismatchError(1, AppVersionTuple{},
                                    L"Verbindung wurde direkt nach Handshake geschlossen (aelterer Receiver v1?). Bitte beide Apps aktualisieren.");
            return false;
        }
        abortAndCleanup(L"Verbindung fehlgeschlagen", L"Ungueltige oder fehlende Handshake-Antwort vom PC.");
        return false;
    }

    if (hdr.type == static_cast<uint16_t>(MsgType::VersionMismatch)) {
        VersionMismatchPayload vm{};
        if (payload.size() >= sizeof(vm)) {
            std::memcpy(&vm, payload.data(), sizeof(vm));
            vm.message[_countof(vm.message) - 1] = L'\0';
        }
        setVersionMismatchError(vm.protocolVersion ? vm.protocolVersion : remoteProtoVer,
                                vm.appVersion,
                                vm.message[0] ? std::wstring(vm.message) : L"");
        return false;
    }

    if (hdr.type == static_cast<uint16_t>(MsgType::PairChallenge)) {
        PairChallengePayload ch{};
        if (payload.size() >= sizeof(ch)) {
            std::memcpy(&ch, payload.data(), sizeof(ch));
            ch.pcName[_countof(ch.pcName) - 1] = L'\0';
        }
        std::wstring pcNameW = ch.pcName[0] ? std::wstring(ch.pcName) : Utf8ToWide(cfg.targetIp);
        uint8_t attemptsLeft = 3;
        std::wstring promptMsg = L"Bitte die 6-stellige PIN vom PC-Bildschirm eingeben:";
        bool authed = false;

        while (!m_stop && !authed) {
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                m_status.stateText = L"PIN-Bestaetigung am PC (" + pcNameW + L")...";
            }

            PinPromptCallback pinCb;
            {
                std::lock_guard<std::mutex> cl(m_cfgIoMutex);
                pinCb = m_pinPromptCb;
            }
            std::string enteredPin;
            if (!pinCb || !pinCb(pcNameW, cfg.targetIp, ch.pcVersion, attemptsLeft, promptMsg, enteredPin) || m_stop) {
                abortAndCleanup(L"PIN-Eingabe abgebrochen", L"PIN-Kopplung vom Benutzer abgebrochen.", true);
                return false;
            }

            PairVerifyPayload pv{};
            strncpy_s(pv.pinCode, _countof(pv.pinCode), enteredPin.c_str(), _TRUNCATE);
            CopyWideSafe(pv.senderName, _countof(pv.senderName), GetHostComputerName());
            std::memcpy(pv.senderMac, helloReq.senderMac, 6);
            std::memcpy(pv.senderDeviceId, helloReq.senderDeviceId, 16);

            if (!m_controlSock.SendPacket(MsgType::PairVerify, &pv, sizeof(pv))) {
                abortAndCleanup(L"Kopplung abgelehnt", L"Verbindung waehrend der PIN-Pruefung beendet (evtl. vom PC abgelehnt).", true);
                return false;
            }

            if (!WaitForControlPacketRaw(m_controlSock, hdr, payload, remoteProtoVer, rawVerMismatch, closedCleanly, 10000, m_stop)) {
                abortAndCleanup(L"PIN-Pruefung fehlgeschlagen", L"Keine Antwort auf PIN-Pruefung vom PC erhalten.", true);
                return false;
            }

            if (hdr.type == static_cast<uint16_t>(MsgType::PairResult) && payload.size() >= sizeof(PairResultPayload)) {
                PairResultPayload pr{};
                std::memcpy(&pr, payload.data(), sizeof(pr));
                pr.message[_countof(pr.message) - 1] = L'\0';
                if (pr.accepted) {
                    authed = true;
                    break;
                }
                attemptsLeft = pr.remainingAttempts;
                promptMsg = pr.message[0] ? std::wstring(pr.message) : L"Falsche PIN.";
                if (attemptsLeft == 0) {
                    abortAndCleanup(L"Kopplung abgelehnt", L"PIN-Kopplung abgelehnt: " + promptMsg, true);
                    return false;
                }
            } else {
                abortAndCleanup(L"Kopplung abgelehnt", L"Unerwartete Antwort waehrend der PIN-Pruefung.", true);
                return false;
            }
        }

        if (!authed) {
            abortAndCleanup(L"Kopplung abgelehnt", L"PIN-Authentifizierung nicht abgeschlossen.", true);
            return false;
        }

        if (!WaitForControlPacketRaw(m_controlSock, hdr, payload, remoteProtoVer, rawVerMismatch, closedCleanly, 5000, m_stop)) {
            if (rawVerMismatch) {
                setVersionMismatchError(remoteProtoVer, AppVersionTuple{}, L"");
                return false;
            }
            abortAndCleanup(L"Verbindung fehlgeschlagen", L"HelloReceiver nach PIN-Bestaetigung ausgeblieben.");
            return false;
        }
    }

    if (hdr.type == static_cast<uint16_t>(MsgType::VersionMismatch)) {
        VersionMismatchPayload vm{};
        if (payload.size() >= sizeof(vm)) {
            std::memcpy(&vm, payload.data(), sizeof(vm));
            vm.message[_countof(vm.message) - 1] = L'\0';
        }
        setVersionMismatchError(vm.protocolVersion ? vm.protocolVersion : remoteProtoVer,
                                vm.appVersion,
                                vm.message[0] ? std::wstring(vm.message) : L"");
        return false;
    }

    if (hdr.type != static_cast<uint16_t>(MsgType::HelloReceiver) ||
        payload.size() < sizeof(HelloReceiverPayload)) {
        abortAndCleanup(L"Verbindung fehlgeschlagen", L"Ungueltige Handshake-Antwort vom PC.");
        return false;
    }

    HelloReceiverPayload helloResp{};
    std::memcpy(&helloResp, payload.data(), sizeof(helloResp));
    helloResp.pcName[_countof(helloResp.pcName) - 1] = L'\0';

    size_t extOffset = sizeof(HelloReceiverPayload);
    // Persist authenticated PC in sender.ini [TrustedDevices] so it can trigger remote connections later
    {
        std::wstring trustedIniPath;
        {
            std::lock_guard<std::mutex> lk(m_cfgIoMutex);
            trustedIniPath = m_configIniPath;
        }
        uint8_t pcMac[6]{};
        uint8_t pcDevId[16]{};
        if (payload.size() >= extOffset + sizeof(HelloReceiverIdentityExt)) {
            HelloReceiverIdentityExt ext{};
            std::memcpy(&ext, payload.data() + extOffset, sizeof(ext));
            if (ext.magic == kHelloReceiverExtMagic) {
                std::memcpy(pcMac, ext.receiverMac, 6);
                std::memcpy(pcDevId, ext.receiverDeviceId, 16);
                extOffset += sizeof(HelloReceiverIdentityExt);
            }
        }
        uint8_t arpMac[6]{};
        if (ResolvePeerMacFromIp(cfg.targetIp, arpMac) && !IsAllZero(arpMac, 6)) {
            std::memcpy(pcMac, arpMac, 6);
        }
        if (!trustedIniPath.empty() && (!IsAllZero(pcMac, 6) || !IsAllZero(pcDevId, 16))) {
            std::wstring pcNameW = helloResp.pcName[0] ? std::wstring(helloResp.pcName) : Utf8ToWide(cfg.targetIp);
            SaveTrustedDevice(trustedIniPath, pcNameW, pcMac, pcDevId, cfg.targetIp);
        }
    }

    std::shared_ptr<SessionCrypto> sessionCrypto;
    if (ecdhOk && payload.size() >= extOffset + sizeof(HelloCryptoExt)) {
        HelloCryptoExt rxCrypto{};
        std::memcpy(&rxCrypto, payload.data() + extOffset, sizeof(rxCrypto));
        if (EcdhKeyPair::IsValidCryptoExt(rxCrypto) && (rxCrypto.flags & 1u) != 0) {
            sessionCrypto = ecdh.DeriveSessionCrypto(rxCrypto.ecdhPub, rxCrypto.nonce, true);
            if (!sessionCrypto || !sessionCrypto->IsValid()) {
                Logger::Instance().Error("SND-CRY", L"ECDH session key derivation failed.");
                abortAndCleanup(L"Verschluesselung fehlgeschlagen", L"ECDH-Schluesselableitung fehlgeschlagen.");
                Logger::Instance().ClearThreadBreadcrumb("Connect");
                return false;
            }
        }
    }
    const bool linkEncrypted = (sessionCrypto && sessionCrypto->IsValid());
    {
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        m_sessionCrypto = sessionCrypto;
    }
    if (linkEncrypted) {
        m_controlSock.SetCrypto(sessionCrypto, CryptoChannel::ControlTcp, true);
        Logger::Instance().Info("SND-CRY", L"LAN AES-256-GCM encryption negotiated (ECDH P-256).");
    } else {
        Logger::Instance().Info("SND-CRY", cfg.encryptionEnabled
            ? L"Peer did not enable encryption (running in compatibility mode)."
            : L"LAN encryption disabled by local setting.");
    }

    if (helloResp.monitorCount == 0) {
        abortAndCleanup(L"Verbindung fehlgeschlagen", L"PC meldet 0 Monitore.");
        return false;
    }

    std::vector<DisplayOutputInfo> captureOutputs;
    std::wstring vddErr;
    Logger::Instance().SetThreadBreadcrumb("Connect", L"SetupVirtualDisplays");
    if (!SetupVirtualDisplays(helloResp, cfg, captureOutputs, vddErr, preserveVirtualDisplays)) {
        Logger::Instance().Error("SND-VDD", vddErr);
        abortAndCleanup(L"Display-Setup fehlgeschlagen", vddErr);
        Logger::Instance().ClearThreadBreadcrumb("Connect");
        return false;
    }
    Logger::Instance().Trace("SND-VDD", L"SetupVirtualDisplays succeeded captureOutputs=" + std::to_wstring(captureOutputs.size()));

    if (cfg.mode != DisplayMode::MirrorPrimary && !captureOutputs.empty()) {
        std::vector<RECT> vRects;
        vRects.reserve(captureOutputs.size());
        for (const auto& o : captureOutputs) {
            vRects.push_back(o.desktopRect);
        }
        {
            std::lock_guard<std::mutex> vl(m_virtualRectsMutex);
            m_virtualOutputRects = std::move(vRects);
        }
        m_usingExternalDisplays = true;
    }

    StartSessionPayload startReq{};
    uint32_t streamCount = static_cast<uint32_t>(std::min<size_t>(captureOutputs.size(), kMaxMonitors));
    startReq.streamCount = streamCount;
    for (uint32_t i = 0; i < streamCount; ++i) {
        uint32_t targetPcMon = (cfg.mode == DisplayMode::ExtendSecondary && helloResp.monitorCount >= 2) ? 1u : i;
        uint32_t monHz = (helloResp.monitors[targetPcMon].refreshHz >= 30 && helloResp.monitors[targetPcMon].refreshHz <= 240)
                             ? helloResp.monitors[targetPcMon].refreshHz
                             : 60u;
        uint32_t effFps = ResolveWorkerEffectiveFps(cfg.targetFps, monHz, streamCount);
        AutoBitratePlan brPlan = ResolveStreamBitratePlan(
            cfg.bitrateMbps, captureOutputs[i].width, captureOutputs[i].height,
            effFps, (cfg.codec == CodecType::Auto || cfg.codec == CodecType::HEVC || cfg.codec == CodecType::HEVC10), i, streamCount);
        startReq.streams[i].monitorIndex = targetPcMon;
        startReq.streams[i].width = captureOutputs[i].width;
        startReq.streams[i].height = captureOutputs[i].height;
        startReq.streams[i].refreshHz = monHz;
        startReq.streams[i].codec = static_cast<uint8_t>(cfg.codec);
        startReq.streams[i].bitrateMbps = brPlan.startMbps;
        startReq.streams[i].targetFps = effFps;
    }

    Logger::Instance().SetThreadBreadcrumb("Connect", L"Send StartSession & wait SessionAck");
    if (!m_controlSock.SendPacket(MsgType::StartSession, &startReq, sizeof(startReq))) {
        Logger::Instance().Error("SND-CONN", L"StartSession konnte nicht gesendet werden.");
        abortAndCleanup(L"Getrennt", L"StartSession konnte nicht gesendet werden.");
        Logger::Instance().ClearThreadBreadcrumb("Connect");
        return false;
    }

    if (!WaitForControlPacketRaw(m_controlSock, hdr, payload, remoteProtoVer, rawVerMismatch, closedCleanly, 5000, m_stop) ||
        hdr.type != static_cast<uint16_t>(MsgType::SessionAck) ||
        payload.size() < sizeof(SessionAckPayload)) {
        Logger::Instance().Error("SND-CONN", L"Keine SessionAck-Antwort vom PC erhalten.");
        abortAndCleanup(L"Getrennt", L"Keine SessionAck-Antwort vom PC erhalten.");
        Logger::Instance().ClearThreadBreadcrumb("Connect");
        return false;
    }

    SessionAckPayload ack{};
    std::memcpy(&ack, payload.data(), sizeof(ack));
    ack.message[_countof(ack.message) - 1] = L'\0';
    if (!ack.accepted) {
        std::wstring msg = std::wstring(L"PC hat Session abgelehnt: ") + ack.message;
        Logger::Instance().Error("SND-CONN", msg);
        abortAndCleanup(L"Getrennt", msg);
        Logger::Instance().ClearThreadBreadcrumb("Connect");
        return false;
    }

    // Set recv timeout for packet reads after WaitReadable wakes
    m_controlSock.SetTimeouts(2000, 1500);

    {
        std::lock_guard<std::mutex> fm(m_fecMutex);
        m_adaptiveFec.Reset();
    }
    m_fecLevel.store(static_cast<uint8_t>(FecRedundancyLevel::Normal), std::memory_order_relaxed);
    m_fileQosLimitBps.store(0, std::memory_order_relaxed);
    m_fileTransfer.SetMaxSendBytesPerSec(0);

    // Spawn per-monitor capture/encode/stream workers
    std::vector<std::unique_ptr<StreamWorker>> newWorkers;
    newWorkers.reserve(streamCount);
    for (uint32_t i = 0; i < streamCount; ++i) {
        auto w = std::make_unique<StreamWorker>();
        w->streamIndex = i;
        w->targetPcMonitor = startReq.streams[i].monitorIndex;
        w->adapterIndex = captureOutputs[i].adapterIndex;
        w->outputIndex = captureOutputs[i].outputIndex;
        w->desktopRect = captureOutputs[i].desktopRect;
        w->width = captureOutputs[i].width;
        w->height = captureOutputs[i].height;
        w->refreshHz = startReq.streams[i].refreshHz;
        w->codec = cfg.codec;
        w->bitrateMbps = startReq.streams[i].bitrateMbps;
        w->targetFps = startReq.streams[i].targetFps;
        w->sessionStreamCount = streamCount;
        w->desiredCodec.store(static_cast<uint8_t>(cfg.codec));
        w->desiredBitrateMbps.store(cfg.bitrateMbps);
        w->desiredTargetFps.store(cfg.targetFps);
        w->peerIp = cfg.targetIp;
        w->streamPort = static_cast<uint16_t>(kPortStreamBase + i);
        w->stats.monitorIndex = startReq.streams[i].monitorIndex;
        w->stats.width = w->width;
        w->stats.height = w->height;
        w->stats.configuredBitrateMbps = startReq.streams[i].bitrateMbps;
        w->stats.liveBitrateMbps = startReq.streams[i].bitrateMbps;
        w->stats.autoBitrate = (cfg.bitrateMbps == kBitrateAutoMbps);
        w->stats.targetFps = w->targetFps;

        StreamWorker* raw = w.get();
        w->thread = std::thread([this, raw]() { RunStreamWorker(raw); });
        newWorkers.push_back(std::move(w));
    }
    {
        std::lock_guard<std::mutex> wl(m_workersMutex);
        m_workers = std::move(newWorkers);
    }

    m_preserveVirtualDisplaysOnStop = false;
    m_connected = true;
    m_connecting = false;
    m_clipboard.SetEnabled(m_clipboardEnabled.load());
    m_clipboard.SetFileCopyCallback([this](const std::vector<std::wstring>& paths) {
        if (m_clipboardEnabled.load() && m_connected.load() && m_fileTransfer.IsConnected()) {
            m_fileTransfer.QueueClipboardPaths(paths);
        }
    });
    m_fileTransfer.SetClipboardFilesReceivedCallback([this](const std::vector<std::wstring>& localPaths) {
        if (m_clipboardEnabled.load()) {
            m_clipboard.ApplyRemoteFiles(localPaths);
        }
    });
    m_clipboard.Start([this](uint32_t kind, uint64_t hash64, const std::vector<uint8_t>& data) {
        SendClipboardData(kind, hash64, data);
    });

    {
        TcpSocket fileSock;
        if (fileSock.Connect(cfg.targetIp, kPortFileTransfer, 2000, &m_stop)) {
            m_fileTransfer.Start(std::move(fileSock), L"", sessionCrypto, true);
        } else {
            Logger::Instance().Warn("FILE-TX", L"Could not connect dedicated file transfer port 48214.");
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_status.connecting = false;
        m_status.connected = true;
        m_status.remoteAppVersion = helloResp.receiverVersion;
        m_status.usingExternalDisplays = m_usingExternalDisplays.load();
        m_status.encrypted = linkEncrypted;
        m_status.encryptionLabel = linkEncrypted ? L"AES-256-GCM" : L"";
        m_status.peerName = helloResp.pcName;
        m_status.peerIp = cfg.targetIp;
        m_status.stateText = L"Verbunden mit " + m_status.peerName + L" (" +
                             std::to_wstring(streamCount) + L" Monitor(e))";
    }

    m_cursorUdpSeq = 0;
    m_lastMouseMoveSeq = 0;
    m_lastMouseBtnSeq = 0;
    if (!m_realtimeUdpSock.Bind(kPortRealtimeUdp, true)) {
        Logger::Instance().Warn("SND-UDP", L"Could not bind realtime UDP port " + std::to_wstring(kPortRealtimeUdp));
    } else {
        m_realtimeUdpThread = std::thread(&SenderEngine::RealtimeUdpLoop, this);
    }

    m_audioCompression.store(cfg.audioCompression);
    m_audioSender.SetCrypto(sessionCrypto);
    m_audioSender.SetCompressionEnabled(cfg.audioCompression);
    m_audioSender.SetEnabled(m_audioEnabled.load());
    m_audioSender.Start(cfg.targetIp, kPortAudioUdp);

    m_controlThread = std::thread(&SenderEngine::ControlLoop, this);

    Logger::Instance().ClearThreadBreadcrumb("Connect");
    Logger::Instance().Info("SND-OK", L"Streaming session started with " + std::to_wstring(streamCount) + L" stream(s).");
    return true;
}

bool SenderEngine::SetupVirtualDisplays(const HelloReceiverPayload& hello,
                                        const SenderConfig& cfg,
                                        std::vector<DisplayOutputInfo>& outSelectedOutputs,
                                        std::wstring& outError,
                                        bool preserveExistingVirtualDisplays) {
    outSelectedOutputs.clear();

    if (cfg.mode == DisplayMode::MirrorPrimary) {
        auto outs = DxgiCapture::EnumerateOutputs();
        if (outs.empty()) {
            outError = L"Kein aktiver DXGI-Bildschirm auf dem Laptop gefunden.";
            return false;
        }
        auto it = std::find_if(outs.begin(), outs.end(), [](const DisplayOutputInfo& o) { return o.isPrimary; });
        outSelectedOutputs.push_back(it != outs.end() ? *it : outs.front());
        return true;
    }

    if (!VirtualDisplayCtl::IsDriverActive()) {
        outError = L"Screen2PC Virtual Display Treiber ist nicht aktiv. Bitte scripts\\install_driver.ps1 als Admin auf dem Laptop ausfuehren oder Modus 'Mirror' waehlen.";
        return false;
    }

    uint32_t desiredCount = (cfg.mode == DisplayMode::ExtendAll)
                                ? std::min<uint32_t>(hello.monitorCount, static_cast<uint32_t>(kMaxMonitors))
                                : 1u;
    if (desiredCount == 0) desiredCount = 1;

    uint32_t startMonIdx = (cfg.mode == DisplayMode::ExtendSecondary && hello.monitorCount >= 2) ? 1u : 0u;

    std::vector<vdd::VddMonitorSpec> specs;
    for (uint32_t i = 0; i < desiredCount; ++i) {
        uint32_t srcIdx = std::min<uint32_t>(startMonIdx + i, hello.monitorCount - 1);
        vdd::VddMonitorSpec s{};
        s.width = hello.monitors[srcIdx].width ? hello.monitors[srcIdx].width : 1920;
        s.height = hello.monitors[srcIdx].height ? hello.monitors[srcIdx].height : 1080;
        s.refreshHz = hello.monitors[srcIdx].refreshHz ? hello.monitors[srcIdx].refreshHz : 60u;
        if (s.refreshHz < 30 || s.refreshHz > 240) s.refreshHz = 60;
        specs.push_back(s);
    }

    auto toCandidates = [](const std::vector<DisplayOutputInfo>& outs) {
        std::vector<DisplayOutputCandidate> cands;
        cands.reserve(outs.size());
        for (const auto& o : outs) {
            DisplayOutputCandidate c{};
            c.deviceName = o.deviceName;
            c.desktopRect = o.desktopRect;
            c.width = o.width;
            c.height = o.height;
            c.isPrimary = o.isPrimary;
            c.isVirtualDisplay = o.isVirtualDisplay;
            c.isInternalPanel = o.isInternalPanel;
            cands.push_back(std::move(c));
        }
        return cands;
    };

    // Snapshot existing outputs before applying virtual monitor config
    auto before = DxgiCapture::EnumerateOutputs();
    const auto beforeCands = toCandidates(before);
    size_t beforeVirtualCount = 0;
    for (const auto& o : before) {
        if (o.isVirtualDisplay) ++beforeVirtualCount;
    }

    auto formatOutputs = [](const std::vector<DisplayOutputInfo>& outs) -> std::wstring {
        if (outs.empty()) return L"<none>";
        std::wstring s;
        for (size_t i = 0; i < outs.size(); ++i) {
            if (i > 0) s += L", ";
            s += outs[i].deviceName + L"(" + std::to_wstring(outs[i].width) + L"x" +
                 std::to_wstring(outs[i].height) + L"@" +
                 std::to_wstring(outs[i].desktopRect.left) + L"," +
                 std::to_wstring(outs[i].desktopRect.top) +
                 (outs[i].isPrimary ? L"*" : L"") +
                 (outs[i].isVirtualDisplay ? L"[V]" : L"") +
                 (outs[i].isInternalPanel ? L"[INT]" : L"") + L")";
        }
        return s;
    };

    Logger::Instance().Info("VDD-SETUP",
        L"Requesting " + std::to_wstring(specs.size()) + L" virtual display(s)" +
        (preserveExistingVirtualDisplays ? L" (zero-gap transition)" : L"") +
        L". Before: " + formatOutputs(before));

    if (!VirtualDisplayCtl::SetMonitors(specs)) {
        outError = L"VirtualDisplayCtl::SetMonitors fehlgeschlagen (Named Pipe Fehler).";
        return false;
    }
    m_createdVirtualDisplays = true;

    if (preserveExistingVirtualDisplays && beforeVirtualCount != desiredCount) {
        // Give Windows DWM/DXGI a moment to process monitor arrival/departure before first poll
        SleepInterruptible(200, m_stop);
    }

    // Poll DXGI outputs until the virtual displays settle in Windows Display Manager
    const auto startPoll = std::chrono::steady_clock::now();
    const auto deadline = startPoll + std::chrono::milliseconds(10000);
    int extendAttempts = 0;
    std::chrono::steady_clock::time_point lastExtendAttempt{};
    size_t lastAfterCount = before.size();
    std::vector<DisplayOutputInfo> lastAfter = before;

    while (std::chrono::steady_clock::now() < deadline && !m_stop) {
        auto after = DxgiCapture::EnumerateOutputs();
        if (after.size() != lastAfterCount) {
            lastAfterCount = after.size();
            Logger::Instance().Info("VDD-SETUP", L"Outputs changed: " + formatOutputs(after));
        }
        lastAfter = after;

        const auto afterCands = toCandidates(after);
        const auto now = std::chrono::steady_clock::now();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - startPoll).count();
        const auto sel = SelectVirtualDisplayCandidates(
            beforeCands, afterCands, specs, desiredCount, /*allowExtraVirtualFallback=*/elapsedMs >= 3000);

        if ((sel.hasOverlappingPrimary ||
             (sel.selectedIndices.size() < desiredCount && elapsedMs > 800)) &&
            extendAttempts < 4 &&
            (lastExtendAttempt.time_since_epoch().count() == 0 ||
             now - lastExtendAttempt > std::chrono::milliseconds(1200))) {
            ++extendAttempts;
            lastExtendAttempt = now;
            LONG sdc = ERROR_SUCCESS;
            const wchar_t* topoName = L"SDC_TOPOLOGY_EXTEND";
            if (sel.anyInternalActive) {
                sdc = SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_EXTEND);
            } else if (desiredCount == 1 || extendAttempts >= 2) {
                // Laptop lid closed (no internal panel): activate external/virtual display(s)
                topoName = L"SDC_TOPOLOGY_EXTERNAL";
                sdc = SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_EXTERNAL);
                if (sdc != ERROR_SUCCESS) {
                    Logger::Instance().Warn("VDD-SETUP",
                        L"SetDisplayConfig(SDC_TOPOLOGY_EXTERNAL) returned " + std::to_wstring(sdc) +
                        L", falling back to SDC_TOPOLOGY_EXTEND");
                    topoName = L"SDC_TOPOLOGY_EXTEND";
                    sdc = SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_EXTEND);
                }
            } else {
                sdc = SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_EXTEND);
                if (sdc != ERROR_SUCCESS) {
                    Logger::Instance().Warn("VDD-SETUP",
                        L"SetDisplayConfig(SDC_TOPOLOGY_EXTEND) returned " + std::to_wstring(sdc) +
                        L", falling back to SDC_TOPOLOGY_EXTERNAL");
                    topoName = L"SDC_TOPOLOGY_EXTERNAL";
                    sdc = SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_EXTERNAL);
                }
            }
            Logger::Instance().Info("VDD-SETUP",
                std::wstring(L"SetDisplayConfig(") + topoName + L") attempt " + std::to_wstring(extendAttempts) +
                L" returned " + std::to_wstring(sdc) +
                L" (selected=" + std::to_wstring(sel.selectedIndices.size()) +
                L", activeV=" + std::to_wstring(sel.activeVirtualCount) +
                L", internal=" + std::to_wstring(sel.anyInternalActive ? 1 : 0) +
                L", overlap=" + std::to_wstring(sel.hasOverlappingPrimary ? 1 : 0) + L")");
            SleepInterruptible(400, m_stop);
            continue;
        }

        if (sel.selectedIndices.size() == desiredCount && !sel.hasOverlappingPrimary) {
            outSelectedOutputs.clear();
            for (size_t idx : sel.selectedIndices) {
                if (idx < after.size()) {
                    outSelectedOutputs.push_back(after[idx]);
                }
            }
            if (outSelectedOutputs.size() == desiredCount) {
                // Force exact target resolution & refresh rate in case Windows CCD restored
                // a stale cached resolution for this virtual monitor GUID.
                bool changedAnyMode = false;
                for (uint32_t i = 0; i < desiredCount; ++i) {
                    const auto& spec = specs[i];
                    auto& out = outSelectedOutputs[i];
                    DEVMODEW curDm{};
                    curDm.dmSize = sizeof(curDm);
                    bool hasCur = (EnumDisplaySettingsW(out.deviceName.c_str(), ENUM_CURRENT_SETTINGS, &curDm) != FALSE);
                    if (out.width == spec.width && out.height == spec.height &&
                        (!hasCur || curDm.dmDisplayFrequency == spec.refreshHz)) {
                        continue;
                    }

                    DEVMODEW dm{};
                    dm.dmSize = sizeof(dm);
                    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
                    dm.dmPelsWidth = spec.width;
                    dm.dmPelsHeight = spec.height;
                    dm.dmDisplayFrequency = spec.refreshHz;

                    LONG cds = ChangeDisplaySettingsExW(out.deviceName.c_str(), &dm, nullptr,
                                                        CDS_UPDATEREGISTRY | CDS_NORESET, nullptr);
                    if (cds != DISP_CHANGE_SUCCESSFUL && spec.refreshHz != 60) {
                        dm.dmDisplayFrequency = 60;
                        cds = ChangeDisplaySettingsExW(out.deviceName.c_str(), &dm, nullptr,
                                                       CDS_UPDATEREGISTRY | CDS_NORESET, nullptr);
                    }
                    if (cds != DISP_CHANGE_SUCCESSFUL) {
                        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
                        cds = ChangeDisplaySettingsExW(out.deviceName.c_str(), &dm, nullptr,
                                                       CDS_UPDATEREGISTRY | CDS_NORESET, nullptr);
                    }
                    if (cds == DISP_CHANGE_SUCCESSFUL) {
                        changedAnyMode = true;
                        Logger::Instance().Info("VDD-MODE",
                            L"Forced virtual display " + out.deviceName + L" to " +
                            std::to_wstring(dm.dmPelsWidth) + L"x" + std::to_wstring(dm.dmPelsHeight) +
                            L"@" + std::to_wstring(dm.dmDisplayFrequency) + L"Hz");
                    } else {
                        Logger::Instance().Warn("VDD-MODE",
                            L"ChangeDisplaySettingsExW failed (" + std::to_wstring(cds) + L") for " + out.deviceName);
                    }
                }
                if (changedAnyMode) {
                    ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
                    SleepInterruptible(250, m_stop);
                    auto refreshed = DxgiCapture::EnumerateOutputs();
                    for (auto& out : outSelectedOutputs) {
                        for (const auto& r : refreshed) {
                            if (r.deviceName == out.deviceName) {
                                out = r;
                                break;
                            }
                        }
                    }
                }
                Logger::Instance().Info("VDD-SETUP", L"Selected virtual display(s): " + formatOutputs(outSelectedOutputs));
                return true;
            }
        }

        SleepInterruptible(200, m_stop);
    }

    Logger::Instance().Error("VDD-SETUP", L"Timeout waiting for virtual display(s). Final outputs: " + formatOutputs(lastAfter));
    outError = L"Virtuelle Monitore wurden unter Windows innerhalb von 10s nicht sichtbar. Pruefe Windows-Anzeigeeinstellungen (Desktop erweitern).";
    VirtualDisplayCtl::ClearMonitors();
    m_createdVirtualDisplays = false;
    return false;
}

bool SenderEngine::ReconfigureStream(CodecType codec, uint32_t bitrateMbps, uint32_t targetFps) {
    Logger::Instance().SetThreadBreadcrumb("Reconfig", L"codec=" + std::to_wstring(static_cast<int>(codec)) +
                                                        L" mbps=" + std::to_wstring(bitrateMbps) +
                                                        L" fps=" + std::to_wstring(targetFps));
    Logger::Instance().Trace("SND-RCFG", L"ReconfigureStream codec=" + std::to_wstring(static_cast<int>(codec)) +
                                         L" mbps=" + std::to_wstring(bitrateMbps) +
                                         L" fps=" + std::to_wstring(targetFps));
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_cfg.codec = codec;
        m_cfg.bitrateMbps = bitrateMbps;
        m_cfg.targetFps = targetFps;
    }
    if (!m_connected.load()) {
        Logger::Instance().Trace("SND-RCFG", L"ReconfigureStream: not connected");
        Logger::Instance().ClearThreadBreadcrumb("Reconfig");
        return false;
    }

    std::vector<ReconfigureStreamPayload> notices;
    {
        std::lock_guard<std::mutex> wl(m_workersMutex);
        const uint32_t streamCount = static_cast<uint32_t>(std::max<size_t>(1, m_workers.size()));
        for (auto& w : m_workers) {
            uint32_t effFps = ResolveWorkerEffectiveFps(targetFps, w->refreshHz, streamCount);
            AutoBitratePlan brPlan = ResolveStreamBitratePlan(
                bitrateMbps, w->width, w->height, effFps,
                (codec == CodecType::Auto || codec == CodecType::HEVC || codec == CodecType::HEVC10),
                w->streamIndex, streamCount);
            w->desiredCodec.store(static_cast<uint8_t>(codec));
            w->desiredBitrateMbps.store(bitrateMbps);
            w->desiredTargetFps.store(targetFps);
            w->forceKeyframe.store(true);
            w->reconfigPending.store(true);

            ReconfigureStreamPayload req{};
            req.streamIndex = w->streamIndex;
            req.codec = static_cast<uint8_t>(codec);
            req.bitrateMbps = brPlan.startMbps;
            req.targetFps = effFps;
            notices.push_back(req);
        }
    }

    if (!notices.empty()) {
        Logger::Instance().SetThreadBreadcrumb("Reconfig", L"Acquiring controlSendMutex");
        std::lock_guard<std::mutex> lock(m_controlSendMutex);
        if (m_controlSock.IsValid()) {
            for (const auto& req : notices) {
                bool ok = m_controlSock.SendPacket(MsgType::ReconfigureStream, &req, sizeof(req));
                Logger::Instance().Trace("SND-RCFG", L"Sent ReconfigureStream stream=" + std::to_wstring(req.streamIndex) +
                                                     L" codec=" + std::to_wstring(req.codec) +
                                                     L" ok=" + (ok ? L"true" : L"false"));
            }
        }
    }
    Logger::Instance().ClearThreadBreadcrumb("Reconfig");
    return true;
}

void SenderEngine::ControlLoop() {
    ComScope comScope;
    auto lastHeartbeat = std::chrono::steady_clock::now();
    while (!m_stop && m_controlSock.IsValid()) {
        int wr = m_controlSock.WaitReadable(50);
        if (wr < 0) {
            Logger::Instance().Warn("SND-CTL", L"Control socket closed during wait.");
            m_stop = true;
            break;
        }
        if (wr > 0) {
            PacketHeader hdr{};
            std::vector<uint8_t> payload;
            if (m_controlSock.RecvPacket(hdr, payload)) {
                if (hdr.type == static_cast<uint16_t>(MsgType::RequestKeyframe) &&
                    payload.size() >= sizeof(RequestKeyframePayload)) {
                    RequestKeyframePayload req{};
                    std::memcpy(&req, payload.data(), sizeof(req));
                    std::lock_guard<std::mutex> wl(m_workersMutex);
                    for (auto& w : m_workers) {
                        if (w->streamIndex == req.monitorIndex || w->targetPcMonitor == req.monitorIndex) {
                            w->forceKeyframe = true;
                            w->remoteKeyframeReqCount.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                } else if (hdr.type == static_cast<uint16_t>(MsgType::StopSession)) {
                    Logger::Instance().Info("SND-CTL", L"Receiver requested StopSession.");
                    if (!m_disconnecting.load()) {
                        m_remoteStopped = true;
                    }
                    m_stop = true;
                    break;
                } else if (hdr.type == static_cast<uint16_t>(MsgType::ClipboardSync) &&
                           payload.size() >= sizeof(ClipboardHeader)) {
                    ClipboardHeader ch{};
                    std::memcpy(&ch, payload.data(), sizeof(ch));
                    if (ch.dataSize > 0 && ch.dataSize <= kMaxClipboardBytes &&
                        payload.size() >= sizeof(ch) + ch.dataSize) {
                        m_clipboard.ApplyRemote(ch.kind, ch.hash64, payload.data() + sizeof(ch), ch.dataSize);
                    }
                } else if (hdr.type == static_cast<uint16_t>(MsgType::KvmMouse) &&
                           payload.size() >= sizeof(KvmMouseEvent)) {
                    if (m_kvmEnabled.load()) {
                        KvmMouseEvent ev{};
                        std::memcpy(&ev, payload.data(), sizeof(ev));
                        bool accept = true;
                        if (ev.action != kMouseMove && hdr.reserved != 0) {
                            uint32_t prev = m_lastMouseBtnSeq.load(std::memory_order_relaxed);
                            if (static_cast<int32_t>(hdr.reserved - prev) <= 0) {
                                accept = false;
                            } else {
                                m_lastMouseBtnSeq.store(hdr.reserved, std::memory_order_relaxed);
                            }
                        }
                        if (accept) {
                            DispatchKvmMouse(ev);
                        }
                    }
                } else if (hdr.type == static_cast<uint16_t>(MsgType::KvmKey) &&
                           payload.size() >= sizeof(KvmKeyEvent)) {
                    if (m_kvmEnabled.load()) {
                        KvmKeyEvent ev{};
                        std::memcpy(&ev, payload.data(), sizeof(ev));
                        KvmInput::InjectKey(ev);
                    }
                } else if (hdr.type == static_cast<uint16_t>(MsgType::HudStreamControl) &&
                           payload.size() >= sizeof(HudStreamControlPayload)) {
                    HudStreamControlPayload ctrl{};
                    std::memcpy(&ctrl, payload.data(), sizeof(ctrl));
                    CodecType nextCodec{};
                    uint32_t curBitrate = 0;
                    uint32_t nextFps = 0;
                    {
                        std::lock_guard<std::mutex> lock(m_stateMutex);
                        nextCodec = m_cfg.codec;
                        curBitrate = m_cfg.bitrateMbps;
                        nextFps = m_cfg.targetFps;
                    }
                    if (ctrl.codec != 0xFF) {
                        CodecType reqC = static_cast<CodecType>(ctrl.codec);
                        if (reqC == CodecType::Auto || reqC == CodecType::H264 ||
                            reqC == CodecType::HEVC || reqC == CodecType::HEVC10 ||
                            reqC == CodecType::DeltaLossless) {
                            nextCodec = reqC;
                        }
                    }
                    if (ctrl.targetFps != 0xFFFFFFFFu && ctrl.targetFps <= 240u) {
                        nextFps = ctrl.targetFps;
                    }
                    if (ctrl.audioControl == 1) {
                        SetAudioEnabled(true);
                    } else if (ctrl.audioControl == 2) {
                        SetAudioEnabled(false);
                    }
                    Logger::Instance().Info("SND-HUD", L"PC Quick-HUD requested stream update: codec=" +
                        std::to_wstring(static_cast<uint32_t>(nextCodec)) + L", fps=" + std::to_wstring(nextFps) +
                        L", profile=" + std::to_wstring(ctrl.profileId));
                    ReconfigureStream(nextCodec, curBitrate, nextFps);
                    HudStreamControlCallback cbCopy;
                    {
                        std::lock_guard<std::mutex> lk(m_cfgIoMutex);
                        cbCopy = m_hudControlCb;
                    }
                    if (cbCopy) {
                        cbCopy(nextCodec, nextFps, ctrl.profileId, ctrl.audioControl, ctrl.dimControl);
                    }
                } else if (hdr.type == static_cast<uint16_t>(MsgType::NetworkFeedback) &&
                           payload.size() >= sizeof(NetworkFeedbackPayload)) {
                    NetworkFeedbackPayload fb{};
                    std::memcpy(&fb, payload.data(), sizeof(fb));
                    const NetworkQualityLevel qLvl = (fb.qualityLevel <= 2)
                        ? static_cast<NetworkQualityLevel>(fb.qualityLevel)
                        : NetworkQualityLevel::Warning;
                    const double jitterMs = static_cast<double>(fb.jitterMsX10) / 10.0;

                    FecRedundancyLevel nextFec = FecRedundancyLevel::Normal;
                    {
                        std::lock_guard<std::mutex> fl(m_fecMutex);
                        nextFec = m_adaptiveFec.Update(qLvl, jitterMs, fb.fecRecoveredDelta, fb.fecDroppedDelta);
                    }
                    m_fecLevel.store(static_cast<uint8_t>(nextFec), std::memory_order_relaxed);

                    double totalStreamMbps = 0.0;
                    {
                        std::lock_guard<std::mutex> wl(m_workersMutex);
                        for (const auto& w : m_workers) {
                            std::lock_guard<std::mutex> sl(w->statsMutex);
                            totalStreamMbps += w->stats.mbps;
                        }
                    }
                    const uint64_t qosLimit = ComputeAdaptiveTransferLimitBps(true, qLvl, jitterMs, totalStreamMbps);
                    m_fileTransfer.SetMaxSendBytesPerSec(qosLimit);
                    m_fileQosLimitBps.store(qosLimit, std::memory_order_relaxed);
                }
            } else {
                int err = WSAGetLastError();
                if (err != WSAETIMEDOUT) {
                    Logger::Instance().Warn("SND-CTL", L"Control socket closed, wsa=" + std::to_wstring(err));
                    m_stop = true;
                    break;
                }
            }
        }

        auto now = std::chrono::steady_clock::now();
        if (now - lastHeartbeat >= std::chrono::seconds(2)) {
            lastHeartbeat = now;
            std::lock_guard<std::mutex> lock(m_controlSendMutex);
            if (!m_controlSock.SendPacket(MsgType::Heartbeat, nullptr, 0)) {
                m_stop = true;
                break;
            }
        }
    }

    const bool keepVdd = m_preserveVirtualDisplaysOnStop.load();
    Logger::Instance().Trace("SND-CTL", L"ControlLoop exiting -> starting CleanupSessionResources keepVdd=" +
                                        std::wstring(keepVdd ? L"true" : L"false"));
    Logger::Instance().SetThreadBreadcrumb("Control", L"Exiting -> CleanupSessionResources");
    m_disconnecting = true;
    m_stop = true;
    if (!keepVdd) {
        m_connected = false;
    }
    CleanupSessionResources(keepVdd);
    m_disconnecting = false;
    Logger::Instance().ClearThreadBreadcrumb("Control");
    Logger::Instance().Trace("SND-CTL", L"ControlLoop cleanup done");

    std::lock_guard<std::mutex> lock(m_stateMutex);
    if (!keepVdd) {
        m_status.usingExternalDisplays = false;
        if (m_remoteStopped.load()) {
            m_status.remoteStopped = true;
        }
        if (m_status.connected) {
            m_status.connected = false;
            m_status.stateText = m_remoteStopped.load()
                                     ? L"Getrennt (Vom PC beendet)"
                                     : L"Getrennt (Verbindung beendet)";
        }
    }
    m_status.streams.clear();
}

bool SenderEngine::DispatchKvmMouse(const KvmMouseEvent& ev) {
    RECT rect{};
    bool haveRect = false;
    {
        std::lock_guard<std::mutex> wl(m_workersMutex);
        for (const auto& w : m_workers) {
            if (w->streamIndex == ev.monitorIndex || w->targetPcMonitor == ev.monitorIndex) {
                rect = w->desktopRect;
                if (rect.right <= rect.left || rect.bottom <= rect.top) {
                    rect = RECT{ 0, 0, static_cast<LONG>(w->width), static_cast<LONG>(w->height) };
                }
                haveRect = true;
                break;
            }
        }
        if (!haveRect && !m_workers.empty()) {
            const auto& w = m_workers.front();
            rect = w->desktopRect;
            if (rect.right <= rect.left || rect.bottom <= rect.top) {
                rect = RECT{ 0, 0, static_cast<LONG>(w->width), static_cast<LONG>(w->height) };
            }
            haveRect = true;
        }
    }
    if (!haveRect) return false;
    KvmInput::InjectMouse(ev, rect);
    return true;
}

void SenderEngine::RealtimeUdpLoop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    std::shared_ptr<SessionCrypto> sessionCrypto;
    {
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        sessionCrypto = m_sessionCrypto;
    }
    const bool expectEncrypted = (sessionCrypto && sessionCrypto->IsValid());
    uint8_t buf[512]{};
    std::vector<uint8_t> plainBuf;
    while (!m_stop && m_realtimeUdpSock.IsValid()) {
        std::string senderIp;
        uint16_t senderPort = 0;
        int n = m_realtimeUdpSock.RecvFrom(buf, sizeof(buf), senderIp, senderPort, 100);
        if (n <= 0) continue;

        const uint8_t* pktPtr = buf;
        size_t pktLen = static_cast<size_t>(n);
        if (expectEncrypted) {
            if (!sessionCrypto->DecryptUdpDatagram(
                    CryptoChannel::RealtimeUdp, /*expectFromSender=*/false, buf, pktLen, plainBuf)) {
                continue; // Reject plaintext or spoofed UDP when encrypted
            }
            pktPtr = plainBuf.data();
            pktLen = plainBuf.size();
        }
        if (pktLen < sizeof(PacketHeader) + sizeof(KvmMouseEvent)) continue;

        PacketHeader hdr{};
        std::memcpy(&hdr, pktPtr, sizeof(hdr));
        if (hdr.magic != kProtocolMagic || hdr.version != kProtocolVersion) continue;
        if (hdr.type != static_cast<uint16_t>(MsgType::KvmMouse) || hdr.payloadSize != sizeof(KvmMouseEvent)) continue;
        if (!m_kvmEnabled.load()) continue;

        KvmMouseEvent ev{};
        std::memcpy(&ev, pktPtr + sizeof(PacketHeader), sizeof(ev));

        if (ev.action == kMouseMove) {
            if (hdr.reserved != 0) {
                uint32_t prev = m_lastMouseMoveSeq.load(std::memory_order_relaxed);
                if (static_cast<int32_t>(hdr.reserved - prev) <= 0) {
                    continue;
                }
                m_lastMouseMoveSeq.store(hdr.reserved, std::memory_order_relaxed);
            }
        } else {
            if (hdr.reserved != 0) {
                uint32_t prev = m_lastMouseBtnSeq.load(std::memory_order_relaxed);
                if (static_cast<int32_t>(hdr.reserved - prev) <= 0) {
                    continue;
                }
                m_lastMouseBtnSeq.store(hdr.reserved, std::memory_order_relaxed);
            }
        }

        DispatchKvmMouse(ev);
    }
}

void SenderEngine::SendClipboardData(uint32_t kind, uint64_t hash64, const std::vector<uint8_t>& data) {
    if (!m_clipboardEnabled.load() || !m_connected.load() || data.empty() || data.size() > kMaxClipboardBytes) return;
    std::lock_guard<std::mutex> lock(m_controlSendMutex);
    if (!m_controlSock.IsValid()) return;
    ClipboardHeader ch{ kind, hash64, static_cast<uint32_t>(data.size()) };
    std::vector<uint8_t> pkt(sizeof(ch) + data.size());
    std::memcpy(pkt.data(), &ch, sizeof(ch));
    std::memcpy(pkt.data() + sizeof(ch), data.data(), data.size());
    m_controlSock.SendPacket(MsgType::ClipboardSync, pkt.data(), static_cast<uint32_t>(pkt.size()));
}

void SenderEngine::RunStreamWorker(StreamWorker* w) {
    ComScope comScope;
    const std::string slotName = "Worker" + std::to_string(w->streamIndex);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    Logger::Instance().SetThreadBreadcrumb(slotName.c_str(), L"Connecting stream port " + std::to_wstring(w->streamPort));
    Logger::Instance().Info("SND-WRK", L"Starting worker for monitor " + std::to_wstring(w->targetPcMonitor) +
                            L" (" + std::to_wstring(w->width) + L"x" + std::to_wstring(w->height) + L")");

    std::shared_ptr<SessionCrypto> sessionCrypto;
    {
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        sessionCrypto = m_sessionCrypto;
    }
    const CryptoChannel streamCh = (w->streamIndex == 0) ? CryptoChannel::Stream0Tcp : CryptoChannel::Stream1Tcp;
    const CryptoChannel videoUdpCh = (w->streamIndex == 0) ? CryptoChannel::VideoUdp0 : CryptoChannel::VideoUdp1;
    std::vector<uint8_t> encCursorBuf;

    TcpSocket sock;
    bool connected = false;
    for (int attempt = 0; attempt < 10 && !m_stop && !w->stop; ++attempt) {
        if (sock.Connect(w->peerIp, w->streamPort, 1500, &m_stop)) {
            connected = true;
            break;
        }
        SleepInterruptible(150, m_stop);
    }
    if (!connected) {
        Logger::Instance().Error("SND-WRK", L"Failed to connect stream socket on port " + std::to_wstring(w->streamPort));
        Logger::Instance().ClearThreadBreadcrumb(slotName.c_str());
        return;
    }
    // Tight 64KB SNDBUF eliminates kernel TCP queue bloat so Latest-Frame-Wins backpressure works immediately
    sock.TuneLowLatency(64 * 1024, 64 * 1024);
    sock.SetTimeouts(6000, 6000);
    if (sessionCrypto && sessionCrypto->IsValid()) {
        sock.SetCrypto(sessionCrypto, streamCh, true);
    }

    Logger::Instance().SetThreadBreadcrumb(slotName.c_str(), L"DxgiCapture::Init");
    DxgiCapture capture;
    bool capOk = false;
    for (int retry = 0; retry < 5 && !m_stop && !w->stop; ++retry) {
        if (capture.Init(w->adapterIndex, w->outputIndex)) {
            capOk = true;
            break;
        }
        SleepInterruptible(200, m_stop);
    }
    if (!capOk) {
        Logger::Instance().Error("SND-WRK", L"DxgiCapture::Init failed for adapter=" +
                                 std::to_wstring(w->adapterIndex) + L" output=" + std::to_wstring(w->outputIndex));
        Logger::Instance().ClearThreadBreadcrumb(slotName.c_str());
        return;
    }

    if (capture.Width() > 0 && capture.Height() > 0) {
        w->width = capture.Width();
        w->height = capture.Height();
        std::lock_guard<std::mutex> sl(w->statsMutex);
        w->stats.width = w->width;
        w->stats.height = w->height;
    }

    bool isHybridMode = (w->codec == CodecType::Auto);
    CodecType hybridVideoCodec = CodecType::HEVC;
    CodecType activeCodec = isHybridMode ? hybridVideoCodec : w->codec;
    HybridCodecController hybridCtrl;

    LARGE_INTEGER qpcFreqLi{};
    QueryPerformanceFrequency(&qpcFreqLi);
    const int64_t qpcFreq = std::max<int64_t>(1, qpcFreqLi.QuadPart);

    const uint32_t sessionStreams = std::max<uint32_t>(1u, w->sessionStreamCount);
    const uint32_t initRawFps = w->desiredTargetFps.load();
    bool autoFps = (initRawFps == 0);
    uint32_t effFps = ResolveWorkerEffectiveFps(initRawFps, w->refreshHz, sessionStreams);
    uint32_t liveTargetFps = effFps;
    uint32_t rawBitrateSetting = w->desiredBitrateMbps.load();
    bool autoBitrate = (rawBitrateSetting == kBitrateAutoMbps);
    AutoBitratePlan brPlan = ResolveStreamBitratePlan(
        rawBitrateSetting, w->width, w->height, effFps,
        (isHybridMode || activeCodec == CodecType::HEVC || activeCodec == CodecType::HEVC10),
        w->streamIndex, sessionStreams);
    uint32_t minBitrateMbps = brPlan.minMbps;
    uint32_t configBitrateMbps = brPlan.maxMbps;
    uint32_t liveBitrateMbps = brPlan.startMbps;
    LARGE_INTEGER initQpcLi{};
    QueryPerformanceCounter(&initQpcLi);
    int64_t autoBitrateGraceUntilQpc = initQpcLi.QuadPart + qpcFreq * 2;
    w->remoteKeyframeReqCount.store(0, std::memory_order_relaxed);

    auto isVideoCodec = [](CodecType c) {
        return c == CodecType::H264 || c == CodecType::HEVC || c == CodecType::HEVC10;
    };

    auto notifyCodecFallback = [&](CodecType resolvedCodec, uint32_t outBitrateMbps, uint32_t outEffFps) {
        Logger::Instance().Trace("SND-WRK", L"notifyCodecFallback stream=" + std::to_wstring(w->streamIndex) +
                                            L" resolvedCodec=" + std::to_wstring(static_cast<int>(resolvedCodec)));
        w->desiredCodec.store(static_cast<uint8_t>(resolvedCodec));
        HudStreamControlCallback cbCopy;
        {
            std::lock_guard<std::mutex> lk(m_cfgIoMutex);
            cbCopy = m_hudControlCb;
        }
        if (w->streamIndex == 0 && cbCopy) {
            cbCopy(resolvedCodec, w->desiredTargetFps.load(), 0, 0, 0);
        }
        ReconfigureStreamPayload req{};
        req.streamIndex = w->streamIndex;
        req.codec = static_cast<uint8_t>(resolvedCodec);
        req.bitrateMbps = outBitrateMbps;
        req.targetFps = outEffFps;
        std::lock_guard<std::mutex> lock(m_controlSendMutex);
        if (m_controlSock.IsValid()) {
            m_controlSock.SendPacket(MsgType::ReconfigureStream, &req, sizeof(req));
        }
    };

    H264Encoder h264;
    if (isHybridMode) {
        Logger::Instance().SetThreadBreadcrumb(slotName.c_str(), L"H264Encoder::Init Auto-Hybrid");
        if (h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::HEVC)) {
            hybridVideoCodec = CodecType::HEVC;
            activeCodec = CodecType::HEVC;
        } else if (h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::H264)) {
            Logger::Instance().Warn("SND-WRK", L"Auto-Hybrid HEVC init failed; using H.264 for motion.");
            hybridVideoCodec = CodecType::H264;
            activeCodec = CodecType::H264;
        } else {
            Logger::Instance().Warn("SND-WRK", L"Auto-Hybrid video init failed; falling back to DeltaLossless.");
            isHybridMode = false;
            activeCodec = CodecType::DeltaLossless;
            notifyCodecFallback(CodecType::DeltaLossless, liveBitrateMbps, effFps);
        }
        Logger::Instance().ClearThreadBreadcrumb(slotName.c_str());
    } else if (isVideoCodec(activeCodec)) {
        const CodecType requestedCodec = activeCodec;
        Logger::Instance().SetThreadBreadcrumb(slotName.c_str(), L"H264Encoder::Init codec=" + std::to_wstring(static_cast<int>(activeCodec)));
        Logger::Instance().Trace("SND-WRK", L"Calling H264Encoder::Init stream=" + std::to_wstring(w->streamIndex) +
                                            L" codec=" + std::to_wstring(static_cast<int>(activeCodec)));
        if (!h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, activeCodec)) {
            if (activeCodec == CodecType::HEVC10 &&
                h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::HEVC)) {
                Logger::Instance().Warn("SND-WRK", L"HEVC 10-Bit init failed; falling back to 8-bit HEVC.");
                activeCodec = CodecType::HEVC;
            } else if ((activeCodec == CodecType::HEVC || activeCodec == CodecType::HEVC10) &&
                       h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::H264)) {
                Logger::Instance().Warn("SND-WRK", L"HEVC encoder init failed; falling back to H.264.");
                activeCodec = CodecType::H264;
            } else {
                Logger::Instance().Warn("SND-WRK", L"Video encoder init failed; falling back to DeltaLossless.");
                activeCodec = CodecType::DeltaLossless;
            }
            if (activeCodec != requestedCodec) {
                notifyCodecFallback(activeCodec, liveBitrateMbps, effFps);
            }
        }
        Logger::Instance().ClearThreadBreadcrumb(slotName.c_str());
    }

    auto h264Label = [&]() -> std::wstring {
        if (h264.IsAmfActive()) {
            if (activeCodec == CodecType::HEVC10) return L"HEVC 10-Bit (AMF Direct)";
            return (activeCodec == CodecType::HEVC) ? L"HEVC (AMF Direct)" : L"H.264 (AMF Direct)";
        }
        if (activeCodec == CodecType::HEVC10) {
            return h264.IsHardware() ? L"HEVC 10-Bit (GPU)" : L"HEVC 10-Bit (CPU)";
        }
        if (activeCodec == CodecType::HEVC) {
            return h264.IsHardware() ? L"HEVC (GPU)" : L"HEVC (CPU)";
        }
        return h264.IsHardware() ? L"H.264 (GPU)" : L"H.264 (CPU)";
    };

    auto activeLabel = [&]() -> std::wstring {
        if (isHybridMode) {
            if (hybridCtrl.Mode() == HybridActiveMode::Lossless) {
                return L"Auto (Lossless)";
            }
            return (hybridVideoCodec == CodecType::HEVC) ? L"Auto (HEVC)" : L"Auto (H.264)";
        }
        if (isVideoCodec(activeCodec)) {
            return h264Label();
        }
        return L"Delta Lossless";
    };

    DeltaEncoder delta;
    GpuDeltaAnalyzer gpuDelta;
    std::vector<uint8_t> encodedPayload;
    std::vector<uint8_t> cpuBgra;
    std::vector<DeltaRect> pendingDirtyRects;
    std::vector<DeltaMoveRect> pendingMoveRects;
    std::vector<DeltaRect> settleDirtyRects;
    bool pendingImageUpdate = false;
    bool forceFullDirtyRect = false;
    bool deltaNeedsSettle = false;
    bool deltaSettleFull = false;
    bool losslessSettleActive = false;
    uint32_t consecutiveLargeDeltaFrames = 0;
    int64_t lastMotionQpc = 0;
    uint32_t cpuStride = 0;
    uint64_t frameIndex = 0;

    {
        std::lock_guard<std::mutex> sl(w->statsMutex);
        w->stats.configuredBitrateMbps = configBitrateMbps;
        w->stats.liveBitrateMbps = liveBitrateMbps;
        w->stats.autoBitrate = autoBitrate;
        w->stats.autoFps = autoFps;
        w->stats.targetFps = liveTargetFps;
        w->stats.codecName = activeLabel();
        w->stats.hardwareAccelerated = (activeCodec != CodecType::DeltaLossless) ? h264.IsHardware() : false;
    }

    UdpSocket videoUdpSock;
    const bool videoUdpReady = videoUdpSock.Bind(0);
    if (videoUdpReady) {
        videoUdpSock.SetBufferSizes(8 * 1024 * 1024, 256 * 1024);
    }
    const uint16_t peerVideoUdpPort = static_cast<uint16_t>(kPortVideoUdpBase + w->streamIndex);
    UdpVideoFecSender udpFecSender;

    // Decoupled 1-slot Latest-Frame-Wins sender thread (UDP+RS-FEC for <=256KB frames, TCP fallback)
    // + priority cursor-shape queue so capture/encode NEVER blocks on socket sends.
    struct PendingVideoPacket {
        VideoFrameHeader header{};
        std::vector<uint8_t> payload;
        bool isKeyframe = false;
    };
    std::mutex sockSendMutex;
    std::mutex sendQueueMutex;
    std::condition_variable sendQueueCv;
    std::optional<PendingVideoPacket> pendingPacket;
    std::vector<std::vector<uint8_t>> pendingCursorPackets;
    std::atomic<bool> sendQueueOccupied{false};
    bool sendThreadExit = false;
    std::atomic<bool> sendFailed{false};
    std::atomic<bool> inBlockingSend{false};
    std::atomic<uint64_t> sentPacketBytes{0};
    std::atomic<double> latestSendMs{0.0};
    std::atomic<bool> sendMsUpdated{false};
    std::thread asyncSendThread;

    auto startAsyncSendThread = [&]() {
        {
            std::lock_guard<std::mutex> ql(sendQueueMutex);
            pendingCursorPackets.clear();
            pendingPacket.reset();
            sendQueueOccupied.store(false, std::memory_order_release);
            sendThreadExit = false;
        }
        sendFailed.store(false, std::memory_order_release);
        inBlockingSend.store(false, std::memory_order_release);

        asyncSendThread = std::thread([&]() {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            std::vector<std::vector<uint8_t>> udpShards;
            std::vector<uint8_t> encUdpShard;
            std::vector<uint8_t> tcpFrameBuf;
            while (true) {
                std::vector<std::vector<uint8_t>> cursorsToSend;
                std::optional<PendingVideoPacket> pktOpt;
                bool timedOutIdle = false;
                {
                    std::unique_lock<std::mutex> ql(sendQueueMutex);
                    if (!sendQueueCv.wait_for(ql, std::chrono::milliseconds(250), [&]() {
                            return sendThreadExit || !pendingCursorPackets.empty() || pendingPacket.has_value();
                        })) {
                        timedOutIdle = true;
                    }
                    if (sendThreadExit && pendingCursorPackets.empty() && !pendingPacket.has_value()) {
                        break;
                    }
                    if (!pendingCursorPackets.empty()) {
                        cursorsToSend.swap(pendingCursorPackets);
                    }
                    if (pendingPacket.has_value()) {
                        pktOpt = std::move(*pendingPacket);
                        pendingPacket.reset();
                        sendQueueOccupied.store(false, std::memory_order_release);
                    }
                }

                if (timedOutIdle && cursorsToSend.empty() && !pktOpt.has_value()) {
                    if (sock.IsPeerClosed()) {
                        sendFailed.store(true);
                        break;
                    }
                    continue;
                }

                if (!cursorsToSend.empty()) {
                    std::lock_guard<std::mutex> sl(sockSendMutex);
                    inBlockingSend.store(true, std::memory_order_release);
                    for (const auto& cp : cursorsToSend) {
                        if (!sock.SendPacket(MsgType::CursorUpdate, cp.data(), static_cast<uint32_t>(cp.size()))) {
                            sendFailed.store(true);
                            break;
                        }
                    }
                    inBlockingSend.store(false, std::memory_order_release);
                    if (sendFailed.load()) break;
                }

                if (pktOpt.has_value()) {
                    LARGE_INTEGER s0{}, s1{};
                    QueryPerformanceCounter(&s0);
                    bool sentOverUdp = false;
                    size_t wireBytes = 0;

                    if (videoUdpReady && pktOpt->payload.size() <= kUdpVideoMaxPayloadBytes) {
                        size_t parityCnt = 0;
                        const FecRedundancyLevel fecLvl = static_cast<FecRedundancyLevel>(
                            std::min<uint8_t>(2u, m_fecLevel.load(std::memory_order_relaxed)));
                        if (udpFecSender.BuildPackets(w->streamIndex,
                                                      pktOpt->header.frameIndex,
                                                      pktOpt->isKeyframe,
                                                      pktOpt->header,
                                                      pktOpt->payload.data(),
                                                      pktOpt->payload.size(),
                                                      udpShards,
                                                      &parityCnt,
                                                      fecLvl)) {
                            sentOverUdp = true;
                            for (const auto& shard : udpShards) {
                                if (sessionCrypto && sessionCrypto->IsValid()) {
                                    if (!sessionCrypto->EncryptUdpDatagram(
                                            videoUdpCh, true, shard.data(), shard.size(), encUdpShard) ||
                                        !videoUdpSock.SendTo(w->peerIp, peerVideoUdpPort,
                                                             encUdpShard.data(), encUdpShard.size())) {
                                        sentOverUdp = false;
                                        break;
                                    }
                                    wireBytes += encUdpShard.size();
                                } else {
                                    if (!videoUdpSock.SendTo(w->peerIp, peerVideoUdpPort, shard.data(), shard.size())) {
                                        sentOverUdp = false;
                                        break;
                                    }
                                    wireBytes += shard.size();
                                }
                            }
                        }
                    }

                    bool ok = sentOverUdp;
                    if (!ok) {
                        tcpFrameBuf.resize(sizeof(VideoFrameHeader) + pktOpt->payload.size());
                        std::memcpy(tcpFrameBuf.data(), &pktOpt->header, sizeof(VideoFrameHeader));
                        if (!pktOpt->payload.empty()) {
                            std::memcpy(tcpFrameBuf.data() + sizeof(VideoFrameHeader),
                                        pktOpt->payload.data(),
                                        pktOpt->payload.size());
                        }
                        {
                            std::lock_guard<std::mutex> sl(sockSendMutex);
                            inBlockingSend.store(true, std::memory_order_release);
                            ok = sock.SendPacket(MsgType::VideoFrame, tcpFrameBuf.data(), static_cast<uint32_t>(tcpFrameBuf.size()));
                            inBlockingSend.store(false, std::memory_order_release);
                        }
                        wireBytes = tcpFrameBuf.size() + sizeof(PacketHeader);
                    }

                    QueryPerformanceCounter(&s1);
                    if (!ok) {
                        sendFailed.store(true);
                        break;
                    }
                    double ms = static_cast<double>(s1.QuadPart - s0.QuadPart) * 1000.0 / static_cast<double>(qpcFreq);
                    latestSendMs.store(ms, std::memory_order_relaxed);
                    sendMsUpdated.store(true, std::memory_order_release);
                    sentPacketBytes.fetch_add(wireBytes, std::memory_order_relaxed);
                }
            }
        });
    };

    auto stopAsyncSendThread = [&](bool forceCloseSocket) {
        {
            std::lock_guard<std::mutex> ql(sendQueueMutex);
            sendThreadExit = true;
        }
        sendQueueCv.notify_all();
        if (forceCloseSocket || inBlockingSend.load(std::memory_order_acquire)) {
            sock.Close();
        }
        if (asyncSendThread.joinable()) {
            asyncSendThread.join();
        }
    };

    startAsyncSendThread();

    auto queueCursorPacket = [&](std::vector<uint8_t>&& cursorBytes) {
        {
            std::lock_guard<std::mutex> ql(sendQueueMutex);
            if (pendingCursorPackets.size() >= 8) {
                pendingCursorPackets.erase(pendingCursorPackets.begin());
            }
            pendingCursorPackets.push_back(std::move(cursorBytes));
        }
        sendQueueCv.notify_one();
    };

    auto queueVideoPacket = [&](CodecType pktCodec, bool isKeyframe, const std::vector<uint8_t>& payloadBytes) {
        PendingVideoPacket pkt;
        pkt.isKeyframe = isKeyframe;
        pkt.header.monitorIndex = w->targetPcMonitor;
        pkt.header.frameIndex = ++frameIndex;
        pkt.header.timestampUs = NowUs();
        pkt.header.width = capture.Width();
        pkt.header.height = capture.Height();
        pkt.header.codec = static_cast<uint8_t>(pktCodec);
        pkt.header.flags = static_cast<uint8_t>((isKeyframe ? kFrameFlagKeyframe : kFrameFlagNone) |
                                                ((pktCodec == CodecType::HEVC10) ? kFrameFlag10Bit : kFrameFlagNone) |
                                                (isHybridMode ? kFrameFlagHybridMode : kFrameFlagNone));
        pkt.header.dataSize = static_cast<uint32_t>(payloadBytes.size());
        pkt.payload = payloadBytes;

        {
            std::lock_guard<std::mutex> ql(sendQueueMutex);
            if (pendingPacket.has_value()) {
                w->forceKeyframe.store(true);
            }
            pendingPacket = std::move(pkt);
            sendQueueOccupied.store(true, std::memory_order_release);
        }
        sendQueueCv.notify_one();
    };

    auto windowStart = std::chrono::steady_clock::now();
    uint64_t windowFrames = 0;
    double windowEncodeMsSum = 0.0;
    uint64_t windowEncodeCount = 0;
    double windowSendMsSum = 0.0;
    uint64_t windowSendCount = 0;
    bool sentInitialFrame = false;
    uint32_t consecutiveH264Fails = 0;
    uint32_t stallCount = 0;
    uint32_t cleanSendStreak = 0;
    int64_t nextEncodeQpc = 0;
    double smoothedEncMs = 0.0;
    double smoothedSendMs = 0.0;
    JitterEstimator sendJitter;
    uint32_t windowRemoteKeyReqs = 0;

    ID3D11Device* activeD3dDevice = capture.Device();
    auto handleDynamicResizeIfNeeded = [&]() {
        uint32_t cw = capture.Width();
        uint32_t ch = capture.Height();
        RECT curRect = capture.DesktopRect();
        ID3D11Device* curDev = capture.Device();
        if (cw == 0 || ch == 0 || !curDev) {
            return;
        }
        bool rectChanged = (curRect.left != w->desktopRect.left || curRect.top != w->desktopRect.top ||
                            curRect.right != w->desktopRect.right || curRect.bottom != w->desktopRect.bottom);
        if (rectChanged) {
            w->desktopRect = curRect;
            if (m_usingExternalDisplays.load()) {
                std::vector<RECT> updatedRects;
                {
                    std::lock_guard<std::mutex> wl(m_workersMutex);
                    for (const auto& wk : m_workers) {
                        if (wk->desktopRect.right > wk->desktopRect.left &&
                            wk->desktopRect.bottom > wk->desktopRect.top) {
                            updatedRects.push_back(wk->desktopRect);
                        }
                    }
                }
                std::lock_guard<std::mutex> vl(m_virtualRectsMutex);
                m_virtualOutputRects = std::move(updatedRects);
            }
        }
        if (cw == w->width && ch == w->height && curDev == activeD3dDevice) {
            return;
        }
        Logger::Instance().Info("SND-WRK", L"Capture reset/resize: " +
                                std::to_wstring(w->width) + L"x" + std::to_wstring(w->height) +
                                L" -> " + std::to_wstring(cw) + L"x" + std::to_wstring(ch));
        w->width = cw;
        w->height = ch;
        activeD3dDevice = curDev;
        if (autoBitrate) {
            CodecType rateCodec = isHybridMode ? hybridVideoCodec : activeCodec;
            brPlan = ResolveStreamBitratePlan(
                rawBitrateSetting, cw, ch, effFps,
                (isHybridMode || rateCodec == CodecType::HEVC || rateCodec == CodecType::HEVC10),
                w->streamIndex, sessionStreams);
            minBitrateMbps = brPlan.minMbps;
            configBitrateMbps = brPlan.maxMbps;
            liveBitrateMbps = std::clamp(liveBitrateMbps, minBitrateMbps, configBitrateMbps);
        }
        LARGE_INTEGER resQpcLi{};
        QueryPerformanceCounter(&resQpcLi);
        autoBitrateGraceUntilQpc = resQpcLi.QuadPart + qpcFreq * 2;
        liveTargetFps = effFps;
        w->remoteKeyframeReqCount.store(0, std::memory_order_relaxed);
        delta.Reset();
        gpuDelta.Shutdown();
        if (isHybridMode) {
            hybridCtrl.Reset();
            if (h264.Init(capture.Device(), capture.Context(), cw, ch, effFps, liveBitrateMbps, true, hybridVideoCodec)) {
                activeCodec = hybridVideoCodec;
            } else if (hybridVideoCodec == CodecType::HEVC &&
                       h264.Init(capture.Device(), capture.Context(), cw, ch, effFps, liveBitrateMbps, true, CodecType::H264)) {
                hybridVideoCodec = CodecType::H264;
                activeCodec = CodecType::H264;
            } else {
                Logger::Instance().Warn("SND-WRK", L"Auto-Hybrid encoder re-init failed after reset/resize; switching to DeltaLossless.");
                h264.Shutdown();
                isHybridMode = false;
                activeCodec = CodecType::DeltaLossless;
            }
        } else if (isVideoCodec(activeCodec)) {
            if (!h264.Init(capture.Device(), capture.Context(), cw, ch, effFps, liveBitrateMbps, true, activeCodec)) {
                Logger::Instance().Warn("SND-WRK", L"Video encoder re-init failed after reset/resize; switching to DeltaLossless.");
                h264.Shutdown();
                activeCodec = CodecType::DeltaLossless;
            }
        }
        {
            std::lock_guard<std::mutex> sl(w->statsMutex);
            w->stats.width = cw;
            w->stats.height = ch;
            w->stats.configuredBitrateMbps = configBitrateMbps;
            w->stats.liveBitrateMbps = liveBitrateMbps;
            w->stats.autoBitrate = autoBitrate;
            w->stats.autoFps = autoFps;
            w->stats.targetFps = liveTargetFps;
            w->stats.codecName = activeLabel();
            w->stats.hardwareAccelerated = (activeCodec != CodecType::DeltaLossless) ? h264.IsHardware() : false;
        }
        pendingDirtyRects.clear();
        pendingMoveRects.clear();
        settleDirtyRects.clear();
        forceFullDirtyRect = true;
        deltaNeedsSettle = false;
        deltaSettleFull = false;
        consecutiveLargeDeltaFrames = 0;
        losslessSettleActive = false;
        sentInitialFrame = false;
        consecutiveH264Fails = 0;
        nextEncodeQpc = 0;
        smoothedEncMs = 0.0;
        smoothedSendMs = 0.0;
    };

    auto applyLiveReconfigureIfNeeded = [&]() {
        if (!w->reconfigPending.exchange(false)) return;

        CodecType newCodec = static_cast<CodecType>(w->desiredCodec.load());
        const bool wasHybrid = isHybridMode;
        bool newHybrid = (newCodec == CodecType::Auto);
        CodecType resolvedVideoTarget = newHybrid ? CodecType::HEVC : newCodec;

        uint32_t newRawBitrate = w->desiredBitrateMbps.load();
        const uint32_t newRawFps = w->desiredTargetFps.load();
        bool newAutoFps = (newRawFps == 0);
        uint32_t newEffFps = ResolveWorkerEffectiveFps(newRawFps, w->refreshHz, sessionStreams);
        bool newAutoBitrate = (newRawBitrate == kBitrateAutoMbps);
        AutoBitratePlan newPlan = ResolveStreamBitratePlan(
            newRawBitrate, w->width, w->height, newEffFps,
            (resolvedVideoTarget == CodecType::HEVC || resolvedVideoTarget == CodecType::HEVC10),
            w->streamIndex, sessionStreams);

        const bool codecChanged = (newHybrid != wasHybrid) || (!newHybrid && newCodec != activeCodec);
        const bool fpsChanged = (newEffFps != effFps);
        const bool bitrateChanged = (newRawBitrate != rawBitrateSetting ||
                                     newPlan.maxMbps != configBitrateMbps ||
                                     newPlan.startMbps != liveBitrateMbps);

        rawBitrateSetting = newRawBitrate;
        autoBitrate = newAutoBitrate;
        autoFps = newAutoFps;
        brPlan = newPlan;
        minBitrateMbps = brPlan.minMbps;
        configBitrateMbps = brPlan.maxMbps;
        liveBitrateMbps = brPlan.startMbps;
        effFps = newEffFps;
        liveTargetFps = newEffFps;
        stallCount = 0;
        cleanSendStreak = 0;
        w->remoteKeyframeReqCount.store(0, std::memory_order_relaxed);
        LARGE_INTEGER rcQpcLi{};
        QueryPerformanceCounter(&rcQpcLi);
        autoBitrateGraceUntilQpc = rcQpcLi.QuadPart + qpcFreq * 2;
        nextEncodeQpc = 0;
        smoothedEncMs = 0.0;
        smoothedSendMs = 0.0;

        if (codecChanged) {
            if (newHybrid) {
                delta.Reset();
                gpuDelta.Shutdown();
                hybridCtrl.Reset();
                if (h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::HEVC)) {
                    isHybridMode = true;
                    hybridVideoCodec = CodecType::HEVC;
                    activeCodec = CodecType::HEVC;
                } else if (h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::H264)) {
                    isHybridMode = true;
                    hybridVideoCodec = CodecType::H264;
                    activeCodec = CodecType::H264;
                } else {
                    isHybridMode = false;
                    activeCodec = CodecType::DeltaLossless;
                    notifyCodecFallback(CodecType::DeltaLossless, liveBitrateMbps, effFps);
                }
                sentInitialFrame = false;
            } else if (newCodec == CodecType::DeltaLossless) {
                isHybridMode = false;
                h264.Shutdown();
                delta.Reset();
                gpuDelta.Shutdown();
                activeCodec = CodecType::DeltaLossless;
                sentInitialFrame = false;
                pendingDirtyRects.clear();
                pendingMoveRects.clear();
                forceFullDirtyRect = true;
            } else {
                isHybridMode = false;
                delta.Reset();
                gpuDelta.Shutdown();
                Logger::Instance().SetThreadBreadcrumb(slotName.c_str(), L"LiveReconfig H264Encoder::Init codec=" + std::to_wstring(static_cast<int>(newCodec)));
                Logger::Instance().Trace("SND-WRK", L"applyLiveReconfigure stream=" + std::to_wstring(w->streamIndex) +
                                                    L" newCodec=" + std::to_wstring(static_cast<int>(newCodec)) +
                                                    L" mbps=" + std::to_wstring(liveBitrateMbps) +
                                                    L" effFps=" + std::to_wstring(effFps));
                if (h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, newCodec)) {
                    activeCodec = newCodec;
                } else if (newCodec == CodecType::HEVC10 &&
                           h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::HEVC)) {
                    Logger::Instance().Warn("SND-WRK", L"Live switch to HEVC 10-Bit failed; using 8-bit HEVC.");
                    activeCodec = CodecType::HEVC;
                } else if ((newCodec == CodecType::HEVC || newCodec == CodecType::HEVC10) &&
                           h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::H264)) {
                    Logger::Instance().Warn("SND-WRK", L"Live switch to HEVC failed; using H.264.");
                    activeCodec = CodecType::H264;
                } else {
                    Logger::Instance().Warn("SND-WRK", L"Live switch to video codec failed; keeping Delta Lossless.");
                    activeCodec = CodecType::DeltaLossless;
                }
                if (activeCodec != newCodec) {
                    notifyCodecFallback(activeCodec, liveBitrateMbps, effFps);
                }
                Logger::Instance().ClearThreadBreadcrumb(slotName.c_str());
                sentInitialFrame = false;
            }
        } else if (isHybridMode || isVideoCodec(activeCodec)) {
            CodecType encCodec = isHybridMode ? hybridVideoCodec : activeCodec;
            if (fpsChanged) {
                if (!h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, encCodec)) {
                    h264.Shutdown();
                    isHybridMode = false;
                    activeCodec = CodecType::DeltaLossless;
                }
                sentInitialFrame = false;
            } else if (bitrateChanged) {
                h264.SetBitrate(liveBitrateMbps);
            }
        }

        deltaNeedsSettle = false;
        deltaSettleFull = false;
        settleDirtyRects.clear();
        consecutiveLargeDeltaFrames = 0;
        losslessSettleActive = false;

        std::lock_guard<std::mutex> sl(w->statsMutex);
        w->stats.configuredBitrateMbps = configBitrateMbps;
        w->stats.liveBitrateMbps = liveBitrateMbps;
        w->stats.autoBitrate = autoBitrate;
        w->stats.autoFps = autoFps;
        w->stats.targetFps = liveTargetFps;
        w->stats.codecName = activeLabel();
        w->stats.hardwareAccelerated = (activeCodec != CodecType::DeltaLossless) ? h264.IsHardware() : false;
        Logger::Instance().Info("SND-CFG",
            L"Live reconfigure monitor #" + std::to_wstring(w->targetPcMonitor + 1) +
            L": " + w->stats.codecName + L", " +
            (autoBitrate ? (L"Auto(" + std::to_wstring(minBitrateMbps) + L".." + std::to_wstring(configBitrateMbps) + L")")
                         : std::to_wstring(liveBitrateMbps)) +
            L" Mbit/s, " + (autoFps ? (L"Auto(20.." + std::to_wstring(effFps) + L")") : std::to_wstring(effFps)) + L" FPS");
    };

    while (!m_stop && !w->stop) {
        if (sendFailed.load()) {
            stopAsyncSendThread(true);
            Logger::Instance().Warn("SND-WRK",
                L"Stream connection interrupted on port " + std::to_wstring(w->streamPort) +
                L"; reconnecting...");

            bool reconnected = false;
            while (!m_stop && !w->stop) {
                if (sock.Connect(w->peerIp, w->streamPort, 500, &m_stop)) {
                    reconnected = true;
                    break;
                }
                SleepInterruptible(150, m_stop);
            }
            if (!reconnected || m_stop || w->stop) {
                break;
            }

            sock.TuneLowLatency(64 * 1024, 64 * 1024);
            sock.SetTimeouts(6000, 6000);
            if (sessionCrypto && sessionCrypto->IsValid()) {
                sock.SetCrypto(sessionCrypto, streamCh, true);
            }
            w->forceKeyframe.store(true);
            sentInitialFrame = false;
            forceFullDirtyRect = true;
            pendingDirtyRects.clear();
            pendingMoveRects.clear();
            settleDirtyRects.clear();
            deltaNeedsSettle = false;
            deltaSettleFull = false;
            losslessSettleActive = false;
            consecutiveLargeDeltaFrames = 0;
            stallCount = 0;
            cleanSendStreak = 0;
            nextEncodeQpc = 0;
            smoothedEncMs = 0.0;
            smoothedSendMs = 0.0;
            if (isHybridMode) {
                hybridCtrl.Reset();
                delta.Reset();
                gpuDelta.Shutdown();
            } else if (activeCodec == CodecType::DeltaLossless) {
                delta.Reset();
                gpuDelta.Shutdown();
            }
            startAsyncSendThread();
            Logger::Instance().Info("SND-WRK",
                L"Stream reconnected on port " + std::to_wstring(w->streamPort) + L".");
            continue;
        }
        applyLiveReconfigureIfNeeded();

        const uint32_t acqTimeoutMs = std::max<uint32_t>(1u, std::min<uint32_t>(4u, 350u / std::max<uint32_t>(30u, effFps)));
        const bool collectDirty = (activeCodec == CodecType::DeltaLossless) ||
                                  (isHybridMode && hybridCtrl.Mode() == HybridActiveMode::Lossless);

        bool hasNewImage = false;
        std::vector<DeltaRect> dirtyRects;
        std::vector<DeltaMoveRect> moveRects;
        CapturedCursor cursor;
        if (!capture.AcquireFrame(acqTimeoutMs, hasNewImage, dirtyRects, cursor, collectDirty, collectDirty ? &moveRects : nullptr)) {
            if (!capture.IsInitialized()) {
                SleepInterruptible(100, m_stop);
                capture.Init(w->adapterIndex, w->outputIndex);
            }
            if (capture.IsInitialized()) {
                handleDynamicResizeIfNeeded();
            }
            continue;
        }

        handleDynamicResizeIfNeeded();

        // Dispatch cursor updates immediately: position-only over UDP, shape changes non-blocking via asyncSendThread
        if (cursor.updated) {
            CursorUpdateHeader ch{};
            ch.monitorIndex = w->targetPcMonitor;
            ch.visible = cursor.visible ? 1 : 0;
            ch.shapeChanged = cursor.shapeChanged ? 1 : 0;
            ch.shapeType = static_cast<uint8_t>(cursor.shapeType);
            ch.x = cursor.x;
            ch.y = cursor.y;
            ch.shapeWidth = cursor.width;
            ch.shapeHeight = cursor.height;
            ch.shapePitch = cursor.pitch;
            ch.hotX = cursor.hotX;
            ch.hotY = cursor.hotY;
            ch.dataSize = cursor.shapeChanged ? static_cast<uint32_t>(cursor.shapeData.size()) : 0;

            if (!cursor.shapeChanged && m_realtimeUdpSock.IsValid()) {
                struct {
                    PacketHeader hdr;
                    CursorUpdateHeader body;
                } udpCur{};
                udpCur.hdr = MakeHeader(MsgType::CursorUpdate, sizeof(CursorUpdateHeader),
                                        ++m_cursorUdpSeq);
                udpCur.body = ch;
                if (sessionCrypto && sessionCrypto->IsValid()) {
                    if (sessionCrypto->EncryptUdpDatagram(
                            CryptoChannel::RealtimeUdp, true, &udpCur, sizeof(udpCur), encCursorBuf)) {
                        m_realtimeUdpSock.SendTo(w->peerIp, kPortRealtimeUdp,
                                                 encCursorBuf.data(), encCursorBuf.size());
                    }
                } else {
                    m_realtimeUdpSock.SendTo(w->peerIp, kPortRealtimeUdp, &udpCur, sizeof(udpCur));
                }
            } else if (static_cast<size_t>(ch.dataSize) <= kMaxFrameBytes - sizeof(CursorUpdateHeader)) {
                std::vector<uint8_t> cPkt(sizeof(CursorUpdateHeader) + ch.dataSize);
                std::memcpy(cPkt.data(), &ch, sizeof(CursorUpdateHeader));
                if (ch.dataSize > 0) {
                    std::memcpy(cPkt.data() + sizeof(CursorUpdateHeader), cursor.shapeData.data(), ch.dataSize);
                }
                queueCursorPacket(std::move(cPkt));
            }
        }

        LARGE_INTEGER nowQpcLi{};
        QueryPerformanceCounter(&nowQpcLi);
        const int64_t nowQpc = nowQpcLi.QuadPart;

        if (hasNewImage) {
            pendingImageUpdate = true;
            lastMotionQpc = nowQpc;
            losslessSettleActive = false;
            if (collectDirty && !forceFullDirtyRect) {
                if (dirtyRects.empty() && moveRects.empty()) {
                    pendingDirtyRects.clear();
                    pendingMoveRects.clear();
                    forceFullDirtyRect = true;
                } else {
                    if (!dirtyRects.empty()) {
                        pendingDirtyRects.insert(pendingDirtyRects.end(), dirtyRects.begin(), dirtyRects.end());
                        if (pendingDirtyRects.size() > 64) {
                            pendingDirtyRects = DeltaEncoder::MergeAndBoundRects(
                                pendingDirtyRects, capture.Width(), capture.Height(), 32);
                        }
                    }
                    if (!moveRects.empty()) {
                        if (pendingMoveRects.size() + moveRects.size() > 16) {
                            // Too many accumulated moves: coalesce into dirty bounds
                            for (const auto& m : pendingMoveRects) {
                                pendingDirtyRects.push_back(DeltaRect{m.dstX, m.dstY, m.w, m.h});
                            }
                            for (const auto& m : moveRects) {
                                pendingDirtyRects.push_back(DeltaRect{m.dstX, m.dstY, m.w, m.h});
                            }
                            pendingMoveRects.clear();
                            pendingDirtyRects = DeltaEncoder::MergeAndBoundRects(
                                pendingDirtyRects, capture.Width(), capture.Height(), 32);
                        } else {
                            pendingMoveRects.insert(pendingMoveRects.end(), moveRects.begin(), moveRects.end());
                        }
                    }
                }
            }
        }

        // Check async ABR / Auto-Bitrate feedback from latest completed SendPacket
        const uint32_t remoteKeyReqs = w->remoteKeyframeReqCount.exchange(0, std::memory_order_relaxed);
        windowRemoteKeyReqs += remoteKeyReqs;
        if (sendMsUpdated.exchange(false, std::memory_order_acquire)) {
            const double sendMs = latestSendMs.load(std::memory_order_relaxed);
            sendJitter.Update(static_cast<double>(NowUs()) / 1000.0, 0.0);
            windowSendMsSum += sendMs;
            ++windowSendCount;
            smoothedSendMs = (smoothedSendMs <= 0.0) ? sendMs : (smoothedSendMs * 0.75 + sendMs * 0.25);

            if (isVideoCodec(activeCodec)) {
                // Quality-first ABR: never slash bitrate because of GPU encode time (20-25 ms on dual monitors)!
                // Variable FPS (20..effFps) absorbs GPU load while bitrate stays high for razor-sharp text & edges.
                const double dynBudgetMs = 1000.0 / static_cast<double>(std::max<uint32_t>(kMinDynamicFps, liveTargetFps));
                const double stallThreshMs = std::max<double>(18.0, dynBudgetMs * 0.90);
                const double upSendThreshMs = autoBitrate
                    ? std::max<double>(6.0, dynBudgetMs * 0.45)
                    : 8.0;
                const bool pastGrace = (nowQpc >= autoBitrateGraceUntilQpc);

                if (autoBitrate && pastGrace && remoteKeyReqs > 0 && liveBitrateMbps > minBitrateMbps) {
                    cleanSendStreak = 0;
                    stallCount = 0;
                    uint32_t newBr = std::max<uint32_t>(minBitrateMbps, (liveBitrateMbps * 90u) / 100u);
                    if (newBr == liveBitrateMbps && liveBitrateMbps > minBitrateMbps) newBr = liveBitrateMbps - 1u;
                    if (newBr < liveBitrateMbps && h264.SetBitrate(newBr)) {
                        liveBitrateMbps = newBr;
                        std::lock_guard<std::mutex> sl(w->statsMutex);
                        w->stats.liveBitrateMbps = liveBitrateMbps;
                        Logger::Instance().Info("SND-ABR",
                            L"Auto-Bitrate: packet loss / keyframe req -> " + std::to_wstring(liveBitrateMbps) + L" Mbit/s");
                    }
                } else if (sendMs > stallThreshMs) {
                    cleanSendStreak = 0;
                    if (++stallCount >= 3 && liveBitrateMbps > minBitrateMbps) {
                        stallCount = 0;
                        uint32_t newBr = std::max<uint32_t>(minBitrateMbps, (liveBitrateMbps * 85u) / 100u);
                        if (newBr < liveBitrateMbps && h264.SetBitrate(newBr)) {
                            liveBitrateMbps = newBr;
                            std::lock_guard<std::mutex> sl(w->statsMutex);
                            w->stats.liveBitrateMbps = liveBitrateMbps;
                            Logger::Instance().Warn("SND-ABR",
                                L"Send stall (" + std::to_wstring(static_cast<int>(sendMs)) +
                                L" ms) -> reduced bitrate to " + std::to_wstring(liveBitrateMbps) + L" Mbit/s");
                        }
                    }
                } else {
                    stallCount = 0;
                    if (sendMs < upSendThreshMs && liveBitrateMbps < configBitrateMbps) {
                        const uint32_t neededCleanFrames = autoBitrate ? std::max<uint32_t>(30u, liveTargetFps) : (effFps * 2u);
                        if (++cleanSendStreak >= neededCleanFrames) {
                            cleanSendStreak = 0;
                            uint32_t step = autoBitrate
                                ? std::clamp<uint32_t>((configBitrateMbps - liveBitrateMbps) / 4u, 5u, 15u)
                                : std::max<uint32_t>(5u, configBitrateMbps / 8u);
                            uint32_t newBr = std::min<uint32_t>(configBitrateMbps, liveBitrateMbps + step);
                            if (newBr > liveBitrateMbps && h264.SetBitrate(newBr)) {
                                liveBitrateMbps = newBr;
                                std::lock_guard<std::mutex> sl(w->statsMutex);
                                w->stats.liveBitrateMbps = liveBitrateMbps;
                                Logger::Instance().Info("SND-ABR",
                                    (autoBitrate ? L"Auto-Bitrate: headroom -> raised to "
                                                 : L"Network recovered -> raised bitrate to ") +
                                    std::to_wstring(liveBitrateMbps) + L" Mbit/s");
                            }
                        }
                    } else if (sendMs >= upSendThreshMs) {
                        cleanSendStreak = 0;
                    }
                }
            }
        }

        const bool socketReady = !sendQueueOccupied.load(std::memory_order_acquire);
        const bool hasKeyReq = w->forceKeyframe.load(std::memory_order_acquire) || !sentInitialFrame;
        const bool dueForEncode = (nextEncodeQpc == 0 || nowQpc >= nextEncodeQpc);

        if (socketReady && ((pendingImageUpdate && dueForEncode) || hasKeyReq)) {
            const bool needKey = w->forceKeyframe.exchange(false) || !sentInitialFrame;

            encodedPayload.clear();
            bool isKeyframe = false;
            bool encodeOk = false;
            bool gpuReportedIdle = false;
            CodecType encodedCodec = activeCodec;

            LARGE_INTEGER encStartLi{}, encEndLi{};
            QueryPerformanceCounter(&encStartLi);

            if (isHybridMode) {
                if (capture.Device() && capture.Context() &&
                    (!gpuDelta.IsInitialized() || gpuDelta.Width() != capture.Width() || gpuDelta.Height() != capture.Height())) {
                    gpuDelta.Init(capture.Device(), capture.Context(), capture.Width(), capture.Height());
                }
                if (!sentInitialFrame) {
                    hybridCtrl.Reset();
                }

                const HybridActiveMode prevMode = hybridCtrl.Mode();
                uint32_t changedTiles = 1;
                uint32_t totalTiles = std::max<uint32_t>(
                    1u, ((capture.Width() + 63u) / 64u) * ((capture.Height() + 63u) / 64u));
                if (gpuDelta.IsInitialized() && capture.FrameTexture()) {
                    gpuDelta.AnalyzeChangedTiles(capture.FrameTexture(),
                                                 changedTiles,
                                                 totalTiles,
                                                 prevMode == HybridActiveMode::Video);
                }

                const uint32_t reportChanged = (!sentInitialFrame || needKey) ? totalTiles : changedTiles;
                HybridDecision hdec = hybridCtrl.Update(GetTickCount64(), true, reportChanged, totalTiles);
                if (hdec.switchedToLossless) {
                    delta.Reset();
                    forceFullDirtyRect = true;
                } else if (hdec.switchedToVideo) {
                    if (gpuDelta.IsInitialized() && capture.FrameTexture()) {
                        gpuDelta.SyncPrevTexture(capture.FrameTexture());
                    }
                    h264.RequestKeyframe();
                }

                if (hdec.switchedToLossless || hdec.switchedToVideo) {
                    std::lock_guard<std::mutex> sl(w->statsMutex);
                    w->stats.codecName = activeLabel();
                    w->stats.hardwareAccelerated = (hdec.mode == HybridActiveMode::Video) ? h264.IsHardware() : false;
                }

                if (hdec.mode == HybridActiveMode::Video) {
                    activeCodec = hybridVideoCodec;
                    encodedCodec = hybridVideoCodec;
                    if (!hdec.switchedToVideo && !needKey && sentInitialFrame && changedTiles == 0) {
                        gpuReportedIdle = true;
                        pendingImageUpdate = false;
                        pendingDirtyRects.clear();
                        pendingMoveRects.clear();
                        forceFullDirtyRect = false;
                    } else {
                        if (needKey) {
                            if (gpuDelta.IsInitialized() && capture.FrameTexture()) {
                                gpuDelta.SyncPrevTexture(capture.FrameTexture());
                            }
                            h264.RequestKeyframe();
                        }
                        encodeOk = h264.EncodeTexture(capture.FrameTexture(), NowUs(), encodedPayload, isKeyframe);
                        if (!encodeOk && !sentInitialFrame && !h264.WasLastCallWarmup()) {
                            const uint32_t failThreshold = 4u;
                            if (++consecutiveH264Fails >= failThreshold) {
                                if (hybridVideoCodec == CodecType::HEVC &&
                                    h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::H264)) {
                                    hybridVideoCodec = CodecType::H264;
                                    activeCodec = CodecType::H264;
                                    encodedCodec = CodecType::H264;
                                    consecutiveH264Fails = 0;
                                    h264.RequestKeyframe();
                                    encodeOk = h264.EncodeTexture(capture.FrameTexture(), NowUs(), encodedPayload, isKeyframe);
                                } else {
                                    isHybridMode = false;
                                    activeCodec = CodecType::DeltaLossless;
                                    encodedCodec = CodecType::DeltaLossless;
                                    notifyCodecFallback(CodecType::DeltaLossless, liveBitrateMbps, effFps);
                                }
                                std::lock_guard<std::mutex> sl(w->statsMutex);
                                w->stats.codecName = activeLabel();
                                w->stats.hardwareAccelerated = isHybridMode ? h264.IsHardware() : false;
                            }
                        } else if (encodeOk) {
                            consecutiveH264Fails = 0;
                        }
                    }
                } else {
                    activeCodec = CodecType::DeltaLossless;
                    encodedCodec = CodecType::DeltaLossless;
                    const bool forceKey = forceFullDirtyRect || needKey || hdec.switchedToLossless;
                    if (!forceKey && sentInitialFrame && changedTiles == 0) {
                        gpuReportedIdle = true;
                        pendingImageUpdate = false;
                        pendingDirtyRects.clear();
                        pendingMoveRects.clear();
                        forceFullDirtyRect = false;
                    } else {
                        std::vector<DeltaRect> gpuDirtyRects;
                        bool usedGpuAnalyzer = false;
                        if (!forceKey && pendingMoveRects.empty() && gpuDelta.IsInitialized() && capture.FrameTexture()) {
                            usedGpuAnalyzer = gpuDelta.AnalyzeDirty(capture.FrameTexture(), false, gpuDirtyRects, cpuBgra, cpuStride);
                        }
                        if (usedGpuAnalyzer) {
                            if (gpuDirtyRects.empty()) {
                                gpuReportedIdle = true;
                                pendingImageUpdate = false;
                                pendingDirtyRects.clear();
                                pendingMoveRects.clear();
                                forceFullDirtyRect = false;
                            } else {
                                bool usedFastMotion = false;
                                encodeOk = delta.Encode(cpuBgra.data(), capture.Width(), capture.Height(),
                                                        cpuStride, gpuDirtyRects, false, encodedPayload, isKeyframe,
                                                        {}, /*allowFastMotion=*/false, &usedFastMotion);
                            }
                        } else {
                            bool copied = false;
                            std::vector<DeltaRect> copyHints;
                            if (!forceKey && !pendingDirtyRects.empty()) {
                                copyHints = DeltaEncoder::MergeAndBoundRects(pendingDirtyRects, capture.Width(), capture.Height(), 32);
                                copied = capture.CopyFrameToCpuRegions(cpuBgra, cpuStride, copyHints);
                            } else {
                                copied = capture.CopyFrameToCpu(cpuBgra, cpuStride, nullptr);
                            }
                            if (copied) {
                                if (gpuDelta.IsInitialized() && capture.FrameTexture()) {
                                    gpuDelta.SyncPrevTexture(capture.FrameTexture());
                                }
                                bool usedFastMotion = false;
                                encodeOk = delta.Encode(cpuBgra.data(), capture.Width(), capture.Height(),
                                                        cpuStride, copyHints, forceKey, encodedPayload, isKeyframe,
                                                        {}, /*allowFastMotion=*/false, &usedFastMotion);
                            }
                        }
                        losslessSettleActive = encodeOk;
                    }
                }
            } else {
                if (isVideoCodec(activeCodec)) {
                    // Zero-Encode Idle-Skip: run the lightweight 64x64 GPU tile diff shader (~3.6 KB readback)
                    // so static desktop frames skip AMF/MFT encoding and Wi-Fi transmission completely!
                    if (capture.Device() && capture.Context() &&
                        (!gpuDelta.IsInitialized() || gpuDelta.Width() != capture.Width() || gpuDelta.Height() != capture.Height())) {
                        gpuDelta.Init(capture.Device(), capture.Context(), capture.Width(), capture.Height());
                    }
                    if (gpuDelta.IsInitialized() && capture.FrameTexture()) {
                        if (!needKey && sentInitialFrame) {
                            if (!gpuDelta.HasAnyChange(capture.FrameTexture())) {
                                gpuReportedIdle = true;
                                pendingImageUpdate = false;
                                pendingDirtyRects.clear();
                                pendingMoveRects.clear();
                                forceFullDirtyRect = false;
                            }
                        } else {
                            gpuDelta.SyncPrevTexture(capture.FrameTexture());
                        }
                    }

                    if (!gpuReportedIdle) {
                        if (needKey) h264.RequestKeyframe();
                        encodeOk = h264.EncodeTexture(capture.FrameTexture(), NowUs(), encodedPayload, isKeyframe);
                        if (!encodeOk && !sentInitialFrame && !h264.WasLastCallWarmup()) {
                            const uint32_t failThreshold = (activeCodec == CodecType::HEVC10) ? 1u : 4u;
                            if (++consecutiveH264Fails >= failThreshold) {
                                const CodecType prevCodec = activeCodec;
                                if (h264.IsHardware()) {
                                    Logger::Instance().Warn("SND-WRK", L"GPU video encode failed at runtime; trying fallback encoder.");
                                    if (activeCodec == CodecType::HEVC10 &&
                                        h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::HEVC)) {
                                        activeCodec = CodecType::HEVC;
                                        {
                                            std::lock_guard<std::mutex> sl(w->statsMutex);
                                            w->stats.codecName = h264Label();
                                            w->stats.hardwareAccelerated = h264.IsHardware();
                                        }
                                        consecutiveH264Fails = 0;
                                    } else if ((activeCodec == CodecType::HEVC || activeCodec == CodecType::HEVC10) &&
                                               h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, true, CodecType::H264)) {
                                        activeCodec = CodecType::H264;
                                        {
                                            std::lock_guard<std::mutex> sl(w->statsMutex);
                                            w->stats.codecName = h264Label();
                                            w->stats.hardwareAccelerated = h264.IsHardware();
                                        }
                                        consecutiveH264Fails = 0;
                                    } else if (h264.Init(capture.Device(), capture.Context(), w->width, w->height, effFps, liveBitrateMbps, false, activeCodec)) {
                                        std::lock_guard<std::mutex> sl(w->statsMutex);
                                        w->stats.codecName = h264Label();
                                        w->stats.hardwareAccelerated = false;
                                        consecutiveH264Fails = 0;
                                    } else {
                                        activeCodec = CodecType::DeltaLossless;
                                        std::lock_guard<std::mutex> sl(w->statsMutex);
                                        w->stats.codecName = L"Delta Lossless";
                                        w->stats.hardwareAccelerated = false;
                                    }
                                } else {
                                    Logger::Instance().Warn("SND-WRK", L"Video encode failed at runtime; switching to Delta Lossless.");
                                    activeCodec = CodecType::DeltaLossless;
                                    std::lock_guard<std::mutex> sl(w->statsMutex);
                                    w->stats.codecName = L"Delta Lossless";
                                    w->stats.hardwareAccelerated = false;
                                }
                                if (activeCodec != prevCodec) {
                                    notifyCodecFallback(activeCodec, liveBitrateMbps, effFps);
                                    if (activeCodec != CodecType::DeltaLossless) {
                                        h264.RequestKeyframe();
                                        encodeOk = h264.EncodeTexture(capture.FrameTexture(), NowUs(), encodedPayload, isKeyframe);
                                    }
                                }
                            }
                        } else if (encodeOk) {
                            consecutiveH264Fails = 0;
                        }
                    }
                }

                if (activeCodec == CodecType::DeltaLossless) {
                    encodedCodec = CodecType::DeltaLossless;
                    if (capture.Device() && capture.Context() &&
                        (!gpuDelta.IsInitialized() || gpuDelta.Width() != capture.Width() || gpuDelta.Height() != capture.Height())) {
                        gpuDelta.Init(capture.Device(), capture.Context(), capture.Width(), capture.Height());
                    }

                    std::vector<DeltaRect> gpuDirtyRects;
                    bool usedGpuAnalyzer = false;
                    if (!forceFullDirtyRect && !needKey && pendingMoveRects.empty() &&
                        gpuDelta.IsInitialized() && capture.FrameTexture()) {
                        usedGpuAnalyzer = gpuDelta.AnalyzeDirty(capture.FrameTexture(), false, gpuDirtyRects, cpuBgra, cpuStride);
                    }

                    if (usedGpuAnalyzer) {
                        if (gpuDirtyRects.empty()) {
                            gpuReportedIdle = true;
                            pendingImageUpdate = false;
                            pendingDirtyRects.clear();
                            pendingMoveRects.clear();
                            forceFullDirtyRect = false;
                        } else {
                            // Keep Delta Lossless strictly 100% lossless (no 2x2 subsampling) so text stays
                            // razor-sharp even while scrolling webpages; DLT3 QOI handles large dirty areas fast.
                            bool usedFastMotion = false;
                            encodeOk = delta.Encode(cpuBgra.data(), capture.Width(), capture.Height(),
                                                    cpuStride, gpuDirtyRects, false, encodedPayload, isKeyframe,
                                                    {}, /*allowFastMotion=*/false, &usedFastMotion);
                        }
                    } else {
                        std::vector<DeltaRect> mergedHints;
                        std::vector<DeltaRect> copyRegions;

                        if (!forceFullDirtyRect && !needKey && (!pendingDirtyRects.empty() || !pendingMoveRects.empty())) {
                            mergedHints = DeltaEncoder::MergeAndBoundRects(
                                pendingDirtyRects, capture.Width(), capture.Height(), 32);
                            copyRegions = mergedHints;
                            for (const auto& m : pendingMoveRects) {
                                copyRegions.push_back(DeltaRect{m.dstX, m.dstY, m.w, m.h});
                            }
                        }

                        const bool copied = (!forceFullDirtyRect && !needKey && !copyRegions.empty())
                                                ? capture.CopyFrameToCpuRegions(cpuBgra, cpuStride, copyRegions)
                                                : capture.CopyFrameToCpu(cpuBgra, cpuStride, nullptr);

                        if (copied) {
                            if (gpuDelta.IsInitialized() && capture.FrameTexture()) {
                                gpuDelta.SyncPrevTexture(capture.FrameTexture());
                            }
                            const std::vector<DeltaRect> emptyHints;
                            const auto& hints = (forceFullDirtyRect || needKey) ? emptyHints : mergedHints;
                            bool usedFastMotion = false;
                            encodeOk = delta.Encode(cpuBgra.data(), capture.Width(), capture.Height(),
                                                    cpuStride, hints, needKey, encodedPayload, isKeyframe,
                                                    (forceFullDirtyRect || needKey) ? std::vector<DeltaMoveRect>{} : pendingMoveRects,
                                                    /*allowFastMotion=*/false, &usedFastMotion);
                        }
                    }
                }
            }

            if (!gpuReportedIdle) {
                QueryPerformanceCounter(&encEndLi);
                double encMs = static_cast<double>(encEndLi.QuadPart - encStartLi.QuadPart) * 1000.0 / static_cast<double>(qpcFreq);
                windowEncodeMsSum += encMs;
                ++windowEncodeCount;
                smoothedEncMs = (smoothedEncMs <= 0.0) ? encMs : (smoothedEncMs * 0.75 + encMs * 0.25);

                if (autoFps) {
                    liveTargetFps = ResolveDynamicTargetFps(effFps, smoothedEncMs, smoothedSendMs);
                } else {
                    liveTargetFps = effFps;
                }

                // Phase-locked adaptive pacing with a hard >= 20 FPS floor so frame cadence stays smooth
                const int64_t intervalQpc = std::max<int64_t>(1, (qpcFreq * 97) / (static_cast<int64_t>(liveTargetFps) * 100));
                const double maxStepMs = 1000.0 / static_cast<double>(kMinDynamicFps);
                const double pacingMs = std::min(maxStepMs, std::max(smoothedEncMs, smoothedSendMs) * 1.03);
                const int64_t workPaceQpc = static_cast<int64_t>((pacingMs * static_cast<double>(qpcFreq)) / 1000.0);
                nextEncodeQpc = AdvancePhaseLockedPacingQpc(nextEncodeQpc, nowQpc, intervalQpc, workPaceQpc);
            }

            if (encodeOk && !encodedPayload.empty()) {
                if (encodedPayload.size() <= kMaxFrameBytes - sizeof(VideoFrameHeader)) {
                    queueVideoPacket(encodedCodec, isKeyframe, encodedPayload);
                    sentInitialFrame = true;
                    pendingImageUpdate = false;
                    pendingDirtyRects.clear();
                    pendingMoveRects.clear();
                    forceFullDirtyRect = false;
                    ++windowFrames;
                } else {
                    w->forceKeyframe.store(true);
                    if (encodedCodec == CodecType::DeltaLossless) {
                        delta.Reset();
                        gpuDelta.Shutdown();
                    }
                }
            }
        } else if (socketReady && sentInitialFrame && !pendingImageUpdate) {
            // Auto-Hybrid idle settle: upgrade still Video frame to pixel-perfect DLT3 Lossless after 220 ms
            if (isHybridMode && hybridCtrl.Mode() == HybridActiveMode::Video && capture.FrameTexture()) {
                const uint32_t totalTiles = std::max<uint32_t>(
                    1u, ((capture.Width() + 63u) / 64u) * ((capture.Height() + 63u) / 64u));
                HybridDecision hdec = hybridCtrl.Update(GetTickCount64(), false, 0, totalTiles);
                if (hdec.switchedToLossless) {
                    if (capture.Device() && capture.Context() &&
                        (!gpuDelta.IsInitialized() || gpuDelta.Width() != capture.Width() || gpuDelta.Height() != capture.Height())) {
                        gpuDelta.Init(capture.Device(), capture.Context(), capture.Width(), capture.Height());
                    }
                    std::vector<DeltaRect> settleRects;
                    bool copied = capture.CopyFrameToCpu(cpuBgra, cpuStride, nullptr);
                    if (copied) {
                        if (gpuDelta.IsInitialized()) {
                            gpuDelta.SyncPrevTexture(capture.FrameTexture());
                        }
                        delta.Reset();
                        encodedPayload.clear();
                        bool isKeyframe = false;
                        bool usedFastMotion = false;
                        if (delta.Encode(cpuBgra.data(), capture.Width(), capture.Height(),
                                         cpuStride, settleRects, true, encodedPayload, isKeyframe,
                                         {}, /*allowFastMotion=*/false, &usedFastMotion) &&
                            !encodedPayload.empty() &&
                            encodedPayload.size() <= kMaxFrameBytes - sizeof(VideoFrameHeader)) {
                            queueVideoPacket(CodecType::DeltaLossless, isKeyframe, encodedPayload);
                            activeCodec = CodecType::DeltaLossless;
                            losslessSettleActive = true;
                            ++windowFrames;
                            std::lock_guard<std::mutex> sl(w->statsMutex);
                            w->stats.codecName = activeLabel();
                            w->stats.hardwareAccelerated = false;
                        }
                    }
                }
            }

            // Lossless Settle pass after brief stillness following fast-motion 2x2 compression (DeltaLossless)
            const int64_t settleDelayQpc = (qpcFreq * 120) / 1000;
            const bool dueSettle = (lastMotionQpc > 0 && (nowQpc - lastMotionQpc) >= settleDelayQpc);

            if (dueSettle && activeCodec == CodecType::DeltaLossless && deltaNeedsSettle) {
                const bool usePartialSettle = (!deltaSettleFull && !settleDirtyRects.empty());
                const bool copied = usePartialSettle
                                        ? capture.CopyFrameToCpuRegions(cpuBgra, cpuStride, settleDirtyRects)
                                        : capture.CopyFrameToCpu(cpuBgra, cpuStride, nullptr);
                if (copied) {
                    encodedPayload.clear();
                    bool isKeyframe = false;
                    bool usedFastMotion = false;
                    const std::vector<DeltaRect> emptyHints;
                    const auto& settleHints = usePartialSettle ? settleDirtyRects : emptyHints;
                    if (delta.Encode(cpuBgra.data(), capture.Width(), capture.Height(),
                                     cpuStride, settleHints, false, encodedPayload, isKeyframe,
                                     {}, /*allowFastMotion=*/false, &usedFastMotion) &&
                        !encodedPayload.empty() &&
                        encodedPayload.size() <= kMaxFrameBytes - sizeof(VideoFrameHeader)) {
                        queueVideoPacket(CodecType::DeltaLossless, isKeyframe, encodedPayload);
                        losslessSettleActive = true;
                        ++windowFrames;
                    }
                }
                deltaNeedsSettle = false;
                deltaSettleFull = false;
                settleDirtyRects.clear();
                consecutiveLargeDeltaFrames = 0;
            }
        }

        auto now = std::chrono::steady_clock::now();
        double elapsedSec = std::chrono::duration<double>(now - windowStart).count();
        if (elapsedSec >= 0.5) {
            const uint64_t bytesInWin = sentPacketBytes.exchange(0, std::memory_order_relaxed);
            std::lock_guard<std::mutex> sl(w->statsMutex);
            w->stats.fps = static_cast<double>(windowFrames) / elapsedSec;
            w->stats.mbps = (static_cast<double>(bytesInWin) * 8.0) / (elapsedSec * 1000000.0);
            w->stats.framesSent = frameIndex;
            w->stats.configuredBitrateMbps = configBitrateMbps;
            w->stats.liveBitrateMbps = liveBitrateMbps;
            w->stats.autoBitrate = autoBitrate;
            w->stats.autoFps = autoFps;
            w->stats.targetFps = liveTargetFps;
            w->stats.avgEncodeMs = windowEncodeCount > 0 ? (windowEncodeMsSum / static_cast<double>(windowEncodeCount)) : 0.0;
            w->stats.avgSendMs = windowSendCount > 0 ? (windowSendMsSum / static_cast<double>(windowSendCount)) : 0.0;
            w->stats.losslessSettleActive = losslessSettleActive;
            w->stats.networkJitterMs = sendJitter.JitterMs();
            w->stats.networkQuality = static_cast<uint8_t>(ComputeNetworkQuality(
                sendJitter.JitterMs(),
                static_cast<uint64_t>(windowRemoteKeyReqs) * 4ULL,
                (windowRemoteKeyReqs >= 2) ? 1ULL : 0ULL));
            windowStart = now;
            windowFrames = 0;
            windowEncodeMsSum = 0.0;
            windowEncodeCount = 0;
            windowSendMsSum = 0.0;
            windowSendCount = 0;
            windowRemoteKeyReqs = 0;
        }
    }

    const bool hadSendFailure = sendFailed.load();
    Logger::Instance().Trace("SND-WRK", L"Worker loop exited stream=" + std::to_wstring(w->streamIndex) +
                                        L" hadSendFailure=" + (hadSendFailure ? L"true" : L"false"));
    Logger::Instance().SetThreadBreadcrumb(slotName.c_str(), L"stopAsyncSendThread");
    stopAsyncSendThread(hadSendFailure);

    if (sock.IsValid() && !hadSendFailure) {
        std::lock_guard<std::mutex> sl(sockSendMutex);
        sock.SetTimeouts(300, 300);
        sock.SendPacket(MsgType::StreamEnd, nullptr, 0);
    }
    sock.Close();
    videoUdpSock.Close();
    gpuDelta.Shutdown();
    capture.Shutdown();
    Logger::Instance().SetThreadBreadcrumb(slotName.c_str(), L"h264.Shutdown");
    h264.Shutdown();
    Logger::Instance().ClearThreadBreadcrumb(slotName.c_str());
    Logger::Instance().Trace("SND-WRK", L"Worker exited cleanly stream=" + std::to_wstring(w->streamIndex));
}

void SenderEngine::SignalStop() {
    Logger::Instance().Trace("SND-ENG", L"SignalStop() called");
    m_abortRequested = true;
    m_preserveVirtualDisplaysOnStop = false;
    m_stop = true;
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (auto& w : m_workers) {
        w->stop = true;
    }
}

void SenderEngine::Disconnect() {
    Logger::Instance().Trace("SND-ENG", L"Disconnect() called");
    SignalStop();
    std::lock_guard<std::mutex> lifeLock(m_lifecycleMutex);
    DisconnectInternal(false);
}

void SenderEngine::CleanupSessionResources(bool preserveVirtualDisplays) {
    Logger::Instance().SetThreadBreadcrumb("Cleanup", L"Acquiring cleanupMutex");
    Logger::Instance().Trace("SND-CLN", L"CleanupSessionResources begin preserveVdd=" +
                                        std::wstring(preserveVirtualDisplays ? L"true" : L"false"));
    std::lock_guard<std::mutex> cleanLock(m_cleanupMutex);
    Logger::Instance().SetThreadBreadcrumb("Cleanup", L"Stopping Audio/Clipboard/FileTransfer/Sockets");
    m_audioSender.Stop();
    m_clipboard.Stop();
    m_fileTransfer.Stop();
    m_fileTransfer.SetMaxSendBytesPerSec(0);
    {
        std::lock_guard<std::mutex> cm(m_cryptoMutex);
        m_sessionCrypto.reset();
    }
    {
        std::lock_guard<std::mutex> fm(m_fecMutex);
        m_adaptiveFec.Reset();
    }
    m_fecLevel.store(static_cast<uint8_t>(FecRedundancyLevel::Normal), std::memory_order_relaxed);
    m_fileQosLimitBps.store(0, std::memory_order_relaxed);
    m_controlSock.Close();
    m_realtimeUdpSock.Close();
    if (m_realtimeUdpThread.joinable()) {
        Logger::Instance().SetThreadBreadcrumb("Cleanup", L"Joining realtimeUdpThread");
        if (m_realtimeUdpThread.get_id() == std::this_thread::get_id()) {
            m_realtimeUdpThread.detach();
        } else {
            m_realtimeUdpThread.join();
        }
    }

    std::vector<std::unique_ptr<StreamWorker>> toJoin;
    {
        std::lock_guard<std::mutex> wl(m_workersMutex);
        for (auto& w : m_workers) {
            w->stop = true;
        }
        toJoin.swap(m_workers);
    }
    for (auto& w : toJoin) {
        Logger::Instance().SetThreadBreadcrumb("Cleanup", L"Joining StreamWorker stream=" + std::to_wstring(w->streamIndex));
        Logger::Instance().Trace("SND-CLN", L"Joining StreamWorker " + std::to_wstring(w->streamIndex));
        if (w->thread.joinable()) w->thread.join();
        Logger::Instance().Trace("SND-CLN", L"Joined StreamWorker " + std::to_wstring(w->streamIndex));
    }

    if (!preserveVirtualDisplays) {
        m_usingExternalDisplays = false;
        {
            std::lock_guard<std::mutex> vl(m_virtualRectsMutex);
            m_virtualOutputRects.clear();
        }

        if (m_createdVirtualDisplays.exchange(false)) {
            Logger::Instance().SetThreadBreadcrumb("Cleanup", L"VirtualDisplayCtl::ClearMonitors");
            Logger::Instance().Trace("SND-CLN", L"Clearing virtual displays via driver");
            VirtualDisplayCtl::ClearMonitors();
        }
    }
    Logger::Instance().ClearThreadBreadcrumb("Cleanup");
    Logger::Instance().Trace("SND-CLN", L"CleanupSessionResources done");
}

void SenderEngine::DisconnectInternal(bool preserveVirtualDisplays) {
    Logger::Instance().SetThreadBreadcrumb("Disconnect", L"Stopping session");
    Logger::Instance().Trace("SND-DSC", L"DisconnectInternal begin preserveVdd=" +
                                        std::wstring(preserveVirtualDisplays ? L"true" : L"false"));
    m_disconnecting = true;
    m_stop = true;
    if (!preserveVirtualDisplays) {
        m_connected = false;
    }
    m_connecting = false;

    if (m_controlSock.IsValid()) {
        {
            std::lock_guard<std::mutex> lock(m_controlSendMutex);
            m_controlSock.SendPacket(MsgType::StopSession, nullptr, 0);
        }
        m_controlSock.Close();
    }

    // Wait for ControlLoop to exit cleanly before CleanupSessionResources runs
    // (ControlLoop calls CleanupSessionResources itself; CleanupSessionResources is mutex-serialized
    // and ClipboardSync/FileTransfer Stop() are thread-safe, so there is no double-join race).
    std::thread ctrlToJoin;
    if (m_controlThread.joinable()) {
        ctrlToJoin = std::move(m_controlThread);
    }
    if (ctrlToJoin.joinable()) {
        Logger::Instance().SetThreadBreadcrumb("Disconnect", L"Joining ControlThread");
        if (ctrlToJoin.get_id() == std::this_thread::get_id()) {
            ctrlToJoin.detach();
        } else {
            ctrlToJoin.join();
        }
    }

    Logger::Instance().SetThreadBreadcrumb("Disconnect", L"CleanupSessionResources");
    CleanupSessionResources(preserveVirtualDisplays);
    m_disconnecting = false;
    Logger::Instance().ClearThreadBreadcrumb("Disconnect");
    Logger::Instance().Trace("SND-DSC", L"DisconnectInternal done");

    std::lock_guard<std::mutex> lock(m_stateMutex);
    if (!preserveVirtualDisplays) {
        m_status.connected = false;
        m_status.usingExternalDisplays = false;
        m_status.encrypted = false;
        m_status.encryptionLabel.clear();
        if (m_status.lastError.empty()) {
            m_status.stateText = L"Getrennt";
        }
    }
    m_status.connecting = false;
    m_status.streams.clear();
}

SenderStatus SenderEngine::GetStatus() const {
    SenderStatus s;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        s = m_status;
    }

    // Avoid synchronous named pipe probing on the UI/caller thread;
    // cache result and refresh every ~2.5s on a background worker only when idle.
    static std::atomic<bool> s_asyncDriverActive{ false };
    static std::atomic<bool> s_asyncDriverProbeBusy{ false };
    ULONGLONG nowMs = GetTickCount64();
    ULONGLONG lastMs = m_lastDriverCheckMs.load();
    if (!m_connecting.load() && !m_connected.load() && !m_disconnecting.load() &&
        (lastMs == 0 || (nowMs - lastMs) >= 2500)) {
        if (!s_asyncDriverProbeBusy.exchange(true)) {
            m_lastDriverCheckMs.store(nowMs);
            std::thread([]() {
                const bool active = VirtualDisplayCtl::IsDriverActive();
                s_asyncDriverActive.store(active);
                s_asyncDriverProbeBusy.store(false);
            }).detach();
        }
    }
    if (m_lastDriverCheckMs.load() != 0) {
        m_cachedDriverActive.store(s_asyncDriverActive.load());
    }
    s.driverActive = m_cachedDriverActive.load();
    s.fecLevel = m_fecLevel.load(std::memory_order_relaxed);
    s.fileQosLimitBps = m_fileQosLimitBps.load(std::memory_order_relaxed);
    s.fileStats = m_fileTransfer.GetStats();
    s.streams.clear();
    std::lock_guard<std::mutex> wl(m_workersMutex);
    for (const auto& w : m_workers) {
        std::lock_guard<std::mutex> sl(w->statsMutex);
        s.streams.push_back(w->stats);
    }
    return s;
}

} // namespace s2p
