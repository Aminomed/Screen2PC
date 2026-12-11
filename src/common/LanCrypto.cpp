#include "LanCrypto.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstring>

#pragma comment(lib, "bcrypt.lib")

namespace s2p {

namespace {

constexpr uint8_t kDirSenderToReceiver = 1;
constexpr uint8_t kDirReceiverToSender = 2;
constexpr uint64_t kMaxCounter56 = (1ULL << 56) - 1ULL;

void SecureZero(void* p, size_t n) {
    if (p && n > 0) {
        SecureZeroMemory(p, n);
    }
}

void BuildNonce12(const uint8_t salt[SessionCrypto::kSaltBytes],
                  uint8_t channelId,
                  uint64_t counter,
                  uint8_t outNonce[SessionCrypto::kNonceBytes]) {
    std::memcpy(outNonce, salt, SessionCrypto::kSaltBytes);
    outNonce[4] = channelId;
    for (int i = 0; i < 7; ++i) {
        outNonce[5 + i] = static_cast<uint8_t>((counter >> (i * 8)) & 0xFFu);
    }
}

void BuildAad10(uint8_t channelId, uint8_t dirFlag, uint64_t counter, uint8_t outAad[10]) {
    outAad[0] = channelId;
    outAad[1] = dirFlag;
    std::memcpy(outAad + 2, &counter, sizeof(counter));
}

bool DeriveBlockSha256(BCRYPT_SECRET_HANDLE hSecret,
                       const char* label,
                       const uint8_t senderNonce[16],
                       const uint8_t receiverNonce[16],
                       const uint8_t senderPub[64],
                       const uint8_t receiverPub[64],
                       uint8_t out32[32]) {
    if (!hSecret || !label) return false;

    const size_t labelLen = std::strlen(label);
    std::vector<uint8_t> prepend(labelLen);
    std::memcpy(prepend.data(), label, labelLen);

    std::vector<uint8_t> append(16 + 16 + 64 + 64);
    std::memcpy(append.data(), senderNonce, 16);
    std::memcpy(append.data() + 16, receiverNonce, 16);
    std::memcpy(append.data() + 32, senderPub, 64);
    std::memcpy(append.data() + 96, receiverPub, 64);

    constexpr wchar_t kSha256[] = BCRYPT_SHA256_ALGORITHM;
    BCryptBuffer bufs[3]{};
    bufs[0].BufferType = KDF_HASH_ALGORITHM;
    bufs[0].cbBuffer = sizeof(kSha256);
    bufs[0].pvBuffer = const_cast<wchar_t*>(kSha256);

    bufs[1].BufferType = KDF_SECRET_PREPEND;
    bufs[1].cbBuffer = static_cast<ULONG>(prepend.size());
    bufs[1].pvBuffer = prepend.data();

    bufs[2].BufferType = KDF_SECRET_APPEND;
    bufs[2].cbBuffer = static_cast<ULONG>(append.size());
    bufs[2].pvBuffer = append.data();

    BCryptBufferDesc desc{};
    desc.ulVersion = BCRYPTBUFFER_VERSION;
    desc.cBuffers = 3;
    desc.pBuffers = bufs;

    ULONG cbOut = 0;
    NTSTATUS st = BCryptDeriveKey(hSecret, BCRYPT_KDF_HASH, &desc, out32, 32, &cbOut, 0);
    SecureZero(append.data(), append.size());
    return BCRYPT_SUCCESS(st) && cbOut == 32;
}

} // namespace

// ============================================================================
// SessionCrypto
// ============================================================================

SessionCrypto::~SessionCrypto() {
    for (auto& s : m_s2r) {
        std::lock_guard<std::mutex> lk(s.mtx);
        if (s.keyHandle) {
            BCryptDestroyKey(static_cast<BCRYPT_KEY_HANDLE>(s.keyHandle));
            s.keyHandle = nullptr;
        }
        SecureZero(s.salt, sizeof(s.salt));
    }
    for (auto& r : m_r2s) {
        std::lock_guard<std::mutex> lk(r.mtx);
        if (r.keyHandle) {
            BCryptDestroyKey(static_cast<BCRYPT_KEY_HANDLE>(r.keyHandle));
            r.keyHandle = nullptr;
        }
        SecureZero(r.salt, sizeof(r.salt));
    }
    if (m_aesAlg) {
        BCryptCloseAlgorithmProvider(static_cast<BCRYPT_ALG_HANDLE>(m_aesAlg), 0);
        m_aesAlg = nullptr;
    }
    m_valid = false;
}

std::shared_ptr<SessionCrypto> SessionCrypto::Create(const uint8_t s2rKey[kKeyBytes],
                                                     const uint8_t r2sKey[kKeyBytes],
                                                     const uint8_t s2rSalt[kSaltBytes],
                                                     const uint8_t r2sSalt[kSaltBytes]) {
    if (!s2rKey || !r2sKey || !s2rSalt || !r2sSalt) return nullptr;

    BCRYPT_ALG_HANDLE aesAlg = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&aesAlg, BCRYPT_AES_ALGORITHM, nullptr, 0)) || !aesAlg) {
        return nullptr;
    }
    if (!BCRYPT_SUCCESS(BCryptSetProperty(
            aesAlg,
            BCRYPT_CHAINING_MODE,
            reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
            static_cast<ULONG>(sizeof(BCRYPT_CHAIN_MODE_GCM)),
            0))) {
        BCryptCloseAlgorithmProvider(aesAlg, 0);
        return nullptr;
    }

    auto sc = std::shared_ptr<SessionCrypto>(new SessionCrypto());
    sc->m_aesAlg = aesAlg;

    for (size_t i = 0; i < static_cast<size_t>(CryptoChannel::Count); ++i) {
        BCRYPT_KEY_HANDLE hS2r = nullptr;
        BCRYPT_KEY_HANDLE hR2s = nullptr;
        if (!BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(
                aesAlg, &hS2r, nullptr, 0, const_cast<PUCHAR>(s2rKey), kKeyBytes, 0)) || !hS2r) {
            return nullptr;
        }
        if (!BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(
                aesAlg, &hR2s, nullptr, 0, const_cast<PUCHAR>(r2sKey), kKeyBytes, 0)) || !hR2s) {
            BCryptDestroyKey(hS2r);
            return nullptr;
        }
        sc->m_s2r[i].keyHandle = hS2r;
        std::memcpy(sc->m_s2r[i].salt, s2rSalt, kSaltBytes);
        sc->m_r2s[i].keyHandle = hR2s;
        std::memcpy(sc->m_r2s[i].salt, r2sSalt, kSaltBytes);
    }

    sc->m_valid = true;
    return sc;
}

