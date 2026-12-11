#pragma once
#include "Protocol.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace s2p {

enum class CryptoChannel : uint8_t {
    ControlTcp  = 0,
    Stream0Tcp  = 1,
    Stream1Tcp  = 2,
    FileTcp     = 3,
    RealtimeUdp = 4,
    VideoUdp0   = 5,
    VideoUdp1   = 6,
    AudioUdp    = 7,
    Count       = 8
};

class SessionCrypto {
public:
    static constexpr size_t kKeyBytes   = 32; // AES-256
    static constexpr size_t kSaltBytes  = 4;
    static constexpr size_t kNonceBytes = 12; // 4B salt + 1B channelId + 7B LE counter
    static constexpr size_t kTagBytes   = 16; // AES-GCM 128-bit auth tag

    ~SessionCrypto();

    SessionCrypto(const SessionCrypto&) = delete;
    SessionCrypto& operator=(const SessionCrypto&) = delete;

    static std::shared_ptr<SessionCrypto> Create(const uint8_t s2rKey[kKeyBytes],
                                                 const uint8_t r2sKey[kKeyBytes],
                                                 const uint8_t s2rSalt[kSaltBytes],
                                                 const uint8_t r2sSalt[kSaltBytes]);

    bool IsValid() const { return m_valid; }

    // Encrypts a TCP packet (innerType + innerReserved + payload) for MsgType::EncryptedPacket.
    // Wire payload layout: [uint64_t counter][ciphertext(uint16_t type + uint32_t reserved + payload)][16B GCM tag]
    bool EncryptTcpPayload(CryptoChannel ch,
                           bool isSender,
                           MsgType innerType,
                           uint32_t innerReserved,
                           const void* payload,
                           uint32_t payloadSize,
                           std::vector<uint8_t>& outWrappedPayload);

    // Decrypts and verifies a MsgType::EncryptedPacket TCP payload with strict monotonic counter check.
    bool DecryptTcpPayload(CryptoChannel ch,
                           bool expectFromSender,
                           const uint8_t* wrapped,
                           size_t wrappedLen,
                           MsgType& outInnerType,
                           uint32_t& outInnerReserved,
                           std::vector<uint8_t>& outPayload);

    // Encrypts a UDP datagram: [EncryptedUdpHeader (16B)][ciphertext][16B GCM tag] (32B total overhead).
    bool EncryptUdpDatagram(CryptoChannel ch,
                            bool isSender,
                            const void* plain,
                            size_t plainLen,
                            std::vector<uint8_t>& outDatagram);

    // Decrypts and verifies a UDP datagram with 64-packet sliding anti-replay window.
    bool DecryptUdpDatagram(CryptoChannel expectedCh,
                            bool expectFromSender,
                            const uint8_t* dgram,
                            size_t dgramLen,
                            std::vector<uint8_t>& outPlain);

private:
    SessionCrypto() = default;

    struct ChannelDirState {
        std::mutex mtx;
        void* keyHandle = nullptr; // BCRYPT_KEY_HANDLE
        uint8_t salt[kSaltBytes]{};
        uint64_t nextCounter = 1;
        bool hasSeenRx = false;
        uint64_t maxRxCounter = 0;
        uint64_t rxWindowMask = 0;
    };

    void* m_aesAlg = nullptr; // BCRYPT_ALG_HANDLE
    bool m_valid = false;
    std::array<ChannelDirState, static_cast<size_t>(CryptoChannel::Count)> m_s2r{};
    std::array<ChannelDirState, static_cast<size_t>(CryptoChannel::Count)> m_r2s{};
};

class EcdhKeyPair {
public:
    EcdhKeyPair() = default;
    ~EcdhKeyPair();

    EcdhKeyPair(const EcdhKeyPair&) = delete;
    EcdhKeyPair& operator=(const EcdhKeyPair&) = delete;

    bool Generate();
    void Reset();
    bool IsValid() const { return m_valid; }

    const uint8_t* PublicKey64() const { return m_pub64; }
    const uint8_t* Nonce16() const { return m_nonce16; }

    void FillCryptoExt(bool wantEncryption, HelloCryptoExt& outExt) const;
    static bool IsValidCryptoExt(const HelloCryptoExt& ext);

    // Derives a bound SessionCrypto using ECDH P-256 + SHA-256 KDF with ordered nonces.
    std::shared_ptr<SessionCrypto> DeriveSessionCrypto(const uint8_t peerPub64[64],
                                                       const uint8_t peerNonce16[16],
                                                       bool isSender) const;

private:
    void* m_algHandle = nullptr; // BCRYPT_ALG_HANDLE
    void* m_keyHandle = nullptr; // BCRYPT_KEY_HANDLE
    uint8_t m_pub64[64]{};
    uint8_t m_nonce16[16]{};
    bool m_valid = false;
};

} // namespace s2p
