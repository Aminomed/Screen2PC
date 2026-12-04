#include "WakeOnLan.h"
#include "NetSocket.h"
#include "Logger.h"

#include <iphlpapi.h>
#include <algorithm>
#include <cstring>

namespace s2p {

namespace {

int HexDigitValue(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
    if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
    return -1;
}

} // namespace

bool ParseMacAddress(const std::wstring& macStr, uint8_t outMac[6]) {
    if (!outMac) return false;
    std::wstring hex;
    hex.reserve(12);
    for (wchar_t c : macStr) {
        if (c == L':' || c == L'-' || c == L' ' || c == L'.') continue;
        if (HexDigitValue(c) < 0) return false;
        hex.push_back(c);
    }
    if (hex.size() != 12) return false;

    uint8_t tmp[6]{};
    bool allZero = true;
    for (size_t i = 0; i < 6; ++i) {
        int hi = HexDigitValue(hex[i * 2]);
        int lo = HexDigitValue(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        tmp[i] = static_cast<uint8_t>((hi << 4) | lo);
        if (tmp[i] != 0) allZero = false;
    }
    if (allZero) return false;

    std::memcpy(outMac, tmp, 6);
    return true;
}

std::vector<uint8_t> BuildWolMagicPacket(const uint8_t mac[6]) {
    std::vector<uint8_t> pkt(6 + 16 * 6, 0xFF);
    if (!mac) return pkt;
    for (size_t i = 0; i < 16; ++i) {
        std::memcpy(pkt.data() + 6 + i * 6, mac, 6);
    }
    return pkt;
}

bool SendWakeOnLan(const uint8_t mac[6], const std::string& lastKnownIp) {
    if (!mac) return false;
    bool allZero = true;
    for (int i = 0; i < 6; ++i) {
        if (mac[i] != 0) allZero = false;
    }
    if (allZero) return false;

    UdpSocket sock;
    if (!sock.CreateForBroadcast()) {
        Logger::Instance().Warn("WOL", L"Failed to create UDP broadcast socket for Wake-on-LAN");
        return false;
    }

    const std::vector<uint8_t> pkt = BuildWolMagicPacket(mac);
    bool sentAny = false;

    // 1. Global limited broadcast on standard WoL ports (9 and 7)
    sentAny |= sock.SendTo("255.255.255.255", 9, pkt.data(), pkt.size());
    sentAny |= sock.SendTo("255.255.255.255", 7, pkt.data(), pkt.size());

    // 2. All active local IPv4 subnet directed broadcasts
    std::vector<std::string> broadcasts = GetLocalBroadcastAddresses();
    for (const auto& bcast : broadcasts) {
        if (bcast == "255.255.255.255") continue;
        sentAny |= sock.SendTo(bcast, 9, pkt.data(), pkt.size());
        sentAny |= sock.SendTo(bcast, 7, pkt.data(), pkt.size());
    }

    // 3. Fallback /24 subnet broadcast derived from lastKnownIp (if valid IPv4)
    if (!lastKnownIp.empty()) {
        in_addr addr{};
        if (inet_pton(AF_INET, lastKnownIp.c_str(), &addr) == 1) {
            uint32_t hostOrder = ntohl(addr.s_addr);
            uint32_t bcastHost = (hostOrder & 0xFFFFFF00u) | 0x000000FFu;
            in_addr bcastAddr{};
            bcastAddr.s_addr = htonl(bcastHost);
            char bcastBuf[INET_ADDRSTRLEN]{};
            if (inet_ntop(AF_INET, &bcastAddr, bcastBuf, sizeof(bcastBuf))) {
                sentAny |= sock.SendTo(bcastBuf, 9, pkt.data(), pkt.size());
            }
            // Also send directly to lastKnownIp (some routers/switches forward UDP 9)
            sentAny |= sock.SendTo(lastKnownIp, 9, pkt.data(), pkt.size());
        }
    }

    sock.Close();
    Logger::Instance().Info("WOL", L"Sent Wake-on-LAN Magic Packet (" + std::to_wstring(pkt.size()) + L" bytes)");
    return sentAny;
}

} // namespace s2p