bool SessionCrypto::EncryptTcpPayload(CryptoChannel ch,
                                      bool isSender,
                                      MsgType innerType,
                                      uint32_t innerReserved,
                                      const void* payload,
                                      uint32_t payloadSize,
                                      std::vector<uint8_t>& outWrappedPayload) {
    outWrappedPayload.clear();
    const size_t idx = static_cast<size_t>(ch);
    if (!m_valid || idx >= static_cast<size_t>(CryptoChannel::Count)) return false;
    if (payloadSize > 0 && !payload) return false;
    if (payloadSize > kMaxFrameBytes) return false;

    auto& dirState = isSender ? m_s2r[idx] : m_r2s[idx];
    const uint8_t dirFlag = isSender ? kDirSenderToReceiver : kDirReceiverToSender;
    const uint8_t chId = static_cast<uint8_t>(ch);

    // Plaintext = [uint16_t innerType][uint32_t innerReserved][payload bytes]
    constexpr size_t kInnerHdrBytes = sizeof(uint16_t) + sizeof(uint32_t);
    const size_t plainLen = kInnerHdrBytes + static_cast<size_t>(payloadSize);
    std::vector<uint8_t> plain(plainLen);
    const uint16_t innerTypeU16 = static_cast<uint16_t>(innerType);
    std::memcpy(plain.data(), &innerTypeU16, sizeof(innerTypeU16));
    std::memcpy(plain.data() + sizeof(innerTypeU16), &innerReserved, sizeof(innerReserved));
    if (payloadSize > 0) {
        std::memcpy(plain.data() + kInnerHdrBytes, payload, payloadSize);
    }

    outWrappedPayload.resize(sizeof(uint64_t) + plainLen + kTagBytes);

    std::lock_guard<std::mutex> lk(dirState.mtx);
    if (!dirState.keyHandle || dirState.nextCounter > kMaxCounter56) {
        outWrappedPayload.clear();
        return false;
    }

    const uint64_t counter = dirState.nextCounter++;
    std::memcpy(outWrappedPayload.data(), &counter, sizeof(counter));

    uint8_t nonce[kNonceBytes]{};
    BuildNonce12(dirState.salt, chId, counter, nonce);
    uint8_t aad[10]{};
    BuildAad10(chId, dirFlag, counter, aad);

    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO authInfo{};
    BCRYPT_INIT_AUTH_MODE_INFO(authInfo);
    authInfo.pbNonce = nonce;
    authInfo.cbNonce = sizeof(nonce);
    authInfo.pbAuthData = aad;
    authInfo.cbAuthData = sizeof(aad);
    authInfo.pbTag = outWrappedPayload.data() + sizeof(uint64_t) + plainLen;
    authInfo.cbTag = kTagBytes;

    ULONG cbCipher = 0;
    NTSTATUS st = BCryptEncrypt(
        static_cast<BCRYPT_KEY_HANDLE>(dirState.keyHandle),
        plain.data(),
        static_cast<ULONG>(plainLen),
        &authInfo,
        nullptr,
        0,
        outWrappedPayload.data() + sizeof(uint64_t),
        static_cast<ULONG>(plainLen),
        &cbCipher,
        0);
    if (!BCRYPT_SUCCESS(st) || cbCipher != plainLen) {
        outWrappedPayload.clear();
        return false;
    }
    return true;
}

