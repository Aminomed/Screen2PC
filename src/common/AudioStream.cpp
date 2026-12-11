#include "AudioStream.h"
#include "Logger.h"

#include <windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <propsys.h>
#include <avrt.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "avrt.lib")

namespace s2p {

namespace AudioCodec {

bool IsSilencePcm16(const int16_t* samples, size_t sampleCount, int16_t silenceThreshold) {
    if (!samples || sampleCount == 0) return true;
    const int thr = static_cast<int>(silenceThreshold < 0 ? -silenceThreshold : silenceThreshold);
    for (size_t i = 0; i < sampleCount; ++i) {
        int v = static_cast<int>(samples[i]);
        if (v < -thr || v > thr) return false;
    }
    return true;
}

bool SerializePacket(uint32_t sequence,
                     uint32_t sampleRate,
                     uint16_t channels,
                     const int16_t* pcmSamples,
                     uint16_t frameCount,
                     std::vector<uint8_t>& outPacket) {
    if (!pcmSamples || frameCount == 0 || channels == 0 || channels > 2 || sampleRate == 0) {
        return false;
    }
    const size_t pcmBytes = static_cast<size_t>(frameCount) * channels * sizeof(int16_t);
    if (pcmBytes > 1400) return false;

    AudioPacketHeader hdr{};
    hdr.magic = kAudioUdpMagic;
    hdr.seq = sequence;
    hdr.sampleRate = sampleRate;
    hdr.channels = channels;
    hdr.bitsPerSample = 16;
    hdr.frameCount = frameCount;
    hdr.dataBytes = static_cast<uint16_t>(pcmBytes);

    outPacket.resize(sizeof(AudioPacketHeader) + pcmBytes);
    std::memcpy(outPacket.data(), &hdr, sizeof(AudioPacketHeader));
    std::memcpy(outPacket.data() + sizeof(AudioPacketHeader), pcmSamples, pcmBytes);
    return true;
}

bool ParsePacket(const uint8_t* data,
                 size_t len,
                 AudioPacketHeader& outHeader,
                 const int16_t*& outPcmSamples) {
    outPcmSamples = nullptr;
    if (!data || len < sizeof(AudioPacketHeader)) return false;

    std::memcpy(&outHeader, data, sizeof(AudioPacketHeader));
    if (outHeader.magic != kAudioUdpMagic) return false;
    if (outHeader.channels == 0 || outHeader.channels > 2 || outHeader.frameCount == 0 || outHeader.frameCount > 960) {
        return false;
    }
    if (outHeader.sampleRate < 8000 || outHeader.sampleRate > 192000 || outHeader.bitsPerSample != 16) {
        return false;
    }
    const size_t expectedPcmBytes = static_cast<size_t>(outHeader.frameCount) * outHeader.channels * sizeof(int16_t);
    if (outHeader.dataBytes != expectedPcmBytes || len < sizeof(AudioPacketHeader) + expectedPcmBytes) {
        return false;
    }

    outPcmSamples = reinterpret_cast<const int16_t*>(data + sizeof(AudioPacketHeader));
    return true;
}

namespace {

constexpr int kImaStepTable[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

constexpr int kImaIndexTable[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

#pragma pack(push, 1)
struct ImaAdpcmChHeader {
    int16_t pred;
    uint8_t stepIndex;
    uint8_t pad;
};
#pragma pack(pop)

inline uint8_t InitialImaStepIndex(int16_t s0, int16_t s1) {
    int diff = std::abs(static_cast<int>(s1) - static_cast<int>(s0));
    for (int i = 0; i < 89; ++i) {
        if (kImaStepTable[i] >= diff) {
            return static_cast<uint8_t>(i);
        }
    }
    return 88;
}

inline uint8_t EncodeImaNibble(int16_t sample, int32_t& pred, int32_t& idx) {
    const int step = kImaStepTable[idx];
    int diff = static_cast<int>(sample) - pred;
    uint8_t nibble = 0;
    if (diff < 0) {
        nibble = 8;
        diff = -diff;
    }
    int delta = step >> 3;
    if (diff >= step) {
        nibble |= 4;
        diff -= step;
        delta += step;
    }
    if (diff >= (step >> 1)) {
        nibble |= 2;
        diff -= (step >> 1);
        delta += (step >> 1);
    }
    if (diff >= (step >> 2)) {
        nibble |= 1;
        delta += (step >> 2);
    }
    if (nibble & 8) pred -= delta;
    else pred += delta;
    pred = std::clamp(pred, -32768, 32767);
    idx = std::clamp(idx + kImaIndexTable[nibble & 15], 0, 88);
    return nibble;
}

inline int16_t DecodeImaNibble(uint8_t nibble, int32_t& pred, int32_t& idx) {
    const int step = kImaStepTable[idx];
    int delta = step >> 3;
    if (nibble & 4) delta += step;
    if (nibble & 2) delta += (step >> 1);
    if (nibble & 1) delta += (step >> 2);
    if (nibble & 8) pred -= delta;
    else pred += delta;
    pred = std::clamp(pred, -32768, 32767);
    idx = std::clamp(idx + kImaIndexTable[nibble & 15], 0, 88);
    return static_cast<int16_t>(pred);
}

} // namespace

bool SerializeAdpcmPacket(uint32_t sequence,
                           uint32_t sampleRate,
                           uint16_t channels,
                           const int16_t* pcmSamples,
                           uint16_t frameCount,
                           std::vector<uint8_t>& outPacket) {
    if (!pcmSamples || frameCount == 0 || frameCount > 960 || channels == 0 || channels > 2 || sampleRate == 0) {
        return false;
    }

    const size_t hdrChBytes = static_cast<size_t>(channels) * sizeof(ImaAdpcmChHeader);
    const size_t remFrames = (frameCount > 1) ? static_cast<size_t>(frameCount - 1) : 0u;
    const size_t nibbleBytes = (channels == 2) ? remFrames : ((remFrames + 1u) / 2u);
    const size_t dataBytes = hdrChBytes + nibbleBytes;
    if (dataBytes > 1400) return false;

    AudioPacketHeader hdr{};
    hdr.magic = kAudioUdpMagic;
    hdr.seq = sequence;
    hdr.sampleRate = sampleRate;
    hdr.channels = channels;
    hdr.bitsPerSample = kAudioBitsImaAdpcm4;
    hdr.frameCount = frameCount;
    hdr.dataBytes = static_cast<uint16_t>(dataBytes);

    outPacket.assign(sizeof(AudioPacketHeader) + dataBytes, 0);
    std::memcpy(outPacket.data(), &hdr, sizeof(AudioPacketHeader));
    uint8_t* payload = outPacket.data() + sizeof(AudioPacketHeader);

    int32_t pred[2]{};
    int32_t idx[2]{};
    for (uint16_t c = 0; c < channels; ++c) {
        int16_t s0 = pcmSamples[c];
        int16_t s1 = (frameCount > 1) ? pcmSamples[channels + c] : s0;
        ImaAdpcmChHeader chHdr{};
        chHdr.pred = s0;
        chHdr.stepIndex = InitialImaStepIndex(s0, s1);
        chHdr.pad = 0;
        std::memcpy(payload + static_cast<size_t>(c) * sizeof(ImaAdpcmChHeader), &chHdr, sizeof(chHdr));
        pred[c] = s0;
        idx[c] = chHdr.stepIndex;
    }

    uint8_t* nibOut = payload + hdrChBytes;
    if (channels == 2) {
        for (uint16_t f = 1; f < frameCount; ++f) {
            uint8_t nL = EncodeImaNibble(pcmSamples[static_cast<size_t>(f) * 2 + 0], pred[0], idx[0]);
            uint8_t nR = EncodeImaNibble(pcmSamples[static_cast<size_t>(f) * 2 + 1], pred[1], idx[1]);
            nibOut[f - 1] = static_cast<uint8_t>((nL & 0x0Fu) | ((nR & 0x0Fu) << 4));
        }
    } else {
        for (uint16_t f = 1; f < frameCount; ++f) {
            uint8_t n = EncodeImaNibble(pcmSamples[f], pred[0], idx[0]);
            const size_t pos = f - 1;
            if ((pos & 1u) == 0u) {
                nibOut[pos >> 1] = (n & 0x0Fu);
            } else {
                nibOut[pos >> 1] |= static_cast<uint8_t>((n & 0x0Fu) << 4);
            }
        }
    }
    return true;
}

bool DecodePacketToPcm16(const uint8_t* data,
                         size_t len,
                         AudioPacketHeader& outHeader,
                         std::vector<int16_t>& outPcm16) {
    outPcm16.clear();
    if (!data || len < sizeof(AudioPacketHeader)) return false;

    std::memcpy(&outHeader, data, sizeof(AudioPacketHeader));
    if (outHeader.magic != kAudioUdpMagic) return false;
    if (outHeader.channels == 0 || outHeader.channels > 2 || outHeader.frameCount == 0 || outHeader.frameCount > 960) {
        return false;
    }
    if (outHeader.sampleRate < 8000 || outHeader.sampleRate > 192000) {
        return false;
    }

    if (outHeader.bitsPerSample == kAudioBitsPcm16) {
        const size_t expectedBytes = static_cast<size_t>(outHeader.frameCount) * outHeader.channels * sizeof(int16_t);
        if (outHeader.dataBytes != expectedBytes || len < sizeof(AudioPacketHeader) + expectedBytes) {
            return false;
        }
        const size_t sampleCount = static_cast<size_t>(outHeader.frameCount) * outHeader.channels;
        outPcm16.resize(sampleCount);
        std::memcpy(outPcm16.data(), data + sizeof(AudioPacketHeader), expectedBytes);
        return true;
    }

    if (outHeader.bitsPerSample == kAudioBitsImaAdpcm4) {
        const size_t hdrChBytes = static_cast<size_t>(outHeader.channels) * sizeof(ImaAdpcmChHeader);
        const size_t remFrames = (outHeader.frameCount > 1) ? static_cast<size_t>(outHeader.frameCount - 1) : 0u;
        const size_t nibbleBytes = (outHeader.channels == 2) ? remFrames : ((remFrames + 1u) / 2u);
        const size_t expectedBytes = hdrChBytes + nibbleBytes;
        if (outHeader.dataBytes != expectedBytes || len < sizeof(AudioPacketHeader) + expectedBytes) {
            return false;
        }

        const uint8_t* payload = data + sizeof(AudioPacketHeader);
        int32_t pred[2]{};
        int32_t idx[2]{};
        outPcm16.resize(static_cast<size_t>(outHeader.frameCount) * outHeader.channels);

        for (uint16_t c = 0; c < outHeader.channels; ++c) {
            ImaAdpcmChHeader chHdr{};
            std::memcpy(&chHdr, payload + static_cast<size_t>(c) * sizeof(ImaAdpcmChHeader), sizeof(chHdr));
            if (chHdr.stepIndex >= 89) {
                outPcm16.clear();
                return false;
            }
            pred[c] = chHdr.pred;
            idx[c] = chHdr.stepIndex;
            outPcm16[c] = chHdr.pred;
        }

        const uint8_t* nibIn = payload + hdrChBytes;
        if (outHeader.channels == 2) {
            for (uint16_t f = 1; f < outHeader.frameCount; ++f) {
                const uint8_t packed = nibIn[f - 1];
                outPcm16[static_cast<size_t>(f) * 2 + 0] = DecodeImaNibble(packed & 0x0Fu, pred[0], idx[0]);
                outPcm16[static_cast<size_t>(f) * 2 + 1] = DecodeImaNibble((packed >> 4) & 0x0Fu, pred[1], idx[1]);
            }
        } else {
            for (uint16_t f = 1; f < outHeader.frameCount; ++f) {
                const size_t pos = f - 1;
                const uint8_t packed = nibIn[pos >> 1];
                const uint8_t nib = ((pos & 1u) == 0u) ? (packed & 0x0Fu) : ((packed >> 4) & 0x0Fu);
                outPcm16[f] = DecodeImaNibble(nib, pred[0], idx[0]);
            }
        }
        return true;
    }

    return false;
}

} // namespace AudioCodec

namespace {

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT ({00000003-0000-0010-8000-00aa00389b71})
constexpr GUID kSubFormatIeeeFloat = {
    0x00000003u, 0x0000u, 0x0010u, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }
};

inline int16_t FloatToPcm16(float v) {
    float c = std::clamp(v, -1.0f, 1.0f);
    int scaled = static_cast<int>(std::lrintf(c * 32767.0f));
    return static_cast<int16_t>(std::clamp(scaled, -32768, 32767));
}

bool IsFloatFormat(const WAVEFORMATEX* wf) {
    if (!wf) return false;
    if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wf->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf);
        return IsEqualGUID(ext->SubFormat, kSubFormatIeeeFloat) != FALSE;
    }
    return false;
}

// Extracts stereo float samples (L, R) from an arbitrary WASAPI capture buffer.
void ExtractStereoFloat(const uint8_t* src,
                        uint32_t frames,
                        const WAVEFORMATEX* wf,
                        bool isSilent,
                        std::vector<float>& outStereo) {
    outStereo.resize(static_cast<size_t>(frames) * 2);
    if (isSilent || !src || !wf || wf->nChannels == 0) {
        std::fill(outStereo.begin(), outStereo.end(), 0.0f);
        return;
    }

    const uint16_t ch = wf->nChannels;
    const bool isFloat = IsFloatFormat(wf);
    const uint16_t bits = wf->wBitsPerSample;

    for (uint32_t i = 0; i < frames; ++i) {
        float l = 0.0f;
        float r = 0.0f;
        if (isFloat && bits == 32) {
            const float* f = reinterpret_cast<const float*>(src) + static_cast<size_t>(i) * ch;
            l = f[0];
            r = (ch >= 2) ? f[1] : f[0];
        } else if (!isFloat && bits == 16) {
            const int16_t* s = reinterpret_cast<const int16_t*>(src) + static_cast<size_t>(i) * ch;
            l = static_cast<float>(s[0]) / 32768.0f;
            r = static_cast<float>((ch >= 2) ? s[1] : s[0]) / 32768.0f;
        } else if (!isFloat && bits == 32) {
            const int32_t* s = reinterpret_cast<const int32_t*>(src) + static_cast<size_t>(i) * ch;
            l = static_cast<float>(s[0]) / 2147483648.0f;
            r = static_cast<float>((ch >= 2) ? s[1] : s[0]) / 2147483648.0f;
        }
        outStereo[static_cast<size_t>(i) * 2 + 0] = l;
        outStereo[static_cast<size_t>(i) * 2 + 1] = r;
    }
}

} // namespace

