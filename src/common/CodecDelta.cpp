#include "CodecDelta.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>

#if defined(_M_X64) || defined(_M_IX86)
#include <intrin.h>
#include <immintrin.h>
#endif

namespace s2p {

struct DeltaSliceExecutor {
    uint32_t workerCount = 1;
    std::vector<std::thread> workers;
    std::mutex mtx;
    std::condition_variable cvStart;
    std::condition_variable cvDone;
    bool exitFlag = false;
    uint64_t generation = 0;
    size_t taskCount = 0;
    std::atomic<size_t> nextTask{ 0 };
    std::atomic<size_t> remaining{ 0 };
    std::function<void(size_t, size_t)> activeFn;

    DeltaSliceExecutor() {
        uint32_t hc = std::thread::hardware_concurrency();
        workerCount = std::clamp<uint32_t>(hc == 0 ? 2u : hc, 1u, 4u);
    }

    ~DeltaSliceExecutor() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            exitFlag = true;
            ++generation;
        }
        cvStart.notify_all();
        for (auto& t : workers) {
            if (t.joinable()) t.join();
        }
    }

    void EnsureStarted() {
        if (!workers.empty() || workerCount <= 1) return;
        for (uint32_t slot = 1; slot < workerCount; ++slot) {
            workers.emplace_back([this, slot]() { WorkerLoop(slot); });
        }
    }

    void WorkerLoop(size_t slot) {
        uint64_t seenGen = 0;
        for (;;) {
            std::function<void(size_t, size_t)> fnCopy;
            size_t countCopy = 0;
            {
                std::unique_lock<std::mutex> lk(mtx);
                cvStart.wait(lk, [&]() { return exitFlag || generation != seenGen; });
                if (exitFlag) break;
                seenGen = generation;
                fnCopy = activeFn;
                countCopy = taskCount;
            }
            while (true) {
                size_t idx = nextTask.fetch_add(1, std::memory_order_relaxed);
                if (idx >= countCopy) break;
                fnCopy(idx, slot);
            }
            if (remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                std::lock_guard<std::mutex> lk(mtx);
                cvDone.notify_one();
            }
        }
    }

    template <typename Fn>
    void Run(size_t count, Fn&& fn) {
        if (count == 0) return;
        if (count == 1 || workerCount <= 1) {
            for (size_t i = 0; i < count; ++i) fn(i, 0);
            return;
        }
        EnsureStarted();
        const size_t activeWorkers = workers.size();
        {
            std::lock_guard<std::mutex> lk(mtx);
            activeFn = std::forward<Fn>(fn);
            taskCount = count;
            nextTask.store(0, std::memory_order_release);
            remaining.store(activeWorkers, std::memory_order_release);
            ++generation;
        }
        cvStart.notify_all();

        while (true) {
            size_t idx = nextTask.fetch_add(1, std::memory_order_relaxed);
            if (idx >= count) break;
            activeFn(idx, 0);
        }

        std::unique_lock<std::mutex> lk(mtx);
        cvDone.wait(lk, [&]() { return remaining.load(std::memory_order_acquire) == 0; });
        activeFn = nullptr;
    }
};

namespace {

bool DetectAvx2Runtime() {
#if defined(_M_X64) || defined(_M_IX86)
    int cpuInfo[4]{};
    __cpuid(cpuInfo, 0);
    if (cpuInfo[0] < 7) return false;
    __cpuid(cpuInfo, 1);
    const bool hasOsXsave = (cpuInfo[2] & (1 << 27)) != 0;
    const bool hasAvx     = (cpuInfo[2] & (1 << 28)) != 0;
    if (!hasOsXsave || !hasAvx) return false;
    const unsigned long long xcr0 = _xgetbv(0);
    if ((xcr0 & 0x6ull) != 0x6ull) return false;
    __cpuidex(cpuInfo, 7, 0);
    return (cpuInfo[1] & (1 << 5)) != 0;
#else
    return false;
#endif
}

bool HasAvx2Support() {
    static const bool s_avx2 = DetectAvx2Runtime();
    return s_avx2;
}

#if defined(_M_X64) || defined(_M_IX86)
__declspec(noinline) bool RowsDifferAvx2(const uint8_t* a, const uint8_t* b, size_t bytes) {
    size_t i = 0;
    while (i + 32 <= bytes) {
        __m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(a + i));
        __m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b + i));
        __m256i eq = _mm256_cmpeq_epi8(va, vb);
        if (_mm256_movemask_epi8(eq) != -1) {
            _mm256_zeroupper();
            return true;
        }
        i += 32;
    }
    _mm256_zeroupper();
    if (i < bytes) {
        return std::memcmp(a + i, b + i, bytes - i) != 0;
    }
    return false;
}

__declspec(noinline) void XorAndCopyRowAvx2(const uint8_t* srcRow,
                                            uint8_t* prevRow,
                                            uint8_t* xorRow,
                                            size_t rowBytes) {
    size_t b = 0;
    while (b + 32 <= rowBytes) {
        __m256i sv = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(srcRow + b));
        __m256i pv = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(prevRow + b));
        __m256i xv = _mm256_xor_si256(sv, pv);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(xorRow + b), xv);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(prevRow + b), sv);
        b += 32;
    }
    _mm256_zeroupper();
    for (; b + 8 <= rowBytes; b += 8) {
        uint64_t sv, pv;
        std::memcpy(&sv, srcRow + b, 8);
        std::memcpy(&pv, prevRow + b, 8);
        uint64_t xv = sv ^ pv;
        std::memcpy(xorRow + b, &xv, 8);
        std::memcpy(prevRow + b, &sv, 8);
    }
    for (; b < rowBytes; ++b) {
        xorRow[b] = srcRow[b] ^ prevRow[b];
        prevRow[b] = srcRow[b];
    }
}

__declspec(noinline) void XorApplyRowAvx2(uint8_t* dstRow, const uint8_t* xorRow, size_t rowBytes) {
    size_t b = 0;
    while (b + 32 <= rowBytes) {
        __m256i dv = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dstRow + b));
        __m256i xv = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(xorRow + b));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dstRow + b), _mm256_xor_si256(dv, xv));
        b += 32;
    }
    _mm256_zeroupper();
    for (; b + 8 <= rowBytes; b += 8) {
        uint64_t dv, xv;
        std::memcpy(&dv, dstRow + b, 8);
        std::memcpy(&xv, xorRow + b, 8);
        dv ^= xv;
        std::memcpy(dstRow + b, &dv, 8);
    }
    for (; b < rowBytes; ++b) {
        dstRow[b] ^= xorRow[b];
    }
}
#endif

inline bool RowsDifferFast(const uint8_t* a, const uint8_t* b, size_t bytes, bool useAvx2) {
#if defined(_M_X64) || defined(_M_IX86)
    if (useAvx2 && bytes >= 32) {
        return RowsDifferAvx2(a, b, bytes);
    }
#else
    (void)useAvx2;
#endif
    return std::memcmp(a, b, bytes) != 0;
}

inline void XorAndCopyRowFast(const uint8_t* srcRow, uint8_t* prevRow, uint8_t* xorRow, size_t rowBytes, bool useAvx2) {
#if defined(_M_X64) || defined(_M_IX86)
    if (useAvx2 && rowBytes >= 32) {
        XorAndCopyRowAvx2(srcRow, prevRow, xorRow, rowBytes);
        return;
    }
#else
    (void)useAvx2;
#endif
    size_t b = 0;
    for (; b + 8 <= rowBytes; b += 8) {
        uint64_t sv, pv;
        std::memcpy(&sv, srcRow + b, 8);
        std::memcpy(&pv, prevRow + b, 8);
        uint64_t xv = sv ^ pv;
        std::memcpy(xorRow + b, &xv, 8);
        std::memcpy(prevRow + b, &sv, 8);
    }
    for (; b < rowBytes; ++b) {
        xorRow[b] = srcRow[b] ^ prevRow[b];
        prevRow[b] = srcRow[b];
    }
}