bool SessionCrypto::DecryptTcpPayload(CryptoChannel ch,
                                      bool expectFromSender,
                                      const uint8_t* wrapped,
                                      size_t wrappedLen,
                                      MsgType& outInnerType,
                                      uint32_t& outInnerReserved,
                                      std::vector<uint8_t>& outPayload) {
    outInnerType = static_cast<MsgType>(0);
    outInnerReserved = 0;
    outPayload.clear();

    const size_t idx = static_cast<size_t>(ch);
    constexpr size_t kInnerHdrBytes = sizeof(uint16_t) + sizeof(uint32_t);
    if (!m_valid || idx >= static_cast<size_t>(CryptoChannel::Count) || !wrapped) return false;
    if (wrappedLen < sizeof(uint64_t) + kInnerHdrBytes + kTagBytes) return false;

    const size_t cipherLen = wrappedLen - sizeof(uint64_t) - kTagBytes;
    if (cipherLen > kInnerHdrBytes + kMaxFrameBytes) return false;

    uint64_t counter = 0;
    std::memcpy(&counter, wrapped, sizeof(counter));
    if (counter == 0 || counter > kMaxCounter56) return false;

    auto& dirState = expectFromSender ? m_s2r[idx] : m_r2s[idx];
    const uint8_t dirFlag = expectFromSender ? kDirSenderToReceiver : kDirReceiverToSender;
    const uint8_t chId = static_cast<uint8_t>(ch);

    std::vector<uint8_t> plain(cipherLen);

    std::lock_guard<std::mutex> lk(dirState.mtx);
    if (!dirState.keyHandle) return false;
    if (dirState.hasSeenRx && counter <= dirState.maxRxCounter) {
        return false; // Replay or out-of-order TCP frame
    }

    uint8_t nonce[kNonceBytes]{};
    BuildNonce12(dirState.salt, chId, counter, nonce);
    uint8_t aad[10]{};
    BuildAad10(chId, dirFlag, counter, aad);

    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO authInfo{};
    BCRYPT_INIT_AUTH_MODE_INFO(authInfo);
    authInfo.pbNonce = nonce;
    authInfo.cbNonce = sizeof(nonce);
    authInfo.pbAuthData = aad;
    authInfo.cbAuthData = sizeof(aad);
    authInfo.pbTag = const_cast<PUCHAR>(wrapped + sizeof(uint64_t) + cipherLen);
    authInfo.cbTag = kTagBytes;

    ULONG cbPlain = 0;
    NTSTATUS st = BCryptDecrypt(
        static_cast<BCRYPT_KEY_HANDLE>(dirState.keyHandle),
        const_cast<PUCHAR>(wrapped + sizeof(uint64_t)),
        static_cast<ULONG>(cipherLen),
        &authInfo,
        nullptr,
        0,
        plain.data(),
        static_cast<ULONG>(cipherLen),
        &cbPlain,
        0);
    if (!BCRYPT_SUCCESS(st) || cbPlain != cipherLen || cbPlain < kInnerHdrBytes) {
        return false;
    }

    dirState.hasSeenRx = true;
    dirState.maxRxCounter = counter;

    uint16_t rawType = 0;
    std::memcpy(&rawType, plain.data(), sizeof(rawType));
    std::memcpy(&outInnerReserved, plain.data() + sizeof(rawType), sizeof(outInnerReserved));
    outInnerType = static_cast<MsgType>(rawType);
    const size_t bodyLen = cipherLen - kInnerHdrBytes;
    outPayload.resize(bodyLen);
    if (bodyLen > 0) {
        std::memcpy(outPayload.data(), plain.data() + kInnerHdrBytes, bodyLen);
    }
    return true;
}