// ============================================================================
// AudioSender (Laptop WASAPI Loopback -> UDP 48219)
// ============================================================================

AudioSender::~AudioSender() {
    Stop();
}

bool AudioSender::Start(const std::string& targetIp, uint16_t port) {
    Stop();
    if (targetIp.empty() || port == 0) return false;
    m_targetIp = targetIp;
    m_port = port;
    m_running.store(true);
    m_thread = std::thread(&AudioSender::WorkerLoop, this);
    return true;
}

void AudioSender::Stop() {
    m_running.store(false);
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void AudioSender::SetCrypto(std::shared_ptr<SessionCrypto> crypto) {
    std::lock_guard<std::mutex> lk(m_cryptoMutex);
    m_crypto = std::move(crypto);
}

void AudioSender::WorkerLoop() {
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInited = SUCCEEDED(hrCom);

    DWORD taskIdx = 0;
    HANDLE hMmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);

    UdpSocket udp;
    if (!udp.Bind(0, false)) {
        if (hMmcss) AvRevertMmThreadCharacteristics(hMmcss);
        if (comInited) CoUninitialize();
        m_running.store(false);
        return;
    }
    udp.SetBufferSizes(65536, 16384);

    std::vector<float> stereoIn;
    std::vector<int16_t> pcmQueue;
    pcmQueue.reserve(kAudioPacketFrames * kAudioChannels * 4);
    std::vector<uint8_t> pktBuf;
    std::vector<uint8_t> encBuf;
    uint32_t seq = 1;
    uint32_t consecutiveSilentPackets = 0;

    while (m_running.load()) {
        if (!m_enabled.load()) {
            Sleep(40);
            continue;
        }

        Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
        Microsoft::WRL::ComPtr<IMMDevice> device;
        Microsoft::WRL::ComPtr<IAudioClient> client;
        Microsoft::WRL::ComPtr<IAudioCaptureClient> capture;

        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
        if (SUCCEEDED(hr) && enumerator) {
            hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        }
        if (SUCCEEDED(hr) && device) {
            hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(client.GetAddressOf()));
        }
        WAVEFORMATEX* mixFmt = nullptr;
        if (SUCCEEDED(hr) && client) {
            hr = client->GetMixFormat(&mixFmt);
        }
        if (SUCCEEDED(hr) && mixFmt) {
            // 20 ms shared-mode loopback buffer
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                    AUDCLNT_STREAMFLAGS_LOOPBACK,
                                    200000, // 20 ms in 100ns units
                                    0,
                                    mixFmt,
                                    nullptr);
        }
        if (SUCCEEDED(hr) && client) {
            hr = client->GetService(IID_PPV_ARGS(&capture));
        }
        if (FAILED(hr) || !capture || !mixFmt) {
            if (mixFmt) CoTaskMemFree(mixFmt);
            Sleep(500);
            continue;
        }

        const uint32_t srcRate = mixFmt->nSamplesPerSec ? mixFmt->nSamplesPerSec : kAudioSampleRate;
        const double step = static_cast<double>(srcRate) / static_cast<double>(kAudioSampleRate);
        double fracPos = 0.0;
        float prevL = 0.0f;
        float prevR = 0.0f;
        pcmQueue.clear();
        consecutiveSilentPackets = 0;

        if (SUCCEEDED(client->Start())) {
            Logger::Instance().Info("AUDIO_SEND",
                L"WASAPI Loopback audio capture started (" + std::to_wstring(srcRate) + L" Hz -> 48000 Hz Stereo)");

            while (m_running.load() && m_enabled.load()) {
                UINT32 pktFrames = 0;
                hr = capture->GetNextPacketSize(&pktFrames);
                if (FAILED(hr)) break; // Device invalidated / default endpoint changed

                if (pktFrames == 0) {
                    Sleep(2);
                    continue;
                }

                while (pktFrames > 0 && m_running.load() && m_enabled.load()) {
                    BYTE* data = nullptr;
                    UINT32 framesAvail = 0;
                    DWORD flags = 0;
                    hr = capture->GetBuffer(&data, &framesAvail, &flags, nullptr, nullptr);
                    if (FAILED(hr)) break;

                    const bool isSilent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
                    ExtractStereoFloat(data, framesAvail, mixFmt, isSilent, stereoIn);
                    capture->ReleaseBuffer(framesAvail);

                    if (srcRate == kAudioSampleRate) {
                        for (uint32_t i = 0; i < framesAvail; ++i) {
                            pcmQueue.push_back(FloatToPcm16(stereoIn[static_cast<size_t>(i) * 2 + 0]));
                            pcmQueue.push_back(FloatToPcm16(stereoIn[static_cast<size_t>(i) * 2 + 1]));
                        }
                    } else if (framesAvail > 0) {
                        // Linear resampler from srcRate -> 48000 Hz
                        while (fracPos < static_cast<double>(framesAvail)) {
                            const int idx0 = static_cast<int>(std::floor(fracPos));
                            const float alpha = static_cast<float>(fracPos - static_cast<double>(idx0));
                            float l0 = (idx0 < 0) ? prevL : stereoIn[static_cast<size_t>(idx0) * 2 + 0];
                            float r0 = (idx0 < 0) ? prevR : stereoIn[static_cast<size_t>(idx0) * 2 + 1];
                            int idx1 = idx0 + 1;
                            float l1 = (idx1 < static_cast<int>(framesAvail)) ? stereoIn[static_cast<size_t>(idx1) * 2 + 0] : l0;
                            float r1 = (idx1 < static_cast<int>(framesAvail)) ? stereoIn[static_cast<size_t>(idx1) * 2 + 1] : r0;
                            pcmQueue.push_back(FloatToPcm16(l0 + (l1 - l0) * alpha));
                            pcmQueue.push_back(FloatToPcm16(r0 + (r1 - r0) * alpha));
                            fracPos += step;
                        }
                        prevL = stereoIn[static_cast<size_t>(framesAvail - 1) * 2 + 0];
                        prevR = stereoIn[static_cast<size_t>(framesAvail - 1) * 2 + 1];
                        fracPos -= static_cast<double>(framesAvail);
                    }

                    const size_t pktSamples = static_cast<size_t>(kAudioPacketFrames) * kAudioChannels;
                    size_t offset = 0;
                    while (pcmQueue.size() - offset >= pktSamples) {
                        const int16_t* chunk = pcmQueue.data() + offset;
                        if (AudioCodec::IsSilencePcm16(chunk, pktSamples)) {
                            ++consecutiveSilentPackets;
                        } else {
                            consecutiveSilentPackets = 0;
                        }
                        // Silence gating: after 200 ms (40 packets) of pure silence, stop sending to save Wi-Fi airtime
                        if (consecutiveSilentPackets <= 40) {
                            const bool useAdpcm = m_compressionEnabled.load(std::memory_order_relaxed);
                            const bool serialized = useAdpcm
                                ? AudioCodec::SerializeAdpcmPacket(seq++, kAudioSampleRate, kAudioChannels, chunk, kAudioPacketFrames, pktBuf)
                                : AudioCodec::SerializePacket(seq++, kAudioSampleRate, kAudioChannels, chunk, kAudioPacketFrames, pktBuf);
                            if (serialized) {
                                std::shared_ptr<SessionCrypto> crypto;
                                {
                                    std::lock_guard<std::mutex> clk(m_cryptoMutex);
                                    crypto = m_crypto;
                                }
                                if (crypto && crypto->IsValid()) {
                                    if (crypto->EncryptUdpDatagram(CryptoChannel::AudioUdp, true, pktBuf.data(), pktBuf.size(), encBuf)) {
                                        udp.SendTo(m_targetIp, m_port, encBuf.data(), encBuf.size());
                                    }
                                } else {
                                    udp.SendTo(m_targetIp, m_port, pktBuf.data(), pktBuf.size());
                                }
                            }
                        }
                        offset += pktSamples;
                    }
                    if (offset > 0) {
                        pcmQueue.erase(pcmQueue.begin(), pcmQueue.begin() + static_cast<ptrdiff_t>(offset));
                    }

                    hr = capture->GetNextPacketSize(&pktFrames);
                    if (FAILED(hr)) break;
                }
            }

            client->Stop();
        }

        CoTaskMemFree(mixFmt);
        if (m_running.load() && m_enabled.load()) {
            Sleep(250);
        }
    }

    udp.Close();
    if (hMmcss) AvRevertMmThreadCharacteristics(hMmcss);
    if (comInited) CoUninitialize();
}

