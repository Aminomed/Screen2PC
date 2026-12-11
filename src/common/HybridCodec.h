#pragma once
#include <cstdint>

namespace s2p {

enum class HybridActiveMode : uint8_t {
    Video    = 0,
    Lossless = 1
};

struct HybridDecision {
    HybridActiveMode mode = HybridActiveMode::Video;
    bool switchedToLossless = false;
    bool switchedToVideo = false;
};

// Coordinates automatic switching between GPU video (HEVC / H.264) for fluid motion
// and pixel-perfect DLT3 QOI / XOR+LZ4 lossless mode for crisp static & text-editing UI.
class HybridCodecController {
public:
    static constexpr double   kLowChangeTileRatio    = 0.03; // <= 3% changed tiles = light UI / typing
    static constexpr double   kHighMotionTileRatio   = 0.22; // >= 22% changed tiles = scroll / video
    static constexpr uint64_t kIdleSettleDelayMs     = 220;
    static constexpr uint64_t kLowChangeSettleDelayMs = 500;
    static constexpr uint32_t kMotionReturnStreak    = 2;

    void Reset() {
        m_mode = HybridActiveMode::Video;
        m_hasStart = false;
        m_lastHighMotionMs = 0;
        m_lowChangeSinceMs = 0;
        m_highMotionStreak = 0;
    }

    HybridActiveMode Mode() const { return m_mode; }

    HybridDecision Update(uint64_t nowMs, bool hasNewImage, uint32_t changedTiles, uint32_t totalTiles) {
        HybridDecision d{};
        if (!m_hasStart) {
            m_hasStart = true;
            m_lastHighMotionMs = nowMs;
        }

        const double ratio = (totalTiles > 0)
            ? (static_cast<double>(changedTiles) / static_cast<double>(totalTiles))
            : 0.0;

        if (m_mode == HybridActiveMode::Video) {
            if (hasNewImage && changedTiles > 0) {
                if (ratio > kLowChangeTileRatio) {
                    m_lastHighMotionMs = nowMs;
                    m_lowChangeSinceMs = 0;
                } else {
                    if (m_lowChangeSinceMs == 0) {
                        m_lowChangeSinceMs = nowMs;
                    } else if (nowMs >= m_lowChangeSinceMs &&
                               (nowMs - m_lowChangeSinceMs) >= kLowChangeSettleDelayMs) {
                        m_mode = HybridActiveMode::Lossless;
                        m_lowChangeSinceMs = 0;
                        m_highMotionStreak = 0;
                        d.switchedToLossless = true;
                    }
                }
            } else {
                if (nowMs >= m_lastHighMotionMs &&
                    (nowMs - m_lastHighMotionMs) >= kIdleSettleDelayMs) {
                    m_mode = HybridActiveMode::Lossless;
                    m_lowChangeSinceMs = 0;
                    m_highMotionStreak = 0;
                    d.switchedToLossless = true;
                }
            }
        } else {
            if (hasNewImage && changedTiles > 0 && ratio >= kHighMotionTileRatio) {
                ++m_highMotionStreak;
                if (m_highMotionStreak >= kMotionReturnStreak) {
                    m_mode = HybridActiveMode::Video;
                    m_lastHighMotionMs = nowMs;
                    m_lowChangeSinceMs = 0;
                    m_highMotionStreak = 0;
                    d.switchedToVideo = true;
                }
            } else {
                m_highMotionStreak = 0;
            }
        }

        d.mode = m_mode;
        return d;
    }

private:
    HybridActiveMode m_mode = HybridActiveMode::Video;
    bool m_hasStart = false;
    uint64_t m_lastHighMotionMs = 0;
    uint64_t m_lowChangeSinceMs = 0;
    uint32_t m_highMotionStreak = 0;
};

} // namespace s2p
