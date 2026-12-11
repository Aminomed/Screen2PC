#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace s2p {

enum class NetworkQualityLevel : uint8_t {
    Good    = 0,
    Warning = 1,
    Poor    = 2
};

inline NetworkQualityLevel ComputeNetworkQuality(double jitterMs,
                                                 uint64_t recentFecRecovered,
                                                 uint64_t recentFramesDropped) {
    if (recentFramesDropped > 0 || jitterMs >= 12.0) {
        return NetworkQualityLevel::Poor;
    }
    if (recentFecRecovered >= 8 || jitterMs >= 4.0) {
        return NetworkQualityLevel::Warning;
    }
    return NetworkQualityLevel::Good;
}

inline const wchar_t* NetworkQualityLabel(NetworkQualityLevel lvl, bool english) {
    switch (lvl) {
    case NetworkQualityLevel::Good:    return english ? L"Excellent" : L"Exzellent";
    case NetworkQualityLevel::Warning: return english ? L"Wi-Fi Jitter" : L"WLAN-Jitter";
    case NetworkQualityLevel::Poor:    return english ? L"Packet Loss" : L"Paketverlust";
    default:                           return L"OK";
    }
}

class JitterEstimator {
public:
    void Reset() {
        m_initialized = false;
        m_lastArrivalMs = 0.0;
        m_jitterMs = 0.0;
    }

    // Updates RFC-3550-style smoothed inter-arrival jitter in milliseconds.
    // If expectedIntervalMs <= 0, uses the previous inter-arrival delta as baseline.
    void Update(double arrivalMs, double expectedIntervalMs = 0.0) {
        if (!m_initialized) {
            m_initialized = true;
            m_lastArrivalMs = arrivalMs;
            m_lastGapMs = expectedIntervalMs;
            return;
        }
        double gap = arrivalMs - m_lastArrivalMs;
        m_lastArrivalMs = arrivalMs;
        if (gap < 0.0) gap = 0.0;

        // Ignore idle gaps (> 120 ms) when estimating stream pacing jitter
        if (gap > 120.0) {
            m_lastGapMs = expectedIntervalMs;
            return;
        }

        double ref = (expectedIntervalMs > 0.0) ? expectedIntervalMs : m_lastGapMs;
        if (ref > 0.0) {
            double d = std::abs(gap - ref);
            m_jitterMs += (d - m_jitterMs) * (1.0 / 16.0);
        }
        if (expectedIntervalMs <= 0.0) {
            m_lastGapMs = (m_lastGapMs <= 0.0) ? gap : (m_lastGapMs * 0.85 + gap * 0.15);
        }
    }

    double JitterMs() const { return m_jitterMs; }

private:
    bool   m_initialized = false;
    double m_lastArrivalMs = 0.0;
    double m_lastGapMs = 0.0;
    double m_jitterMs = 0.0;
};

enum class FecRedundancyLevel : uint8_t {
    Minimal = 0, // Lowest Wi-Fi/LAN airtime overhead for pristine networks
    Normal  = 1, // Balanced default RS-FEC parity
    High    = 2  // Heavy loss protection on noisy Wi-Fi
};

inline uint64_t ComputeAdaptiveTransferLimitBps(bool streamingActive,
                                                NetworkQualityLevel quality,
                                                double jitterMs,
                                                double streamMbps) {
    if (!streamingActive) {
        return 0; // Uncapped when no real-time video stream is running
    }
    if (quality == NetworkQualityLevel::Poor) {
        return 2ULL * 1024ULL * 1024ULL; // 2 MB/s emergency cap to protect KVM/video latency
    }
    if (quality == NetworkQualityLevel::Warning) {
        return 6ULL * 1024ULL * 1024ULL; // 6 MB/s during Wi-Fi jitter / FEC burst
    }
    if (streamMbps >= 60.0 || jitterMs >= 2.5) {
        return 16ULL * 1024ULL * 1024ULL; // 16 MB/s headroom cap while heavy video is active
    }
    return 25ULL * 1024ULL * 1024ULL; // 25 MB/s smooth QoS cap on healthy LAN/Wi-Fi
}

class AdaptiveFecController {
public:
    static constexpr uint32_t kStepDownCleanWindowsRequired = 6;

    void Reset() {
        m_level = FecRedundancyLevel::Normal;
        m_cleanWindows = 0;
    }

    FecRedundancyLevel Level() const { return m_level; }

    FecRedundancyLevel Update(NetworkQualityLevel quality,
                              double jitterMs,
                              uint64_t fecRecoveredDelta,
                              uint64_t fecDroppedDelta) {
        // Escalate immediately when packet drops or severe jitter occur
        if (quality == NetworkQualityLevel::Poor || fecDroppedDelta > 0) {
            m_level = FecRedundancyLevel::High;
            m_cleanWindows = 0;
            return m_level;
        }
        if (quality == NetworkQualityLevel::Warning || fecRecoveredDelta >= 4) {
            if (m_level == FecRedundancyLevel::Minimal) {
                m_level = FecRedundancyLevel::Normal;
            }
            m_cleanWindows = 0;
            return m_level;
        }

        // Step down slowly only after sustained clean 1-second windows (hysteresis)
        if (quality == NetworkQualityLevel::Good && jitterMs < 3.0 &&
            fecRecoveredDelta == 0 && fecDroppedDelta == 0) {
            if (++m_cleanWindows >= kStepDownCleanWindowsRequired) {
                m_cleanWindows = 0;
                if (m_level == FecRedundancyLevel::High) {
                    m_level = FecRedundancyLevel::Normal;
                } else if (m_level == FecRedundancyLevel::Normal) {
                    m_level = FecRedundancyLevel::Minimal;
                }
            }
        } else {
            m_cleanWindows = 0;
        }
        return m_level;
    }

private:
    FecRedundancyLevel m_level = FecRedundancyLevel::Normal;
    uint32_t m_cleanWindows = 0;
};

} // namespace s2p