// ============================================================================
// Audio Output Device Enumeration & AudioReceiver (PC UDP 48219 -> WASAPI)
// ============================================================================

std::vector<AudioOutputDevice> EnumerateAudioOutputDevices() {
    std::vector<AudioOutputDevice> result;

    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInited = SUCCEEDED(hrCom);

    constexpr PROPERTYKEY kPkeyDeviceFriendlyName = {
        { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14
    };

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (SUCCEEDED(hr) && enumerator) {
        std::wstring defaultId;
        Microsoft::WRL::ComPtr<IMMDevice> defDev;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) && defDev) {
            LPWSTR defIdW = nullptr;
            if (SUCCEEDED(defDev->GetId(&defIdW)) && defIdW) {
                defaultId = defIdW;
                CoTaskMemFree(defIdW);
            }
        }

        Microsoft::WRL::ComPtr<IMMDeviceCollection> coll;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll)) && coll) {
            UINT count = 0;
            if (SUCCEEDED(coll->GetCount(&count))) {
                for (UINT i = 0; i < count; ++i) {
                    Microsoft::WRL::ComPtr<IMMDevice> dev;
                    if (FAILED(coll->Item(i, &dev)) || !dev) continue;

                    LPWSTR idW = nullptr;
                    if (FAILED(dev->GetId(&idW)) || !idW) continue;
                    std::wstring devId = idW;
                    CoTaskMemFree(idW);

                    std::wstring devName = devId;
                    Microsoft::WRL::ComPtr<IPropertyStore> props;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
                        PROPVARIANT var{};
                        PropVariantInit(&var);
                        if (SUCCEEDED(props->GetValue(kPkeyDeviceFriendlyName, &var))) {
                            if (var.vt == VT_LPWSTR && var.pwszVal && var.pwszVal[0] != L'\0') {
                                devName = var.pwszVal;
                            }
                        }
                        PropVariantClear(&var);
                    }

                    AudioOutputDevice entry;
                    entry.id = std::move(devId);
                    entry.name = std::move(devName);
                    entry.isDefault = (!defaultId.empty() && entry.id == defaultId);
                    result.push_back(std::move(entry));
                }
            }
        }
    }

    if (comInited) CoUninitialize();
    return result;
}