bool SessionCrypto::EncryptUdpDatagram(CryptoChannel ch,
                                       bool isSender,
                                       const void* plain,
                                       size_t plainLen,
                                       std::vector<uint8_t>& outDatagram) {
    outDatagram.clear();
    const size_t idx = static_cast<size_t>(ch);
    if (!m_valid || idx >= static_cast<size_t>(CryptoChannel::Count)) return false;
    if (plainLen > 0 && !plain) return false;
    if (plainLen > 65000) return false;

    auto& dirState = isSender ? m_s2r[idx] : m_r2s[idx];
    const uint8_t dirFlag = isSender ? kDirSenderToReceiver : kDirReceiverToSender;
    const uint8_t chId = static_cast<uint8_t>(ch);

    outDatagram.resize(sizeof(EncryptedUdpHeader) + plainLen + kTagBytes);

    std::lock_guard<std::mutex> lk(dirState.mtx);
    if (!dirState.keyHandle || dirState.nextCounter > kMaxCounter56) {
        outDatagram.clear();
        return false;
    }

    const uint64_t counter = dirState.nextCounter++;
    EncryptedUdpHeader hdr{};
    hdr.magic = kEncryptedUdpMagic;
    hdr.channelId = chId;
    hdr.dirFlag = dirFlag;
    hdr.reserved = 0;
    hdr.counter = counter;
    std::memcpy(outDatagram.data(), &hdr, sizeof(hdr));

    uint8_t nonce[kNonceBytes]{};
    BuildNonce12(dirState.salt, chId, counter, nonce);
    uint8_t aad[10]{};
    BuildAad10(chId, dirFlag, counter, aad);

    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO authInfo{};
    BCRYPT_INIT_AUTH_MODE_INFO(authInfo);
    authInfo.pbNonce = nonce;
    authInfo.cbNonce = sizeof(nonce);
    authInfo.pbAuthData = aad;
    authInfo.cbAuthData = sizeof(aad);
    authInfo.pbTag = outDatagram.data() + sizeof(EncryptedUdpHeader) + plainLen;
    authInfo.cbTag = kTagBytes;

    uint8_t dummy = 0;
    PUCHAR inPtr = (plainLen > 0) ? reinterpret_cast<PUCHAR>(const_cast<void*>(plain)) : &dummy;
    PUCHAR outPtr = (plainLen > 0) ? (outDatagram.data() + sizeof(EncryptedUdpHeader)) : &dummy;

    ULONG cbCipher = 0;
    NTSTATUS st = BCryptEncrypt(
        static_cast<BCRYPT_KEY_HANDLE>(dirState.keyHandle),
        inPtr,
        static_cast<ULONG>(plainLen),
        &authInfo,
        nullptr,
        0,
        outPtr,
        static_cast<ULONG>(plainLen),
        &cbCipher,
        0);
    if (!BCRYPT_SUCCESS(st) || cbCipher != plainLen) {
        outDatagram.clear();
        return false;
    }
    return true;
}