inline void XorApplyRowFast(uint8_t* dstRow, const uint8_t* xorRow, size_t rowBytes, bool useAvx2) {
#if defined(_M_X64) || defined(_M_IX86)
    if (useAvx2 && rowBytes >= 32) {
        XorApplyRowAvx2(dstRow, xorRow, rowBytes);
        return;
    }
#else
    (void)useAvx2;
#endif
    size_t b = 0;
    for (; b + 8 <= rowBytes; b += 8) {
        uint64_t dv, xv;
        std::memcpy(&dv, dstRow + b, 8);
        std::memcpy(&xv, xorRow + b, 8);
        dv ^= xv;
        std::memcpy(dstRow + b, &dv, 8);
    }
    for (; b < rowBytes; ++b) {
        dstRow[b] ^= xorRow[b];
    }
}

bool AreRectsDisjoint(const std::vector<DeltaRect>& rects) {
    for (size_t i = 0; i < rects.size(); ++i) {
        const auto& a = rects[i];
        const uint64_t ax1 = static_cast<uint64_t>(a.x) + a.w;
        const uint64_t ay1 = static_cast<uint64_t>(a.y) + a.h;
        for (size_t j = i + 1; j < rects.size(); ++j) {
            const auto& b = rects[j];
            const uint64_t bx1 = static_cast<uint64_t>(b.x) + b.w;
            const uint64_t by1 = static_cast<uint64_t>(b.y) + b.h;
            if (a.x < bx1 && ax1 > b.x && a.y < by1 && ay1 > b.y) {
                return false;
            }
        }
    }
    return true;
}

constexpr uint32_t kDeltaMagicV1 = 0x444C5431; // "DLT1" (legacy RLE)
constexpr uint32_t kDeltaMagicV2 = 0x444C5432; // "DLT2" (LZ4 + XOR + MoveRects + FastMotion)
constexpr uint32_t kDeltaMagicV3 = 0x444C5433; // "DLT3" (Hybrid QOI + LZ4 + XOR + MoveRects)
constexpr uint32_t kTileSize     = 64;

enum DeltaRectFlags : uint8_t {
    kRectEncodingRawLz4      = 0, // Raw BGRA pixels compressed with LZ4
    kRectEncodingXorLz4      = 1, // XOR against m_prevFrame compressed with LZ4
    kRectEncodingSub2x2Lz4   = 2, // 2x2 subsampled BGRA compressed with LZ4 (fast motion burst)
    kRectEncodingRawUncomp   = 3, // Raw BGRA uncompressed fallback
    kRectEncodingQoi         = 4, // Lossless QOI (Quite OK Image) encoded BGRA
};

#pragma pack(push, 1)
struct DeltaBlobHeaderV1 {
    uint32_t magic;
    uint32_t width;
    uint32_t height;
    uint32_t rectCount;
    uint8_t  isKeyframe;
    uint8_t  pad[3];
};

struct DeltaRectHeaderV1 {
    uint32_t x;
    uint32_t y;
    uint32_t w;
    uint32_t h;
    uint32_t compressedBytes;
};

struct DeltaBlobHeaderV2 {
    uint32_t magic;
    uint32_t width;
    uint32_t height;
    uint32_t rectCount;
    uint16_t moveCount;
    uint8_t  isKeyframe;
    uint8_t  flags; // bit 0 = usedFastMotion
};

struct DeltaMoveRectWire {
    uint16_t srcX;
    uint16_t srcY;
    uint16_t dstX;
    uint16_t dstY;
    uint16_t w;
    uint16_t h;
};

struct DeltaRectHeaderV2 {
    uint16_t x;
    uint16_t y;
    uint16_t w;
    uint16_t h;
    uint8_t  encoding; // DeltaRectFlags
    uint8_t  pad[3];
    uint32_t uncompressedBytes;
    uint32_t compressedBytes;
};
#pragma pack(pop)

// ============================================================================
// Pure C++20 QOI (Quite OK Image) Lossless BGRA Rect Codec
// ============================================================================

struct QoiRgba {
    uint8_t b;
    uint8_t g;
    uint8_t r;
    uint8_t a;
};

inline uint32_t QoiColorHash(const QoiRgba& px) {
    return (static_cast<uint32_t>(px.r) * 3u +
            static_cast<uint32_t>(px.g) * 5u +
            static_cast<uint32_t>(px.b) * 7u +
            static_cast<uint32_t>(px.a) * 11u) & 63u;
}

void EncodeQoiRectBgra(const uint8_t* srcBase,
                       uint32_t srcStride,
                       uint8_t* prevBase,
                       uint32_t prevFrameWidth,
                       uint32_t rx,
                       uint32_t ry,
                       uint32_t rw,
                       uint32_t rh,
                       std::vector<uint8_t>& outQoi) {
    const size_t totalPixels = static_cast<size_t>(rw) * rh;
    outQoi.clear();
    outQoi.reserve(totalPixels * 2 + 16);

    QoiRgba index[64]{};
    QoiRgba prev{ 0, 0, 0, 255 };
    uint32_t run = 0;
    size_t pxPos = 0;

    for (uint32_t row = 0; row < rh; ++row) {
        const uint8_t* srcRow = srcBase + static_cast<size_t>(ry + row) * srcStride + static_cast<size_t>(rx) * 4u;
        uint8_t* prevRow = prevBase + (static_cast<size_t>(ry + row) * prevFrameWidth + rx) * 4u;
        std::memcpy(prevRow, srcRow, static_cast<size_t>(rw) * 4u);

        for (uint32_t col = 0; col < rw; ++col) {
            const uint8_t* p = srcRow + static_cast<size_t>(col) * 4u;
            const QoiRgba px{ p[0], p[1], p[2], p[3] };
            ++pxPos;

            if (px.b == prev.b && px.g == prev.g && px.r == prev.r && px.a == prev.a) {
                ++run;
                if (run == 62 || pxPos == totalPixels) {
                    outQoi.push_back(static_cast<uint8_t>(0xC0u | (run - 1u)));
                    run = 0;
                }
            } else {
                if (run > 0) {
                    outQoi.push_back(static_cast<uint8_t>(0xC0u | (run - 1u)));
                    run = 0;
                }
                const uint32_t hash = QoiColorHash(px);
                const QoiRgba& idxPx = index[hash];
                if (idxPx.b == px.b && idxPx.g == px.g && idxPx.r == px.r && idxPx.a == px.a) {
                    outQoi.push_back(static_cast<uint8_t>(hash));
                } else {
                    index[hash] = px;
                    if (px.a == prev.a) {
                        const int dr = static_cast<int>(static_cast<int8_t>(px.r - prev.r));
                        const int dg = static_cast<int>(static_cast<int8_t>(px.g - prev.g));
                        const int db = static_cast<int>(static_cast<int8_t>(px.b - prev.b));
                        const int vg_r = dr - dg;
                        const int vg_b = db - dg;

                        if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) {
                            outQoi.push_back(static_cast<uint8_t>(
                                0x40u | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2)));
                        } else if (dg >= -32 && dg <= 31 &&
                                   vg_r >= -8 && vg_r <= 7 &&
                                   vg_b >= -8 && vg_b <= 7) {
                            outQoi.push_back(static_cast<uint8_t>(0x80u | (dg + 32)));
                            outQoi.push_back(static_cast<uint8_t>(((vg_r + 8) << 4) | (vg_b + 8)));
                        } else {
                            outQoi.push_back(0xFEu);
                            outQoi.push_back(px.b);
                            outQoi.push_back(px.g);
                            outQoi.push_back(px.r);
                        }
                    } else {
                        outQoi.push_back(0xFFu);
                        outQoi.push_back(px.b);
                        outQoi.push_back(px.g);
                        outQoi.push_back(px.r);
                        outQoi.push_back(px.a);
                    }
                }
                prev = px;
            }
        }
    }
}