AudioReceiver::~AudioReceiver() {
    Stop();
}

void AudioReceiver::SetVolumePct(uint32_t pct) {
    m_volumePct.store(std::clamp<uint32_t>(pct, 0u, 100u));
}

void AudioReceiver::SetOutputDeviceId(const std::wstring& deviceId) {
    std::lock_guard<std::mutex> lk(m_deviceMutex);
    if (m_outputDeviceId != deviceId) {
        m_outputDeviceId = deviceId;
        m_deviceChangeGen.fetch_add(1, std::memory_order_release);
    }
}

std::wstring AudioReceiver::GetOutputDeviceId() const {
    std::lock_guard<std::mutex> lk(m_deviceMutex);
    return m_outputDeviceId;
}

void AudioReceiver::SetCrypto(std::shared_ptr<SessionCrypto> crypto) {
    std::lock_guard<std::mutex> lk(m_cryptoMutex);
    m_crypto = std::move(crypto);
}

bool AudioReceiver::Start(uint16_t listenPort) {
    Stop();
    m_listenPort = listenPort;
    if (!m_udp.Bind(m_listenPort, true)) {
        Logger::Instance().Warn("AUDIO_RECV", L"Failed to bind UDP audio port " + std::to_wstring(m_listenPort));
        return false;
    }
    m_udp.SetBufferSizes(16384, 131072);

    {
        std::lock_guard<std::mutex> lk(m_ringMutex);
        m_ring.assign(kRingCapacitySamples, 0);
        m_ringRead = 0;
        m_ringWrite = 0;
        m_ringCount = 0;
        m_lastPacketTick = 0;
    }

    m_running.store(true);
    m_recvThread = std::thread(&AudioReceiver::RecvLoop, this);
    m_renderThread = std::thread(&AudioReceiver::RenderLoop, this);
    return true;
}

