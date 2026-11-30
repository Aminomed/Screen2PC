#pragma once
#ifndef SCREEN2PC_NVDEC_DECODER_H
#define SCREEN2PC_NVDEC_DECODER_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "Protocol.h"
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <vector>

namespace s2p {

// Direct Nvidia NVDEC hardware video decoder via dynamic LoadLibraryW(L"nvcuda.dll")
// and LoadLibraryW(L"nvcuvid.dll") — 100% driver-free, zero third-party DLLs,
// 0-frame display delay, works for both H.264 and HEVC without Microsoft Store HEVC Extension.
class NvdecDecoder {
public:
    NvdecDecoder() = default;
    ~NvdecDecoder();

    NvdecDecoder(const NvdecDecoder&) = delete;
    NvdecDecoder& operator=(const NvdecDecoder&) = delete;

    // Returns true if nvcuda.dll & nvcuvid.dll are available and initialized on the given D3D11 Nvidia GPU.
    bool Initialize(ID3D11Device* device,
                    ID3D11DeviceContext* context,
                    uint32_t width,
                    uint32_t height,
                    CodecType codec);

    void Shutdown();

    bool IsInitialized() const { return m_initialized; }
    bool Is10Bit() const { return m_is10Bit; }
    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }
    CodecType ActiveCodec() const { return m_codec; }
    std::wstring BackendName() const;

    // Decodes an Annex-B H.264/HEVC access unit directly into outNv12Texture (DXGI_FORMAT_NV12 or DXGI_FORMAT_P010)
    // and/or outBgraCpu. Returns true if a frame was produced on this call.
    bool Decode(const uint8_t* annexBData,
                size_t dataSize,
                uint64_t timestampUs,
                ID3D11Texture2D* outNv12Texture,
                std::vector<uint8_t>* outBgraCpu,
                uint32_t* outWidth,
                uint32_t* outHeight,
                bool* outDecodedToNv12);

    // Internal parser callbacks (invoked by nvcuvid.dll)
    int HandleVideoSequence(void* videoFormatPtr);
    int HandlePictureDecode(void* picParamsPtr);
    int HandlePictureDisplay(void* dispInfoPtr);

private:
    bool EnsurePinnedBuffer(size_t bytes);

    struct Impl;
    Impl* m_impl = nullptr;

    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    CodecType m_codec = CodecType::H264;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    bool m_is10Bit = false;
    bool m_initialized = false;

    // Per-Decode output targets (valid only during cuvidParseVideoData call)
    ID3D11Texture2D* m_curOutNv12Tex = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_stagingOutTex;
    std::vector<uint8_t>* m_curOutBgraCpu = nullptr;
    bool m_curProduced = false;
    bool m_curDecodedToNv12 = false;
};

} // namespace s2p

#endif // SCREEN2PC_NVDEC_DECODER_H
