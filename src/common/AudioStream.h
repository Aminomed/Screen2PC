#pragma once
#ifndef SCREEN2PC_AUDIO_STREAM_H
#define SCREEN2PC_AUDIO_STREAM_H

#include "NetSocket.h"
#include "Protocol.h"
#include "LanCrypto.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace s2p {

constexpr uint32_t kAudioSampleRate = 48000;
constexpr uint16_t kAudioChannels = 2;
constexpr uint16_t kAudioPacketFrames = 240; // 5 ms @ 48 kHz -> 960 bytes PCM16 or 247 bytes IMA-ADPCM + header
constexpr size_t   kAudioPacketPcmBytes = static_cast<size_t>(kAudioPacketFrames) * kAudioChannels * sizeof(int16_t);

namespace AudioCodec {
    // Returns true if all int16 samples are within silenceThreshold of zero.
    bool IsSilencePcm16(const int16_t* samples, size_t sampleCount, int16_t silenceThreshold = 8);

    // Serializes an AudioPacketHeader + PCM16 payload into outPacket.
    bool SerializePacket(uint32_t sequence,
                         uint32_t sampleRate,
                         uint16_t channels,
                         const int16_t* pcmSamples,
                         uint16_t frameCount,
                         std::vector<uint8_t>& outPacket);

    // Serializes an AudioPacketHeader + 4-bit IMA-ADPCM payload (~74% bandwidth savings) into outPacket.
    bool SerializeAdpcmPacket(uint32_t sequence,
                              uint32_t sampleRate,
                              uint16_t channels,
                              const int16_t* pcmSamples,
                              uint16_t frameCount,
                              std::vector<uint8_t>& outPacket);

    // Parses an AudioPacketHeader + raw PCM16 payload from UDP bytes.
    bool ParsePacket(const uint8_t* data,
                     size_t len,
                     AudioPacketHeader& outHeader,
                     const int16_t*& outPcmSamples);

    // Decodes either PCM16 (bitsPerSample=16) or IMA-ADPCM (bitsPerSample=4) into outPcm16.
    bool DecodePacketToPcm16(const uint8_t* data,
                             size_t len,
                             AudioPacketHeader& outHeader,
                             std::vector<int16_t>& outPcm16);
}

// Captures default Windows audio output via WASAPI Loopback on the Laptop (Sender)
// and streams 48 kHz Stereo audio in 5 ms UDP packets to the PC (Receiver).
class AudioSender {
public:
    AudioSender() = default;
    ~AudioSender();

    AudioSender(const AudioSender&) = delete;
    AudioSender& operator=(const AudioSender&) = delete;

    bool Start(const std::string& targetIp, uint16_t port = kPortAudioUdp);
    void Stop();

    void SetEnabled(bool enabled) { m_enabled.store(enabled); }
    bool IsEnabled() const { return m_enabled.load(); }
    void SetCompressionEnabled(bool enabled) { m_compressionEnabled.store(enabled); }
    bool IsCompressionEnabled() const { return m_compressionEnabled.load(); }
    void SetCrypto(std::shared_ptr<SessionCrypto> crypto);
    bool IsRunning() const { return m_running.load(); }

private:
    void WorkerLoop();

    std::atomic<bool> m_running{ false };
    std::atomic<bool> m_enabled{ true };
    std::atomic<bool> m_compressionEnabled{ true };
    std::string m_targetIp;
    uint16_t m_port = kPortAudioUdp;
    mutable std::mutex m_cryptoMutex;
    std::shared_ptr<SessionCrypto> m_crypto;
    std::thread m_thread;
};

struct AudioOutputDevice {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

// Enumerates active Windows audio playback endpoints (safe to call from any thread).
std::vector<AudioOutputDevice> EnumerateAudioOutputDevices();

// Receives 48 kHz Stereo PCM16/IMA-ADPCM UDP packets on the PC (Receiver) and plays them
// through the selected or default Windows audio output via low-latency WASAPI Shared Render.
class AudioReceiver {
public:
    AudioReceiver() = default;
    ~AudioReceiver();

    AudioReceiver(const AudioReceiver&) = delete;
    AudioReceiver& operator=(const AudioReceiver&) = delete;

    bool Start(uint16_t listenPort = kPortAudioUdp);
    void Stop();

    void SetEnabled(bool enabled) { m_enabled.store(enabled); }
    bool IsEnabled() const { return m_enabled.load(); }

    void SetMuted(bool muted) { m_muted.store(muted); }
    bool IsMuted() const { return m_muted.load(); }

    void SetVolumePct(uint32_t pct);
    uint32_t GetVolumePct() const { return m_volumePct.load(); }

    void SetOutputDeviceId(const std::wstring& deviceId);
    std::wstring GetOutputDeviceId() const;

    void SetCrypto(std::shared_ptr<SessionCrypto> crypto);

    bool IsRunning() const { return m_running.load(); }

private:
    void RecvLoop();
    void RenderLoop();

    std::atomic<bool> m_running{ false };
    std::atomic<bool> m_enabled{ true };
    std::atomic<bool> m_muted{ false };
    std::atomic<uint32_t> m_volumePct{ 100 };
    uint16_t m_listenPort = kPortAudioUdp;

    mutable std::mutex m_deviceMutex;
    std::wstring m_outputDeviceId;
    std::atomic<uint64_t> m_deviceChangeGen{ 0 };

    mutable std::mutex m_cryptoMutex;
    std::shared_ptr<SessionCrypto> m_crypto;

    UdpSocket m_udp;
    std::thread m_recvThread;
    std::thread m_renderThread;

    // Simple lock-protected stereo int16 ring buffer (capacity ~200 ms @ 48 kHz)
    static constexpr size_t kRingCapacitySamples = 4800 * 2 * 2; // 200 ms stereo samples
    std::mutex m_ringMutex;
    std::vector<int16_t> m_ring;
    size_t m_ringRead = 0;
    size_t m_ringWrite = 0;
    size_t m_ringCount = 0;
    uint64_t m_lastPacketTick = 0;
};

} // namespace s2p

#endif // SCREEN2PC_AUDIO_STREAM_H