void AudioReceiver::Stop() {
    m_running.store(false);
    m_udp.Close();
    if (m_recvThread.joinable()) m_recvThread.join();
    if (m_renderThread.joinable()) m_renderThread.join();
}

void AudioReceiver::RecvLoop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    uint8_t buf[2048];
    std::vector<uint8_t> decryptedBuf;
    std::vector<int16_t> decodedPcm;
    std::string senderIp;
    uint16_t senderPort = 0;

    while (m_running.load()) {
        int n = m_udp.RecvFrom(buf, sizeof(buf), senderIp, senderPort, 25);
        if (n <= 0) continue;
        if (!m_enabled.load()) continue;

        const uint8_t* parsePtr = buf;
        size_t parseLen = static_cast<size_t>(n);
        std::shared_ptr<SessionCrypto> crypto;
        {
            std::lock_guard<std::mutex> clk(m_cryptoMutex);
            crypto = m_crypto;
        }
        if (crypto && crypto->IsValid()) {
            if (!crypto->DecryptUdpDatagram(CryptoChannel::AudioUdp, true, parsePtr, parseLen, decryptedBuf)) {
                continue;
            }
            parsePtr = decryptedBuf.data();
            parseLen = decryptedBuf.size();
        }

        AudioPacketHeader hdr{};
        if (!AudioCodec::DecodePacketToPcm16(parsePtr, parseLen, hdr, decodedPcm)) continue;
        if (hdr.sampleRate != kAudioSampleRate || hdr.channels != kAudioChannels || decodedPcm.empty()) continue;

        const size_t sampleCount = decodedPcm.size();
        std::lock_guard<std::mutex> lk(m_ringMutex);
        m_lastPacketTick = GetTickCount64();

        // Keep latency bounded: if ring exceeds ~60 ms (2880 frames = 5760 samples), trim to ~15 ms
        constexpr size_t kMaxBufferedSamples = 2880 * 2;
        constexpr size_t kTargetTrimSamples = 720 * 2;
        if (m_ringCount + sampleCount > kMaxBufferedSamples && m_ringCount > kTargetTrimSamples) {
            size_t drop = (m_ringCount - kTargetTrimSamples) & ~static_cast<size_t>(1);
            m_ringRead = (m_ringRead + drop) % kRingCapacitySamples;
            m_ringCount -= drop;
        }

        for (size_t i = 0; i < sampleCount && m_ringCount < kRingCapacitySamples; ++i) {
            m_ring[m_ringWrite] = decodedPcm[i];
            m_ringWrite = (m_ringWrite + 1) % kRingCapacitySamples;
            ++m_ringCount;
        }
    }
}