bool SessionCrypto::DecryptUdpDatagram(CryptoChannel expectedCh,
                                       bool expectFromSender,
                                       const uint8_t* dgram,
                                       size_t dgramLen,
                                       std::vector<uint8_t>& outPlain) {
    outPlain.clear();
    const size_t idx = static_cast<size_t>(expectedCh);
    if (!m_valid || idx >= static_cast<size_t>(CryptoChannel::Count) || !dgram) return false;
    if (dgramLen < sizeof(EncryptedUdpHeader) + kTagBytes) return false;

    EncryptedUdpHeader hdr{};
    std::memcpy(&hdr, dgram, sizeof(hdr));
    const uint8_t expectedDir = expectFromSender ? kDirSenderToReceiver : kDirReceiverToSender;
    if (hdr.magic != kEncryptedUdpMagic ||
        hdr.channelId != static_cast<uint8_t>(expectedCh) ||
        hdr.dirFlag != expectedDir ||
        hdr.counter == 0 ||
        hdr.counter > kMaxCounter56) {
        return false;
    }

    const size_t cipherLen = dgramLen - sizeof(EncryptedUdpHeader) - kTagBytes;
    outPlain.resize(cipherLen);

    auto& dirState = expectFromSender ? m_s2r[idx] : m_r2s[idx];

    std::lock_guard<std::mutex> lk(dirState.mtx);
    if (!dirState.keyHandle) {
        outPlain.clear();
        return false;
    }

    if (dirState.hasSeenRx && hdr.counter <= dirState.maxRxCounter) {
        const uint64_t diff = dirState.maxRxCounter - hdr.counter;
        if (diff >= 64 || (dirState.rxWindowMask & (1ULL << diff)) != 0) {
            outPlain.clear();
            return false; // Replay or too old
        }
    }

    uint8_t nonce[kNonceBytes]{};
    BuildNonce12(dirState.salt, hdr.channelId, hdr.counter, nonce);
    uint8_t aad[10]{};
    BuildAad10(hdr.channelId, hdr.dirFlag, hdr.counter, aad);

    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO authInfo{};
    BCRYPT_INIT_AUTH_MODE_INFO(authInfo);
    authInfo.pbNonce = nonce;
    authInfo.cbNonce = sizeof(nonce);
    authInfo.pbAuthData = aad;
    authInfo.cbAuthData = sizeof(aad);
    authInfo.pbTag = const_cast<PUCHAR>(dgram + sizeof(EncryptedUdpHeader) + cipherLen);
    authInfo.cbTag = kTagBytes;

    uint8_t dummy = 0;
    PUCHAR inPtr = (cipherLen > 0) ? const_cast<PUCHAR>(dgram + sizeof(EncryptedUdpHeader)) : &dummy;
    PUCHAR outPtr = (cipherLen > 0) ? outPlain.data() : &dummy;

    ULONG cbPlain = 0;
    NTSTATUS st = BCryptDecrypt(
        static_cast<BCRYPT_KEY_HANDLE>(dirState.keyHandle),
        inPtr,
        static_cast<ULONG>(cipherLen),
        &authInfo,
        nullptr,
        0,
        outPtr,
        static_cast<ULONG>(cipherLen),
        &cbPlain,
        0);
    if (!BCRYPT_SUCCESS(st) || cbPlain != cipherLen) {
        outPlain.clear();
        return false;
    }

    // Only advance anti-replay window after authentication tag verification succeeds!
    if (!dirState.hasSeenRx) {
        dirState.hasSeenRx = true;
        dirState.maxRxCounter = hdr.counter;
        dirState.rxWindowMask = 1ULL;
    } else if (hdr.counter > dirState.maxRxCounter) {
        const uint64_t shift = hdr.counter - dirState.maxRxCounter;
        dirState.rxWindowMask = (shift >= 64) ? 1ULL : ((dirState.rxWindowMask << shift) | 1ULL);
        dirState.maxRxCounter = hdr.counter;
    } else {
        const uint64_t diff = dirState.maxRxCounter - hdr.counter;
        if (diff < 64) {
            dirState.rxWindowMask |= (1ULL << diff);
        }
    }

    return true;
}