bool DecodeQoiRectBgra(const uint8_t* data,
                       size_t dataBytes,
                       uint8_t* dstBase,
                       uint32_t dstFrameWidth,
                       uint32_t rx,
                       uint32_t ry,
                       uint32_t rw,
                       uint32_t rh) {
    QoiRgba index[64]{};
    QoiRgba px{ 0, 0, 0, 255 };
    size_t pos = 0;
    uint32_t run = 0;

    for (uint32_t row = 0; row < rh; ++row) {
        uint8_t* dstRow = dstBase + (static_cast<size_t>(ry + row) * dstFrameWidth + rx) * 4u;
        for (uint32_t col = 0; col < rw; ++col) {
            if (run > 0) {
                --run;
            } else {
                if (pos >= dataBytes) return false;
                const uint8_t b1 = data[pos++];
                if (b1 == 0xFEu) {
                    if (pos + 3 > dataBytes) return false;
                    px.b = data[pos++];
                    px.g = data[pos++];
                    px.r = data[pos++];
                } else if (b1 == 0xFFu) {
                    if (pos + 4 > dataBytes) return false;
                    px.b = data[pos++];
                    px.g = data[pos++];
                    px.r = data[pos++];
                    px.a = data[pos++];
                } else if ((b1 & 0xC0u) == 0x00u) {
                    px = index[b1];
                } else if ((b1 & 0xC0u) == 0x40u) {
                    px.r = static_cast<uint8_t>(static_cast<int>(px.r) + ((b1 >> 4) & 0x03) - 2);
                    px.g = static_cast<uint8_t>(static_cast<int>(px.g) + ((b1 >> 2) & 0x03) - 2);
                    px.b = static_cast<uint8_t>(static_cast<int>(px.b) + (b1 & 0x03) - 2);
                } else if ((b1 & 0xC0u) == 0x80u) {
                    if (pos >= dataBytes) return false;
                    const uint8_t b2 = data[pos++];
                    const int vg = static_cast<int>(b1 & 0x3F) - 32;
                    px.r = static_cast<uint8_t>(static_cast<int>(px.r) + vg - 8 + ((b2 >> 4) & 0x0F));
                    px.g = static_cast<uint8_t>(static_cast<int>(px.g) + vg);
                    px.b = static_cast<uint8_t>(static_cast<int>(px.b) + vg - 8 + (b2 & 0x0F));
                } else {
                    run = (b1 & 0x3Fu); // remaining copies after writing this pixel
                }
                index[QoiColorHash(px)] = px;
            }
            uint8_t* dstPx = dstRow + static_cast<size_t>(col) * 4u;
            dstPx[0] = px.b;
            dstPx[1] = px.g;
            dstPx[2] = px.r;
            dstPx[3] = px.a;
        }
    }
    return run == 0 && pos == dataBytes;
}

// ============================================================================
// Self-contained Fast LZ4 Block Compressor & Decompressor (bounds-checked)
// ============================================================================
inline uint32_t ReadU32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

constexpr uint32_t kLz4HashBits = 12;
constexpr size_t   kLz4HashSize = (1u << kLz4HashBits);

inline uint32_t HashLz4(uint32_t val) {
    return (val * 2654435761U) >> (32 - kLz4HashBits);
}

void CompressLz4Block(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out, std::vector<uint32_t>& hashTable) {
    out.clear();
    if (srcSize == 0) return;

    out.reserve(srcSize + (srcSize / 255) + 16);

    if (srcSize < 16) {
        uint8_t token = static_cast<uint8_t>(srcSize << 4);
        out.push_back(token);
        out.insert(out.end(), src, src + srcSize);
        return;
    }

    if (hashTable.size() != kLz4HashSize) {
        hashTable.assign(kLz4HashSize, 0);
    } else {
        std::memset(hashTable.data(), 0, kLz4HashSize * sizeof(uint32_t));
    }
    const uint8_t* const srcEnd = src + srcSize;
    const uint8_t* const matchLimit = srcEnd - 5;
    const uint8_t* const mflimit = srcEnd - 12;

    const uint8_t* ip = src;
    const uint8_t* anchor = src;
    ++ip;

    while (ip < mflimit) {
        const uint8_t* match = nullptr;
        uint32_t step = 1;
        uint32_t searchMatchNb = 1U << 6;

        do {
            uint32_t h = HashLz4(ReadU32(ip));
            uint32_t refIdx = hashTable[h];
            hashTable[h] = static_cast<uint32_t>(ip - src);
            match = src + refIdx;

            if (refIdx < static_cast<uint32_t>(ip - src) &&
                (ip - match) <= 0xFFFF &&
                ReadU32(match) == ReadU32(ip)) {
                break;
            }
            ip += step;
            step = (searchMatchNb++ >> 6);
        } while (ip < mflimit);

        if (ip >= mflimit) break;

        // Expand match backwards if possible
        while (ip > anchor && match > src && ip[-1] == match[-1]) {
            --ip;
            --match;
        }

        size_t litLen = static_cast<size_t>(ip - anchor);
        size_t tokenIdx = out.size();
        out.push_back(0); // placeholder for token

        if (litLen >= 15) {
            size_t rem = litLen - 15;
            while (rem >= 255) {
                out.push_back(255);
                rem -= 255;
            }
            out.push_back(static_cast<uint8_t>(rem));
        }
        out.insert(out.end(), anchor, anchor + litLen);

        uint16_t offset = static_cast<uint16_t>(ip - match);
        out.push_back(static_cast<uint8_t>(offset & 0xFF));
        out.push_back(static_cast<uint8_t>((offset >> 8) & 0xFF));

        ip += 4;
        match += 4;
        while (ip < matchLimit && *ip == *match) {
            ++ip;
            ++match;
        }
        size_t matchLen = static_cast<size_t>(ip - (anchor + litLen) - 4);
        uint8_t token = static_cast<uint8_t>((std::min<size_t>(litLen, 15) << 4) | std::min<size_t>(matchLen, 15));
        out[tokenIdx] = token;

        if (matchLen >= 15) {
            size_t rem = matchLen - 15;
            while (rem >= 255) {
                out.push_back(255);
                rem -= 255;
            }
            out.push_back(static_cast<uint8_t>(rem));
        }

        anchor = ip;
        if (ip < mflimit) {
            hashTable[HashLz4(ReadU32(ip - 2))] = static_cast<uint32_t>(ip - 2 - src);
        }
    }

    // Emit trailing literals
    size_t lastLit = static_cast<size_t>(srcEnd - anchor);
    uint8_t token = static_cast<uint8_t>(std::min<size_t>(lastLit, 15) << 4);
    out.push_back(token);
    if (lastLit >= 15) {
        size_t rem = lastLit - 15;
        while (rem >= 255) {
            out.push_back(255);
            rem -= 255;
        }
        out.push_back(static_cast<uint8_t>(rem));
    }
    out.insert(out.end(), anchor, srcEnd);
}