void AudioReceiver::RenderLoop() {
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInited = SUCCEEDED(hrCom);

    DWORD taskIdx = 0;
    HANDLE hMmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);

    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = kAudioChannels;
    wf.nSamplesPerSec = kAudioSampleRate;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = static_cast<WORD>(wf.nChannels * (wf.wBitsPerSample / 8));
    wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
    wf.cbSize = 0;

    while (m_running.load()) {
        if (!m_enabled.load()) {
            Sleep(50);
            continue;
        }

        const uint64_t devGen = m_deviceChangeGen.load(std::memory_order_acquire);
        const std::wstring targetDevId = GetOutputDeviceId();

        Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
        Microsoft::WRL::ComPtr<IMMDevice> device;
        Microsoft::WRL::ComPtr<IAudioClient> client;
        Microsoft::WRL::ComPtr<IAudioRenderClient> render;

        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
        if (SUCCEEDED(hr) && enumerator) {
            if (!targetDevId.empty()) {
                hr = enumerator->GetDevice(targetDevId.c_str(), &device);
                if (FAILED(hr) || !device) {
                    hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
                }
            } else {
                hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
            }
        }
        if (SUCCEEDED(hr) && device) {
            hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(client.GetAddressOf()));
        }
        if (SUCCEEDED(hr) && client) {
            const DWORD streamFlags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags, 250000, 0, &wf, nullptr);
        }
        UINT32 bufferFrames = 0;
        if (SUCCEEDED(hr) && client) {
            hr = client->GetBufferSize(&bufferFrames);
        }
        if (SUCCEEDED(hr) && client) {
            hr = client->GetService(IID_PPV_ARGS(&render));
        }
        if (FAILED(hr) || !render || bufferFrames == 0) {
            Sleep(500);
            continue;
        }

        if (SUCCEEDED(client->Start())) {
            Logger::Instance().Info("AUDIO_RECV", L"WASAPI audio playback active (48000 Hz Stereo)");
            while (m_running.load() && m_enabled.load() &&
                   m_deviceChangeGen.load(std::memory_order_acquire) == devGen) {
                UINT32 padding = 0;
                hr = client->GetCurrentPadding(&padding);
                if (FAILED(hr)) break;

                UINT32 availFrames = (bufferFrames > padding) ? (bufferFrames - padding) : 0;
                if (availFrames < 120) {
                    Sleep(2);
                    continue;
                }

                BYTE* dst = nullptr;
                hr = render->GetBuffer(availFrames, &dst);
                if (FAILED(hr) || !dst) break;

                auto* outSamples = reinterpret_cast<int16_t*>(dst);
                const size_t wantSamples = static_cast<size_t>(availFrames) * kAudioChannels;
                const bool muted = m_muted.load();
                const uint32_t volPct = m_volumePct.load();

                size_t copied = 0;
                {
                    std::lock_guard<std::mutex> lk(m_ringMutex);
                    const size_t take = std::min(wantSamples, m_ringCount) & ~static_cast<size_t>(1);
                    if (muted || volPct == 0) {
                        m_ringRead = (m_ringRead + take) % kRingCapacitySamples;
                        m_ringCount -= take;
                        std::memset(outSamples, 0, wantSamples * sizeof(int16_t));
                        copied = wantSamples;
                    } else {
                        for (size_t i = 0; i < take; ++i) {
                            int32_t s = m_ring[m_ringRead];
                            m_ringRead = (m_ringRead + 1) % kRingCapacitySamples;
                            if (volPct < 100) {
                                s = (s * static_cast<int32_t>(volPct)) / 100;
                            }
                            outSamples[i] = static_cast<int16_t>(s);
                        }
                        m_ringCount -= take;
                        copied = take;
                    }
                }
                if (copied < wantSamples) {
                    std::memset(outSamples + copied, 0, (wantSamples - copied) * sizeof(int16_t));
                }

                hr = render->ReleaseBuffer(availFrames, 0);
                if (FAILED(hr)) break;
            }
            client->Stop();
        }

        if (m_running.load() && m_enabled.load() &&
            m_deviceChangeGen.load(std::memory_order_acquire) == devGen) {
            Sleep(250);
        }
    }

    if (hMmcss) AvRevertMmThreadCharacteristics(hMmcss);
    if (comInited) CoUninitialize();
}

} // namespace s2p
