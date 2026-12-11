#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "Protocol.h"
#include "LanCrypto.h"

namespace s2p {

class WinsockGuard {
public:
    WinsockGuard();
    ~WinsockGuard();
    WinsockGuard(const WinsockGuard&) = delete;
    WinsockGuard& operator=(const WinsockGuard&) = delete;
    bool Ok() const { return m_ok; }
private:
    bool m_ok = false;
};

class TcpSocket {
public:
    TcpSocket() = default;
    explicit TcpSocket(SOCKET s) : m_sock(s) {}
    ~TcpSocket();

    TcpSocket(const TcpSocket&) = delete;
    TcpSocket& operator=(const TcpSocket&) = delete;
    TcpSocket(TcpSocket&& other) noexcept;
    TcpSocket& operator=(TcpSocket&& other) noexcept;

    bool IsValid() const { return m_sock.load() != INVALID_SOCKET; }
    SOCKET Handle() const { return m_sock.load(); }
    void Close();

    void SetCrypto(std::shared_ptr<SessionCrypto> crypto, CryptoChannel channel, bool isSender);
    void ClearCrypto();
    bool IsEncrypted() const;

    bool Connect(const std::string& host, uint16_t port, int timeoutMs = 3000, const std::atomic<bool>* cancelFlag = nullptr);
    bool Listen(uint16_t port, int backlog = 8);
    TcpSocket Accept(std::string* outPeerIp = nullptr, int timeoutMs = -1);

    void TuneLowLatency(int sndBufBytes = 4 * 1024 * 1024, int rcvBufBytes = -1);
    void SetTimeouts(int sendTimeoutMs, int recvTimeoutMs);
    // Returns 1 if readable, 0 on timeout, -1 on error/invalid socket
    int WaitReadable(int timeoutMs);
    // Returns true if the socket is invalid or the peer has closed/reset the connection (non-blocking)
    bool IsPeerClosed() const;

    bool SendAll(const void* data, size_t len);
    bool RecvAll(void* data, size_t len);

    bool SendPacket(MsgType type, const void* payload, uint32_t payloadSize, uint32_t reserved = 0);
    bool RecvPacket(PacketHeader& outHeader, std::vector<uint8_t>& outPayload);
    bool RecvPacketRaw(PacketHeader& outHeader,
                       std::vector<uint8_t>& outPayload,
                       uint16_t& outRemoteVersion,
                       bool& outVersionMismatch);

    std::string PeerIp() const;

private:
    bool UnwrapEncryptedIfNeeded(PacketHeader& header, std::vector<uint8_t>& payload) const;

    std::atomic<SOCKET> m_sock{ INVALID_SOCKET };
    mutable std::mutex m_cryptoMutex;
    std::shared_ptr<SessionCrypto> m_crypto;
    CryptoChannel m_cryptoChannel = CryptoChannel::ControlTcp;
    bool m_cryptoIsSender = false;
};

class UdpSocket {
public:
    UdpSocket() = default;
    ~UdpSocket();

    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    bool Bind(uint16_t port, bool reuseAddr = true);
    bool CreateForBroadcast();
    void Close();
    bool IsValid() const { return m_sock.load() != INVALID_SOCKET; }
    SOCKET Handle() const { return m_sock.load(); }
    bool SetBufferSizes(int sndBufBytes, int rcvBufBytes);
    bool SetNonBlocking(bool nonBlocking);
    int  WaitReadable(int timeoutMs);

    bool SendTo(const std::string& ip, uint16_t port, const void* data, size_t len);
    bool Broadcast(uint16_t port, const void* data, size_t len);
    int  RecvFrom(void* buf, size_t bufCap, std::string& outSenderIp, uint16_t& outSenderPort, int timeoutMs);

private:
    std::atomic<SOCKET> m_sock{ INVALID_SOCKET };
};

struct DiscoveredPeer {
    std::string ip;
    std::wstring pcName;
    uint16_t controlPort = kPortControl;
    uint16_t streamBasePort = kPortStreamBase;
    std::vector<MonitorDesc> monitors;
    AppVersionTuple receiverVersion{};
    uint16_t remoteProtocolVersion = kProtocolVersion;
    bool versionMismatch = false;
};

std::vector<std::string> GetLocalBroadcastAddresses();
std::vector<std::string> GetLocalIPv4Addresses();
std::wstring GetHostComputerName();

} // namespace s2p