// ============================================================================
// EcdhKeyPair
// ============================================================================

EcdhKeyPair::~EcdhKeyPair() {
    Reset();
}

void EcdhKeyPair::Reset() {
    if (m_keyHandle) {
        BCryptDestroyKey(static_cast<BCRYPT_KEY_HANDLE>(m_keyHandle));
        m_keyHandle = nullptr;
    }
    if (m_algHandle) {
        BCryptCloseAlgorithmProvider(static_cast<BCRYPT_ALG_HANDLE>(m_algHandle), 0);
        m_algHandle = nullptr;
    }
    SecureZero(m_pub64, sizeof(m_pub64));
    SecureZero(m_nonce16, sizeof(m_nonce16));
    m_valid = false;
}

bool EcdhKeyPair::Generate() {
    Reset();

    BCRYPT_ALG_HANDLE alg = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDH_P256_ALGORITHM, nullptr, 0)) || !alg) {
        return false;
    }

    BCRYPT_KEY_HANDLE key = nullptr;
    if (!BCRYPT_SUCCESS(BCryptGenerateKeyPair(alg, &key, 256, 0)) || !key) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }
    if (!BCRYPT_SUCCESS(BCryptFinalizeKeyPair(key, 0))) {
        BCryptDestroyKey(key);
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }

    ULONG cbBlob = 0;
    if (!BCRYPT_SUCCESS(BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB, nullptr, 0, &cbBlob, 0)) ||
        cbBlob < sizeof(BCRYPT_ECCKEY_BLOB) + 64) {
        BCryptDestroyKey(key);
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }

    std::vector<uint8_t> blob(cbBlob);
    if (!BCRYPT_SUCCESS(BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB, blob.data(), cbBlob, &cbBlob, 0))) {
        BCryptDestroyKey(key);
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }

    BCRYPT_ECCKEY_BLOB hdr{};
    std::memcpy(&hdr, blob.data(), sizeof(hdr));
    if (hdr.dwMagic != BCRYPT_ECDH_PUBLIC_P256_MAGIC || hdr.cbKey != 32 ||
        cbBlob < sizeof(BCRYPT_ECCKEY_BLOB) + 64) {
        BCryptDestroyKey(key);
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }

    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, m_nonce16, sizeof(m_nonce16), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        BCryptDestroyKey(key);
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }

    std::memcpy(m_pub64, blob.data() + sizeof(BCRYPT_ECCKEY_BLOB), 64);
    m_algHandle = alg;
    m_keyHandle = key;
    m_valid = true;
    return true;
}