bool DecompressLz4Block(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t expectedDstSize) {
    if (expectedDstSize == 0) return srcSize == 0;
    const uint8_t* ip = src;
    const uint8_t* const ipEnd = src + srcSize;
    uint8_t* op = dst;
    uint8_t* const opEnd = dst + expectedDstSize;

    while (ip < ipEnd) {
        uint8_t token = *ip++;
        size_t litLen = token >> 4;
        if (litLen == 15) {
            uint8_t s = 0;
            do {
                if (ip >= ipEnd) return false;
                s = *ip++;
                litLen += s;
            } while (s == 255);
        }

        if (litLen > static_cast<size_t>(ipEnd - ip) ||
            litLen > static_cast<size_t>(opEnd - op)) {
            return false;
        }
        if (litLen > 0) {
            std::memcpy(op, ip, litLen);
            ip += litLen;
            op += litLen;
        }

        if (ip >= ipEnd) break;

        if (ipEnd - ip < 2) return false;
        uint16_t offset = static_cast<uint16_t>(ip[0] | (static_cast<uint16_t>(ip[1]) << 8));
        ip += 2;
        if (offset == 0 || offset > static_cast<size_t>(op - dst)) {
            return false;
        }

        size_t matchLen = (token & 0x0F) + 4;
        if ((token & 0x0F) == 15) {
            uint8_t s = 0;
            do {
                if (ip >= ipEnd) return false;
                s = *ip++;
                matchLen += s;
            } while (s == 255);
        }

        if (matchLen > static_cast<size_t>(opEnd - op)) {
            return false;
        }

        const uint8_t* match = op - offset;
        if (offset >= matchLen) {
            std::memcpy(op, match, matchLen);
            op += matchLen;
        } else if (offset == 4) {
            uint32_t pat;
            std::memcpy(&pat, match, 4);
            while (matchLen >= 4) {
                std::memcpy(op, &pat, 4);
                op += 4;
                matchLen -= 4;
            }
            while (matchLen-- > 0) {
                *op++ = *match++;
            }
        } else {
            while (matchLen-- > 0) {
                *op++ = *match++;
            }
        }
    }

    return op == opEnd && ip == ipEnd;
}

// Legacy V1 RLE decompressor for backward compatibility
bool DecompressPixelsRle(const uint8_t* src, size_t srcBytes, uint32_t* dst, size_t expectedPixels) {
    size_t pos = 0;
    size_t outIdx = 0;
    while (pos < srcBytes && outIdx < expectedPixels) {
        uint8_t ctrl = src[pos++];
        size_t count = static_cast<size_t>(ctrl & 0x7F) + 1;
        if (outIdx + count > expectedPixels) return false;
        if (ctrl & 0x80) {
            if (pos + 4 > srcBytes) return false;
            uint32_t px = 0;
            std::memcpy(&px, src + pos, 4);
            pos += 4;
            for (size_t k = 0; k < count; ++k) {
                dst[outIdx++] = px;
            }
        } else {
            size_t bytesNeeded = count * 4;
            if (pos + bytesNeeded > srcBytes) return false;
            std::memcpy(&dst[outIdx], src + pos, bytesNeeded);
            pos += bytesNeeded;
            outIdx += count;
        }
    }
    return outIdx == expectedPixels && pos == srcBytes;
}

void ApplyMoveRectInPlace(uint8_t* frame, uint32_t width, uint32_t height,
                          const DeltaMoveRect& mv, std::vector<uint8_t>& scratch) {
    if (mv.w == 0 || mv.h == 0) return;
    if (static_cast<uint64_t>(mv.srcX) + mv.w > width ||
        static_cast<uint64_t>(mv.srcY) + mv.h > height ||
        static_cast<uint64_t>(mv.dstX) + mv.w > width ||
        static_cast<uint64_t>(mv.dstY) + mv.h > height) {
        return;
    }
    if (mv.srcX == mv.dstX && mv.srcY == mv.dstY) return;

    size_t rowBytes = static_cast<size_t>(mv.w) * 4;
    scratch.resize(rowBytes * mv.h);
    for (uint32_t r = 0; r < mv.h; ++r) {
        const uint8_t* s = frame + (static_cast<size_t>(mv.srcY + r) * width + mv.srcX) * 4;
        std::memcpy(scratch.data() + static_cast<size_t>(r) * rowBytes, s, rowBytes);
    }
    for (uint32_t r = 0; r < mv.h; ++r) {
        uint8_t* d = frame + (static_cast<size_t>(mv.dstY + r) * width + mv.dstX) * 4;
        std::memcpy(d, scratch.data() + static_cast<size_t>(r) * rowBytes, rowBytes);
    }
}

} // namespace

std::vector<DeltaRect> DeltaEncoder::MergeAndBoundRects(const std::vector<DeltaRect>& rects,
                                                        uint32_t frameW,
                                                        uint32_t frameH,
                                                        size_t maxRects) {
    std::vector<DeltaRect> out;
    out.reserve(std::min<size_t>(rects.size(), maxRects));

    for (const auto& r : rects) {
        uint32_t x0 = std::min(r.x, frameW);
        uint32_t y0 = std::min(r.y, frameH);
        uint32_t x1 = static_cast<uint32_t>(std::min<uint64_t>(static_cast<uint64_t>(r.x) + r.w, frameW));
        uint32_t y1 = static_cast<uint32_t>(std::min<uint64_t>(static_cast<uint64_t>(r.y) + r.h, frameH));
        if (x1 <= x0 || y1 <= y0) continue;

        DeltaRect cur{x0, y0, x1 - x0, y1 - y0};
        bool merged = false;
        for (auto& ex : out) {
            uint32_t exR = ex.x + ex.w;
            uint32_t exB = ex.y + ex.h;
            uint32_t curR = cur.x + cur.w;
            uint32_t curB = cur.y + cur.h;

            // Merge if overlapping or within 16 px and union doesn't bloat area excessively
            if (cur.x <= exR + 16 && curR + 16 >= ex.x &&
                cur.y <= exB + 16 && curB + 16 >= ex.y) {
                uint32_t ux0 = std::min(ex.x, cur.x);
                uint32_t uy0 = std::min(ex.y, cur.y);
                uint32_t ux1 = std::max(exR, curR);
                uint32_t uy1 = std::max(exB, curB);
                uint64_t unionArea = static_cast<uint64_t>(ux1 - ux0) * (uy1 - uy0);
                uint64_t sumArea = static_cast<uint64_t>(ex.w) * ex.h + static_cast<uint64_t>(cur.w) * cur.h;
                if (unionArea <= sumArea + 64 * 64 || out.size() >= maxRects) {
                    ex = {ux0, uy0, ux1 - ux0, uy1 - uy0};
                    merged = true;
                    break;
                }
            }
        }
        if (!merged) {
            out.push_back(cur);
        }
    }

    // If still above maxRects, iteratively merge the pair with minimal area increase
    while (out.size() > maxRects && maxRects > 0) {
        size_t bestI = 0, bestJ = 1;
        uint64_t bestCost = UINT64_MAX;
        for (size_t i = 0; i < out.size(); ++i) {
            for (size_t j = i + 1; j < out.size(); ++j) {
                uint32_t ux0 = std::min(out[i].x, out[j].x);
                uint32_t uy0 = std::min(out[i].y, out[j].y);
                uint32_t ux1 = std::max(out[i].x + out[i].w, out[j].x + out[j].w);
                uint32_t uy1 = std::max(out[i].y + out[i].h, out[j].y + out[j].h);
                uint64_t unionArea = static_cast<uint64_t>(ux1 - ux0) * (uy1 - uy0);
                uint64_t sumArea = static_cast<uint64_t>(out[i].w) * out[i].h + static_cast<uint64_t>(out[j].w) * out[j].h;
                uint64_t cost = (unionArea > sumArea) ? (unionArea - sumArea) : 0;
                if (cost < bestCost) {
                    bestCost = cost;
                    bestI = i;
                    bestJ = j;
                }
            }
        }
        uint32_t ux0 = std::min(out[bestI].x, out[bestJ].x);
        uint32_t uy0 = std::min(out[bestI].y, out[bestJ].y);
        uint32_t ux1 = std::max(out[bestI].x + out[bestI].w, out[bestJ].x + out[bestJ].w);
        uint32_t uy1 = std::max(out[bestI].y + out[bestI].h, out[bestJ].y + out[bestJ].h);
        out[bestI] = {ux0, uy0, ux1 - ux0, uy1 - uy0};
        out.erase(out.begin() + static_cast<ptrdiff_t>(bestJ));
    }

    return out;
}

