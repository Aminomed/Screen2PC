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

} // namespace s2p