void EcdhKeyPair::FillCryptoExt(bool wantEncryption, HelloCryptoExt& outExt) const {
    outExt = HelloCryptoExt{};
    outExt.magic = kCryptoExtMagic;
    outExt.flags = wantEncryption ? 1u : 0u;
    if (m_valid && wantEncryption) {
        std::memcpy(outExt.ecdhPub, m_pub64, sizeof(m_pub64));
        std::memcpy(outExt.nonce, m_nonce16, sizeof(m_nonce16));
    }
}

bool EcdhKeyPair::IsValidCryptoExt(const HelloCryptoExt& ext) {
    if (ext.magic != kCryptoExtMagic) return false;
    if ((ext.flags & 1u) == 0) return false;
    uint8_t orPub = 0;
    for (uint8_t b : ext.ecdhPub) orPub |= b;
    return orPub != 0;
}

std::shared_ptr<SessionCrypto> EcdhKeyPair::DeriveSessionCrypto(const uint8_t peerPub64[64],
                                                                const uint8_t peerNonce16[16],
                                                                bool isSender) const {
    if (!m_valid || !m_algHandle || !m_keyHandle || !peerPub64 || !peerNonce16) {
        return nullptr;
    }

    std::vector<uint8_t> peerBlob(sizeof(BCRYPT_ECCKEY_BLOB) + 64);
    BCRYPT_ECCKEY_BLOB hdr{};
    hdr.dwMagic = BCRYPT_ECDH_PUBLIC_P256_MAGIC;
    hdr.cbKey = 32;
    std::memcpy(peerBlob.data(), &hdr, sizeof(hdr));
    std::memcpy(peerBlob.data() + sizeof(hdr), peerPub64, 64);

    BCRYPT_KEY_HANDLE peerKey = nullptr;
    if (!BCRYPT_SUCCESS(BCryptImportKeyPair(
            static_cast<BCRYPT_ALG_HANDLE>(m_algHandle),
            nullptr,
            BCRYPT_ECCPUBLIC_BLOB,
            &peerKey,
            peerBlob.data(),
            static_cast<ULONG>(peerBlob.size()),
            0)) || !peerKey) {
        return nullptr;
    }

    BCRYPT_SECRET_HANDLE secret = nullptr;
    NTSTATUS st = BCryptSecretAgreement(
        static_cast<BCRYPT_KEY_HANDLE>(m_keyHandle),
        peerKey,
        &secret,
        0);
    BCryptDestroyKey(peerKey);
    if (!BCRYPT_SUCCESS(st) || !secret) {
        return nullptr;
    }

    const uint8_t* senderNonce = isSender ? m_nonce16 : peerNonce16;
    const uint8_t* receiverNonce = isSender ? peerNonce16 : m_nonce16;
    const uint8_t* senderPub = isSender ? m_pub64 : peerPub64;
    const uint8_t* receiverPub = isSender ? peerPub64 : m_pub64;

    uint8_t s2rKey[32]{};
    uint8_t r2sKey[32]{};
    uint8_t saltBlock[32]{};

    bool ok = DeriveBlockSha256(secret, "S2P-v3-S2R-KEY", senderNonce, receiverNonce, senderPub, receiverPub, s2rKey) &&
              DeriveBlockSha256(secret, "S2P-v3-R2S-KEY", senderNonce, receiverNonce, senderPub, receiverPub, r2sKey) &&
              DeriveBlockSha256(secret, "S2P-v3-SALTS",   senderNonce, receiverNonce, senderPub, receiverPub, saltBlock);

    BCryptDestroySecret(secret);

    std::shared_ptr<SessionCrypto> out;
    if (ok) {
        out = SessionCrypto::Create(s2rKey, r2sKey, saltBlock, saltBlock + 4);
    }

    SecureZero(s2rKey, sizeof(s2rKey));
    SecureZero(r2sKey, sizeof(r2sKey));
    SecureZero(saltBlock, sizeof(saltBlock));
    return out;
}

} // namespace s2p