DeltaEncoder::DeltaEncoder() : m_pool(std::make_unique<DeltaSliceExecutor>()) {}
DeltaEncoder::~DeltaEncoder() = default;

bool DeltaEncoder::IsAvx2Enabled() {
    return HasAvx2Support();
}

uint32_t DeltaEncoder::SliceWorkerCount() {
    uint32_t hc = std::thread::hardware_concurrency();
    return std::clamp<uint32_t>(hc == 0 ? 2u : hc, 1u, 4u);
}

void DeltaEncoder::Reset() {
    m_width = 0;
    m_height = 0;
    m_prevFrame.clear();
}

bool DeltaEncoder::Encode(const uint8_t* bgraFrame,
                          uint32_t width,
                          uint32_t height,
                          uint32_t strideBytes,
                          const std::vector<DeltaRect>& hints,
                          bool forceKeyframe,
                          std::vector<uint8_t>& outPayload,
                          bool& outIsKeyframe,
                          const std::vector<DeltaMoveRect>& moveRects,
                          bool allowFastMotion,
                          bool* outUsedFastMotion) {
    if (outUsedFastMotion) *outUsedFastMotion = false;
    if (!bgraFrame || width == 0 || height == 0 ||
        width > 16384 || height > 16384 ||
        static_cast<uint64_t>(width) * height > 64ULL * 1024ULL * 1024ULL ||
        static_cast<uint64_t>(strideBytes) < static_cast<uint64_t>(width) * 4) {
        return false;
    }

    const bool useAvx2 = HasAvx2Support();
    const bool dimChanged = (width != m_width || height != m_height ||
                             m_prevFrame.size() != static_cast<size_t>(width) * height * 4);
    outIsKeyframe = forceKeyframe || dimChanged;

    if (dimChanged) {
        m_width = width;
        m_height = height;
        m_prevFrame.assign(static_cast<size_t>(width) * height * 4, 0);
    }

    // Apply moveRects to our internal m_prevFrame first (unless keyframe)
    std::vector<DeltaMoveRect> validMoves;
    if (!outIsKeyframe && !moveRects.empty()) {
        validMoves.reserve(std::min<size_t>(moveRects.size(), 256));
        for (const auto& mv : moveRects) {
            if (mv.w == 0 || mv.h == 0) continue;
            if (static_cast<uint64_t>(mv.srcX) + mv.w <= width &&
                static_cast<uint64_t>(mv.srcY) + mv.h <= height &&
                static_cast<uint64_t>(mv.dstX) + mv.w <= width &&
                static_cast<uint64_t>(mv.dstY) + mv.h <= height) {
                ApplyMoveRectInPlace(m_prevFrame.data(), width, height, mv, m_scratchMove);
                validMoves.push_back(mv);
                if (validMoves.size() >= 256) break;
            }
        }
    }

    std::vector<DeltaRect> rects;
    if (outIsKeyframe) {
        rects.push_back({0, 0, width, height});
    } else {
        const uint32_t tilesX = (width + kTileSize - 1) / kTileSize;
        const uint32_t tilesY = (height + kTileSize - 1) / kTileSize;
        m_dirtyGrid.assign(static_cast<size_t>(tilesX) * tilesY, 0);

        auto scanTileRange = [&](uint32_t tx0, uint32_t ty0, uint32_t tx1, uint32_t ty1) {
            for (uint32_t tyIdx = ty0; tyIdx < ty1; ++tyIdx) {
                uint32_t py = tyIdx * kTileSize;
                uint32_t th = std::min(kTileSize, height - py);
                for (uint32_t txIdx = tx0; txIdx < tx1; ++txIdx) {
                    const size_t cell = static_cast<size_t>(tyIdx) * tilesX + txIdx;
                    if (m_dirtyGrid[cell]) continue;
                    uint32_t px = txIdx * kTileSize;
                    uint32_t tw = std::min(kTileSize, width - px);
                    const size_t rowBytes = static_cast<size_t>(tw) * 4;
                    bool dirty = false;
                    for (uint32_t row = 0; row < th; ++row) {
                        const uint8_t* curRow = bgraFrame + static_cast<size_t>(py + row) * strideBytes + static_cast<size_t>(px) * 4;
                        const uint8_t* prevRow = m_prevFrame.data() + (static_cast<size_t>(py + row) * width + px) * 4;
                        if (RowsDifferFast(curRow, prevRow, rowBytes, useAvx2)) {
                            dirty = true;
                            break;
                        }
                    }
                    if (dirty) {
                        m_dirtyGrid[cell] = 1;
                    }
                }
            }
        };

        if (!hints.empty()) {
            std::vector<DeltaRect> mergedHints = MergeAndBoundRects(hints, width, height, 32);
            for (const auto& hr : mergedHints) {
                uint32_t tx0 = hr.x / kTileSize;
                uint32_t ty0 = hr.y / kTileSize;
                uint32_t tx1 = (std::min(width, hr.x + hr.w) + kTileSize - 1) / kTileSize;
                uint32_t ty1 = (std::min(height, hr.y + hr.h) + kTileSize - 1) / kTileSize;
                scanTileRange(tx0, ty0, tx1, ty1);
            }
        } else {
            scanTileRange(0, 0, tilesX, tilesY);
        }

        // O(tiles) horizontal run coalescing + exact vertical run merging
        for (uint32_t tyIdx = 0; tyIdx < tilesY; ++tyIdx) {
            uint32_t py = tyIdx * kTileSize;
            uint32_t th = std::min(kTileSize, height - py);
            const uint8_t* gridRow = m_dirtyGrid.data() + static_cast<size_t>(tyIdx) * tilesX;
            uint32_t txIdx = 0;
            while (txIdx < tilesX) {
                if (!gridRow[txIdx]) {
                    ++txIdx;
                    continue;
                }
                uint32_t runStart = txIdx;
                while (txIdx < tilesX && gridRow[txIdx]) {
                    ++txIdx;
                }
                uint32_t rx = runStart * kTileSize;
                uint32_t rxEnd = std::min(width, txIdx * kTileSize);
                uint32_t rw = rxEnd - rx;
                bool mergedVert = false;
                for (auto it = rects.rbegin(); it != rects.rend(); ++it) {
                    if (it->y + it->h == py && it->x == rx && it->w == rw) {
                        it->h += th;
                        mergedVert = true;
                        break;
                    }
                    if (it->y + it->h < py) break;
                }
                if (!mergedVert) {
                    rects.push_back({rx, py, rw, th});
                }
            }
        }
        if (rects.size() > 32) {
            rects = MergeAndBoundRects(rects, width, height, 32);
        }
    }

    uint64_t dirtyArea = 0;
    for (const auto& r : rects) {
        dirtyArea += static_cast<uint64_t>(r.w) * r.h;
    }
    const uint64_t totalArea = static_cast<uint64_t>(width) * height;
    const bool useFastMotion = (!outIsKeyframe && allowFastMotion &&
                                totalArea > 0 && (dirtyArea * 100ULL >= totalArea * 35ULL));
    if (outUsedFastMotion) *outUsedFastMotion = useFastMotion;

    const bool preferQoi = (outIsKeyframe ||
                           (!useFastMotion && totalArea > 0 && (dirtyArea * 100ULL >= totalArea * 20ULL)));

    const uint32_t workers = m_pool ? m_pool->workerCount : 1u;
    std::vector<DeltaRect> workRects;
    workRects.reserve(rects.size() + 4);
    for (const auto& r : rects) {
        const uint64_t area = static_cast<uint64_t>(r.w) * r.h;
        if (workers > 1 && r.h >= 256 && area >= 256ULL * 256ULL) {
            const uint32_t nSlices = std::min<uint32_t>(workers, r.h / 128u);
            if (nSlices >= 2) {
                uint32_t curY = r.y;
                const uint32_t baseH = r.h / nSlices;
                uint32_t remH = r.h % nSlices;
                for (uint32_t s = 0; s < nSlices; ++s) {
                    uint32_t sh = baseH + (remH > 0 ? 1u : 0u);
                    if (remH > 0) --remH;
                    if (sh > 0) {
                        workRects.push_back(DeltaRect{ r.x, curY, r.w, sh });
                        curY += sh;
                    }
                }
                continue;
            }
        }
        workRects.push_back(r);
    }

    outPayload.clear();
    outPayload.resize(sizeof(DeltaBlobHeaderV2) + validMoves.size() * sizeof(DeltaMoveRectWire));

    for (size_t i = 0; i < validMoves.size(); ++i) {
        DeltaMoveRectWire mw{};
        mw.srcX = static_cast<uint16_t>(validMoves[i].srcX);
        mw.srcY = static_cast<uint16_t>(validMoves[i].srcY);
        mw.dstX = static_cast<uint16_t>(validMoves[i].dstX);
        mw.dstY = static_cast<uint16_t>(validMoves[i].dstY);
        mw.w    = static_cast<uint16_t>(validMoves[i].w);
        mw.h    = static_cast<uint16_t>(validMoves[i].h);
        std::memcpy(outPayload.data() + sizeof(DeltaBlobHeaderV2) + i * sizeof(DeltaMoveRectWire), &mw, sizeof(mw));
    }

    auto encodeSingleRect = [&](const DeltaRect& r,
                                std::vector<uint8_t>& scratchRaw,
                                std::vector<uint8_t>& scratchCompressed,
                                std::vector<uint32_t>& lz4Hash,
                                DeltaRectHeaderV2& outRh,
                                bool& outUsedQoi) {
        outUsedQoi = false;
        const size_t fullBytes = static_cast<size_t>(r.w) * r.h * 4;
        DeltaRectFlags encoding = outIsKeyframe ? kRectEncodingRawLz4 : kRectEncodingXorLz4;
        size_t uncompBytes = fullBytes;
        const uint8_t* payloadData = nullptr;
        size_t payloadLen = 0;

        if (useFastMotion && r.w >= 4 && r.h >= 4) {
            encoding = kRectEncodingSub2x2Lz4;
            uint32_t sw = (r.w + 1) / 2;
            uint32_t sh = (r.h + 1) / 2;
            uncompBytes = static_cast<size_t>(sw) * sh * 4;
            scratchRaw.resize(uncompBytes);
            uint32_t* dstPx = reinterpret_cast<uint32_t*>(scratchRaw.data());

            for (uint32_t sy = 0; sy < sh; ++sy) {
                uint32_t y0 = std::min(r.h - 1, sy * 2);
                const uint32_t* srcRow0 = reinterpret_cast<const uint32_t*>(
                    bgraFrame + static_cast<size_t>(r.y + y0) * strideBytes + static_cast<size_t>(r.x) * 4);
                for (uint32_t sx = 0; sx < sw; ++sx) {
                    uint32_t x0 = std::min(r.w - 1, sx * 2);
                    dstPx[static_cast<size_t>(sy) * sw + sx] = srcRow0[x0];
                }
            }

            // Reconstruct the exact 2x2-expanded pixels into m_prevFrame so encoder & decoder stay 100% in sync!
            for (uint32_t row = 0; row < r.h; ++row) {
                uint32_t* dstPrev = reinterpret_cast<uint32_t*>(
                    m_prevFrame.data() + (static_cast<size_t>(r.y + row) * width + r.x) * 4);
                const uint32_t* subRow = dstPx + static_cast<size_t>(row / 2) * sw;
                for (uint32_t col = 0; col < r.w; ++col) {
                    dstPrev[col] = subRow[col / 2];
                }
            }
            CompressLz4Block(scratchRaw.data(), uncompBytes, scratchCompressed, lz4Hash);
            payloadData = scratchCompressed.data();
            payloadLen = scratchCompressed.size();
        } else if (preferQoi && fullBytes >= 64) {
            EncodeQoiRectBgra(bgraFrame, strideBytes, m_prevFrame.data(), width, r.x, r.y, r.w, r.h, scratchCompressed);
            if (scratchCompressed.size() < fullBytes) {
                encoding = kRectEncodingQoi;
                payloadData = scratchCompressed.data();
                payloadLen = scratchCompressed.size();
                outUsedQoi = true;
            } else {
                encoding = kRectEncodingRawUncomp;
                scratchRaw.resize(fullBytes);
                for (uint32_t row = 0; row < r.h; ++row) {
                    const uint8_t* srcRow = bgraFrame + static_cast<size_t>(r.y + row) * strideBytes + static_cast<size_t>(r.x) * 4;
                    std::memcpy(scratchRaw.data() + static_cast<size_t>(row) * r.w * 4, srcRow, static_cast<size_t>(r.w) * 4);
                }
                payloadData = scratchRaw.data();
                payloadLen = fullBytes;
            }
        } else {
            if (encoding == kRectEncodingXorLz4) {
                scratchRaw.resize(fullBytes);
                const size_t rowBytes = static_cast<size_t>(r.w) * 4;
                for (uint32_t row = 0; row < r.h; ++row) {
                    const uint8_t* srcRow = bgraFrame + static_cast<size_t>(r.y + row) * strideBytes + static_cast<size_t>(r.x) * 4;
                    uint8_t* prevRow = m_prevFrame.data() + (static_cast<size_t>(r.y + row) * width + r.x) * 4;
                    uint8_t* xorRow = scratchRaw.data() + static_cast<size_t>(row) * rowBytes;
                    XorAndCopyRowFast(srcRow, prevRow, xorRow, rowBytes, useAvx2);
                }
            } else {
                scratchRaw.resize(fullBytes);
                for (uint32_t row = 0; row < r.h; ++row) {
                    const uint8_t* srcRow = bgraFrame + static_cast<size_t>(r.y + row) * strideBytes + static_cast<size_t>(r.x) * 4;
                    uint8_t* prevRow = m_prevFrame.data() + (static_cast<size_t>(r.y + row) * width + r.x) * 4;
                    uint8_t* rawRow = scratchRaw.data() + static_cast<size_t>(row) * r.w * 4;
                    std::memcpy(prevRow, srcRow, static_cast<size_t>(r.w) * 4);
                    std::memcpy(rawRow, srcRow, static_cast<size_t>(r.w) * 4);
                }
            }

            CompressLz4Block(scratchRaw.data(), uncompBytes, scratchCompressed, lz4Hash);
            payloadData = scratchCompressed.data();
            payloadLen = scratchCompressed.size();

            if (payloadLen >= uncompBytes && encoding == kRectEncodingRawLz4) {
                encoding = kRectEncodingRawUncomp;
                payloadData = scratchRaw.data();
                payloadLen = uncompBytes;
            }
        }

        outRh = DeltaRectHeaderV2{};
        outRh.x = static_cast<uint16_t>(r.x);
        outRh.y = static_cast<uint16_t>(r.y);
        outRh.w = static_cast<uint16_t>(r.w);
        outRh.h = static_cast<uint16_t>(r.h);
        outRh.encoding = static_cast<uint8_t>(encoding);
        outRh.uncompressedBytes = static_cast<uint32_t>(uncompBytes);
        outRh.compressedBytes = static_cast<uint32_t>(payloadLen);

        // If caller wants bytes in a separate buffer, guarantee scratchCompressed holds the output
        if (payloadData != scratchCompressed.data()) {
            scratchCompressed.assign(payloadData, payloadData + payloadLen);
        }
    };

    bool usedAnyQoi = false;
    const bool runParallel = (workRects.size() >= 2 &&
                              dirtyArea >= 256ULL * 256ULL &&
                              workers > 1 &&
                              m_pool &&
                              AreRectsDisjoint(workRects));

    if (runParallel) {
        if (m_sliceScratch.size() < workers) {
            m_sliceScratch.resize(workers);
        }
        struct SliceOut {
            DeltaRectHeaderV2 hdr{};
            std::vector<uint8_t> bytes;
            bool usedQoi = false;
        };
        std::vector<SliceOut> sliceOuts(workRects.size());

        m_pool->Run(workRects.size(), [&](size_t idx, size_t slot) {
            auto& sc = m_sliceScratch[slot];
            auto& out = sliceOuts[idx];
            encodeSingleRect(workRects[idx], sc.raw, out.bytes, sc.lz4Hash, out.hdr, out.usedQoi);
        });

        for (const auto& out : sliceOuts) {
            if (out.usedQoi) usedAnyQoi = true;
            const size_t offset = outPayload.size();
            outPayload.resize(offset + sizeof(DeltaRectHeaderV2) + out.bytes.size());
            std::memcpy(outPayload.data() + offset, &out.hdr, sizeof(out.hdr));
            if (!out.bytes.empty()) {
                std::memcpy(outPayload.data() + offset + sizeof(out.hdr), out.bytes.data(), out.bytes.size());
            }
        }
    } else {
        for (const auto& r : workRects) {
            DeltaRectHeaderV2 rh{};
            bool rectUsedQoi = false;
            encodeSingleRect(r, m_scratchRaw, m_scratchCompressed, m_lz4Hash, rh, rectUsedQoi);
            if (rectUsedQoi) usedAnyQoi = true;

            const size_t offset = outPayload.size();
            outPayload.resize(offset + sizeof(DeltaRectHeaderV2) + rh.compressedBytes);
            std::memcpy(outPayload.data() + offset, &rh, sizeof(rh));
            if (rh.compressedBytes > 0) {
                std::memcpy(outPayload.data() + offset + sizeof(rh), m_scratchCompressed.data(), rh.compressedBytes);
            }
        }
    }

    DeltaBlobHeaderV2 bh{};
    bh.magic = usedAnyQoi ? kDeltaMagicV3 : kDeltaMagicV2;
    bh.width = width;
    bh.height = height;
    bh.rectCount = static_cast<uint32_t>(workRects.size());
    bh.moveCount = static_cast<uint16_t>(validMoves.size());
    bh.isKeyframe = outIsKeyframe ? 1 : 0;
    bh.flags = useFastMotion ? 1 : 0;
    std::memcpy(outPayload.data(), &bh, sizeof(bh));

    return true;
}

DeltaDecoder::DeltaDecoder() : m_pool(std::make_unique<DeltaSliceExecutor>()) {}
DeltaDecoder::~DeltaDecoder() = default;

void DeltaDecoder::Reset() {
    m_width = 0;
    m_height = 0;
    m_frame.clear();
    m_lastBounds = {0, 0, 0, 0};
    m_lastFastMotion = false;
}

bool DeltaDecoder::Decode(const uint8_t* payload,
                          size_t payloadSize,
                          uint32_t expectedWidth,
                          uint32_t expectedHeight) {
    if (!payload || payloadSize < sizeof(uint32_t)) return false;

    const bool useAvx2 = HasAvx2Support();
    uint32_t magic = 0;
    std::memcpy(&magic, payload, sizeof(uint32_t));

    if (magic == kDeltaMagicV1) {
        if (payloadSize < sizeof(DeltaBlobHeaderV1)) return false;
        DeltaBlobHeaderV1 bh{};
        std::memcpy(&bh, payload, sizeof(bh));
        if (bh.width == 0 || bh.height == 0 ||
            bh.width > 16384 || bh.height > 16384 ||
            static_cast<uint64_t>(bh.width) * bh.height > 64ULL * 1024ULL * 1024ULL) {
            return false;
        }
        if (expectedWidth != 0 && (bh.width != expectedWidth || bh.height != expectedHeight)) {
            return false;
        }
        if (m_width != bh.width || m_height != bh.height || m_frame.size() != static_cast<size_t>(bh.width) * bh.height * 4) {
            m_width = bh.width;
            m_height = bh.height;
            m_frame.assign(static_cast<size_t>(m_width) * m_height * 4, 0);
        }
        size_t pos = sizeof(DeltaBlobHeaderV1);
        if (static_cast<uint64_t>(bh.rectCount) * sizeof(DeltaRectHeaderV1) > payloadSize - pos) {
            return false;
        }
        std::vector<uint32_t> linearPixels;
        uint32_t minX = m_width, minY = m_height, maxX = 0, maxY = 0;
        for (uint32_t i = 0; i < bh.rectCount; ++i) {
            if (payloadSize - pos < sizeof(DeltaRectHeaderV1)) return false;
            DeltaRectHeaderV1 rh{};
            std::memcpy(&rh, payload + pos, sizeof(rh));
            pos += sizeof(rh);
            if (rh.compressedBytes > payloadSize - pos || rh.w == 0 || rh.h == 0) return false;
            if (static_cast<uint64_t>(rh.x) + rh.w > m_width ||
                static_cast<uint64_t>(rh.y) + rh.h > m_height) {
                return false;
            }
            size_t pxCount = static_cast<size_t>(rh.w) * rh.h;
            linearPixels.resize(pxCount);
            if (!DecompressPixelsRle(payload + pos, rh.compressedBytes, linearPixels.data(), pxCount)) {
                return false;
            }
            pos += rh.compressedBytes;
            for (uint32_t row = 0; row < rh.h; ++row) {
                uint8_t* dstRow = m_frame.data() + (static_cast<size_t>(rh.y + row) * m_width + rh.x) * 4;
                std::memcpy(dstRow, &linearPixels[static_cast<size_t>(row) * rh.w], static_cast<size_t>(rh.w) * 4);
            }
            minX = std::min(minX, rh.x);
            minY = std::min(minY, rh.y);
            maxX = std::max(maxX, rh.x + rh.w);
            maxY = std::max(maxY, rh.y + rh.h);
        }
        if (maxX > minX && maxY > minY) {
            m_lastBounds = {minX, minY, maxX - minX, maxY - minY};
        } else {
            m_lastBounds = {0, 0, 0, 0};
        }
        m_lastFastMotion = false;
        return pos == payloadSize;
    }

    if ((magic != kDeltaMagicV2 && magic != kDeltaMagicV3) || payloadSize < sizeof(DeltaBlobHeaderV2)) {
        return false;
    }

    DeltaBlobHeaderV2 bh{};
    std::memcpy(&bh, payload, sizeof(bh));
    if (bh.width == 0 || bh.height == 0 ||
        bh.width > 16384 || bh.height > 16384 ||
        static_cast<uint64_t>(bh.width) * bh.height > 64ULL * 1024ULL * 1024ULL) {
        return false;
    }
    if (expectedWidth != 0 && (bh.width != expectedWidth || bh.height != expectedHeight)) {
        return false;
    }

    if (m_width != bh.width || m_height != bh.height || m_frame.size() != static_cast<size_t>(bh.width) * bh.height * 4) {
        m_width = bh.width;
        m_height = bh.height;
        m_frame.assign(static_cast<size_t>(m_width) * m_height * 4, 0);
    }

    size_t pos = sizeof(DeltaBlobHeaderV2);
    size_t movesBytes = static_cast<size_t>(bh.moveCount) * sizeof(DeltaMoveRectWire);
    if (movesBytes > payloadSize - pos) return false;

    uint32_t minX = m_width, minY = m_height, maxX = 0, maxY = 0;

    for (uint16_t m = 0; m < bh.moveCount; ++m) {
        DeltaMoveRectWire mw{};
        std::memcpy(&mw, payload + pos, sizeof(mw));
        pos += sizeof(mw);
        if (mw.w == 0 || mw.h == 0 ||
            static_cast<uint64_t>(mw.srcX) + mw.w > m_width ||
            static_cast<uint64_t>(mw.srcY) + mw.h > m_height ||
            static_cast<uint64_t>(mw.dstX) + mw.w > m_width ||
            static_cast<uint64_t>(mw.dstY) + mw.h > m_height) {
            return false;
        }
        DeltaMoveRect mv{mw.srcX, mw.srcY, mw.dstX, mw.dstY, mw.w, mw.h};
        ApplyMoveRectInPlace(m_frame.data(), m_width, m_height, mv, m_scratchMove);
        minX = std::min<uint32_t>(minX, mw.dstX);
        minY = std::min<uint32_t>(minY, mw.dstY);
        maxX = std::max<uint32_t>(maxX, static_cast<uint32_t>(mw.dstX) + mw.w);
        maxY = std::max<uint32_t>(maxY, static_cast<uint32_t>(mw.dstY) + mw.h);
    }

    if (static_cast<uint64_t>(bh.rectCount) * sizeof(DeltaRectHeaderV2) > payloadSize - pos) {
        return false;
    }

    struct DecodeTask {
        DeltaRectHeaderV2 rh{};
        const uint8_t* compPtr = nullptr;
    };
    std::vector<DecodeTask> tasks;
    tasks.reserve(bh.rectCount);
    std::vector<DeltaRect> taskRects;
    taskRects.reserve(bh.rectCount);
    uint64_t totalRectPixels = 0;

    for (uint32_t i = 0; i < bh.rectCount; ++i) {
        if (payloadSize - pos < sizeof(DeltaRectHeaderV2)) return false;
        DeltaRectHeaderV2 rh{};
        std::memcpy(&rh, payload + pos, sizeof(rh));
        pos += sizeof(rh);

        if (rh.compressedBytes > payloadSize - pos || rh.w == 0 || rh.h == 0) return false;
        if (static_cast<uint64_t>(rh.x) + rh.w > m_width ||
            static_cast<uint64_t>(rh.y) + rh.h > m_height) {
            return false;
        }
        const uint8_t* compPtr = payload + pos;
        pos += rh.compressedBytes;

        tasks.push_back(DecodeTask{ rh, compPtr });
        taskRects.push_back(DeltaRect{ rh.x, rh.y, rh.w, rh.h });
        totalRectPixels += static_cast<uint64_t>(rh.w) * rh.h;
        minX = std::min<uint32_t>(minX, rh.x);
        minY = std::min<uint32_t>(minY, rh.y);
        maxX = std::max<uint32_t>(maxX, static_cast<uint32_t>(rh.x) + rh.w);
        maxY = std::max<uint32_t>(maxY, static_cast<uint32_t>(rh.y) + rh.h);
    }

    if (pos != payloadSize) return false;

    auto decodeOneTask = [&](const DecodeTask& t, std::vector<uint8_t>& scratchDecomp) -> bool {
        const DeltaRectHeaderV2& rh = t.rh;
        const uint8_t* compPtr = t.compPtr;
        const size_t fullRectBytes = static_cast<size_t>(rh.w) * rh.h * 4;

        if (rh.encoding == kRectEncodingRawUncomp) {
            if (rh.compressedBytes != fullRectBytes || rh.uncompressedBytes != fullRectBytes) return false;
            for (uint32_t row = 0; row < rh.h; ++row) {
                uint8_t* dstRow = m_frame.data() + (static_cast<size_t>(rh.y + row) * m_width + rh.x) * 4;
                std::memcpy(dstRow, compPtr + static_cast<size_t>(row) * rh.w * 4, static_cast<size_t>(rh.w) * 4);
            }
            return true;
        }
        if (rh.encoding == kRectEncodingRawLz4 || rh.encoding == kRectEncodingXorLz4) {
            if (rh.uncompressedBytes != fullRectBytes) return false;
            scratchDecomp.resize(fullRectBytes);
            if (!DecompressLz4Block(compPtr, rh.compressedBytes, scratchDecomp.data(), fullRectBytes)) {
                return false;
            }
            const size_t rowBytes = static_cast<size_t>(rh.w) * 4;
            if (rh.encoding == kRectEncodingRawLz4) {
                for (uint32_t row = 0; row < rh.h; ++row) {
                    uint8_t* dstRow = m_frame.data() + (static_cast<size_t>(rh.y + row) * m_width + rh.x) * 4;
                    std::memcpy(dstRow, scratchDecomp.data() + static_cast<size_t>(row) * rowBytes, rowBytes);
                }
            } else {
                for (uint32_t row = 0; row < rh.h; ++row) {
                    uint8_t* dstRow = m_frame.data() + (static_cast<size_t>(rh.y + row) * m_width + rh.x) * 4;
                    const uint8_t* xorRow = scratchDecomp.data() + static_cast<size_t>(row) * rowBytes;
                    XorApplyRowFast(dstRow, xorRow, rowBytes, useAvx2);
                }
            }
            return true;
        }
        if (rh.encoding == kRectEncodingSub2x2Lz4) {
            uint32_t sw = (rh.w + 1) / 2;
            uint32_t sh = (rh.h + 1) / 2;
            size_t subBytes = static_cast<size_t>(sw) * sh * 4;
            if (rh.uncompressedBytes != subBytes) return false;
            scratchDecomp.resize(subBytes);
            if (!DecompressLz4Block(compPtr, rh.compressedBytes, scratchDecomp.data(), subBytes)) {
                return false;
            }
            const uint32_t* subPx = reinterpret_cast<const uint32_t*>(scratchDecomp.data());
            for (uint32_t row = 0; row < rh.h; ++row) {
                uint32_t* dstRow = reinterpret_cast<uint32_t*>(
                    m_frame.data() + (static_cast<size_t>(rh.y + row) * m_width + rh.x) * 4);
                const uint32_t* subRow = subPx + static_cast<size_t>(row / 2) * sw;
                for (uint32_t col = 0; col < rh.w; ++col) {
                    dstRow[col] = subRow[col / 2];
                }
            }
            return true;
        }
        if (rh.encoding == kRectEncodingQoi) {
            if (rh.uncompressedBytes != fullRectBytes) return false;
            return DecodeQoiRectBgra(compPtr,
                                     rh.compressedBytes,
                                     m_frame.data(),
                                     m_width,
                                     rh.x,
                                     rh.y,
                                     rh.w,
                                     rh.h);
        }
        return false;
    };

    const uint32_t workers = m_pool ? m_pool->workerCount : 1u;
    const bool runParallel = (tasks.size() >= 2 &&
                              totalRectPixels >= 256ULL * 256ULL &&
                              workers > 1 &&
                              m_pool &&
                              AreRectsDisjoint(taskRects));

    if (runParallel) {
        if (m_sliceDecomp.size() < workers) {
            m_sliceDecomp.resize(workers);
        }
        std::atomic<bool> anyFail{ false };
        m_pool->Run(tasks.size(), [&](size_t idx, size_t slot) {
            if (!decodeOneTask(tasks[idx], m_sliceDecomp[slot])) {
                anyFail.store(true, std::memory_order_relaxed);
            }
        });
        if (anyFail.load()) return false;
    } else {
        for (const auto& t : tasks) {
            if (!decodeOneTask(t, m_scratchDecomp)) return false;
        }
    }

    if (maxX > minX && maxY > minY) {
        m_lastBounds = {minX, minY, maxX - minX, maxY - minY};
    } else {
        m_lastBounds = {0, 0, 0, 0};
    }
    m_lastFastMotion = (bh.flags & 1) != 0;
    return true;
}

} // namespace s2p
