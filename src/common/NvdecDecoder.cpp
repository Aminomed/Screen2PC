#include "NvdecDecoder.h"
#include "CodecH264.h"
#include "Logger.h"

#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>

namespace s2p {

namespace {

// Minimal NVIDIA CUDA Driver API & NVDEC (nvcuvid) ABI definitions for Windows x64 (LLP64)
using CUresult = int;
using CUdevice = int;
using CUcontext = void*;
using CUstream = void*;
using CUdeviceptr = unsigned long long;
using CUvideodecoder = void*;
using CUvideoparser = void*;
using CUvideoctxlock = void*;
using CUvideotimestamp = long long;

constexpr CUresult CUDA_SUCCESS = 0;
constexpr unsigned int CU_CTX_SCHED_AUTO = 0;
constexpr unsigned int CU_MEMORYTYPE_HOST = 1;
constexpr unsigned int CU_MEMORYTYPE_DEVICE = 2;

enum cudaVideoCodec : int {
    cudaVideoCodec_H264 = 4,
    cudaVideoCodec_HEVC = 8,
};

enum cudaVideoChromaFormat : int {
    cudaVideoChromaFormat_Monochrome = 0,
    cudaVideoChromaFormat_420 = 1,
    cudaVideoChromaFormat_422 = 2,
    cudaVideoChromaFormat_444 = 3,
};

enum cudaVideoSurfaceFormat : int {
    cudaVideoSurfaceFormat_NV12 = 0,
    cudaVideoSurfaceFormat_P016 = 1,
};

enum cudaVideoDeinterlaceMode : int {
    cudaVideoDeinterlaceMode_Weave = 0,
    cudaVideoDeinterlaceMode_Bob = 1,
    cudaVideoDeinterlaceMode_Adaptive = 2,
};

enum cudaVideoCreateFlags : unsigned long {
    cudaVideoCreate_Default = 0,
    cudaVideoCreate_PreferCUDA = 1,
    cudaVideoCreate_PreferDXVA = 2,
    cudaVideoCreate_PreferCUVID = 4,
};

constexpr unsigned long CUVID_PKT_ENDOFPICTURE = 0x08;
constexpr unsigned long CUVID_PKT_TIMESTAMP    = 0x02;

struct CUVIDEOFORMAT {
    cudaVideoCodec codec;
    struct {
        unsigned int numerator;
        unsigned int denominator;
    } frame_rate;
    unsigned char progressive_sequence;
    unsigned char bit_depth_luma_minus8;
    unsigned char bit_depth_chroma_minus8;
    unsigned char min_num_decode_surfaces;
    unsigned int coded_width;
    unsigned int coded_height;
    struct {
        int left;
        int top;
        int right;
        int bottom;
    } display_area;
    cudaVideoChromaFormat chroma_format;
    unsigned int bitrate;
    struct {
        int x;
        int y;
    } display_aspect_ratio;
    struct {
        unsigned char video_format : 3;
        unsigned char video_full_range_flag : 1;
        unsigned char reserved_zero_bits : 4;
        unsigned char color_primaries;
        unsigned char transfer_characteristics;
        unsigned char matrix_coefficients;
    } video_signal_description;
    unsigned int seqhdr_data_length;
};

struct CUVIDDECODECREATEINFO {
    unsigned long ulWidth;
    unsigned long ulHeight;
    unsigned long ulNumDecodeSurfaces;
    cudaVideoCodec CodecType;
    cudaVideoChromaFormat ChromaFormat;
    unsigned long ulCreationFlags;
    unsigned long bitDepthMinus8;
    unsigned long ulIntraDecodeOnly;
    unsigned long ulMaxWidth;
    unsigned long ulMaxHeight;
    unsigned long Reserved1;
    struct {
        short left;
        short top;
        short right;
        short bottom;
    } display_area;
    cudaVideoSurfaceFormat OutputFormat;
    cudaVideoDeinterlaceMode DeinterlaceMode;
    unsigned long ulTargetWidth;
    unsigned long ulTargetHeight;
    unsigned long ulNumOutputSurfaces;
    CUvideoctxlock vidLock;
    struct {
        short left;
        short top;
        short right;
        short bottom;
    } target_rect;
    unsigned long enableHistogram;
    unsigned long Reserved2[4];
};

struct CUVIDPARSERDISPINFO {
    int picture_index;
    int progressive_frame;
    int top_field_first;
    int repeat_first_field;
    CUvideotimestamp timestamp;
};

struct CUVIDSOURCEDATAPACKET {
    unsigned long flags;
    unsigned long payload_size;
    const unsigned char* payload;
    CUvideotimestamp timestamp;
};

struct CUVIDPROCPARAMS {
    int progressive_frame;
    int second_field;
    int top_field_first;
    int unpaired_field;
    unsigned int reserved_flags;
    unsigned int reserved_zero;
    unsigned long long raw_input_dptr;
    unsigned int raw_input_pitch;
    unsigned int raw_input_format;
    unsigned long long raw_output_dptr;
    unsigned int raw_output_pitch;
    unsigned int Reserved1;
    CUstream output_stream;
    unsigned int Reserved[46];
    unsigned long long* histogram_dptr;
    void* Reserved2[1];
};

struct CUDA_MEMCPY2D_v2 {
    size_t srcXInBytes;
    size_t srcY;
    unsigned int srcMemoryType;
    const void* srcHost;
    CUdeviceptr srcDevice;
    void* srcArray;
    size_t srcPitch;

    size_t dstXInBytes;
    size_t dstY;
    unsigned int dstMemoryType;
    void* dstHost;
    CUdeviceptr dstDevice;
    void* dstArray;
    size_t dstPitch;

    size_t WidthInBytes;
    size_t Height;
};

using PFNVIDSEQUENCECALLBACK = int(__stdcall*)(void*, CUVIDEOFORMAT*);
using PFNVIDDECODECALLBACK   = int(__stdcall*)(void*, void*);
using PFNVIDDISPLAYCALLBACK  = int(__stdcall*)(void*, CUVIDPARSERDISPINFO*);
using PFNVIDOPPOINTCALLBACK  = int(__stdcall*)(void*, void*);
using PFNVIDSEIMSGCALLBACK   = int(__stdcall*)(void*, void*);

struct CUVIDPARSERPARAMS {
    cudaVideoCodec CodecType;
    unsigned int ulMaxNumDecodeSurfaces;
    unsigned int ulClockRate;
    unsigned int ulErrorThreshold;
    unsigned int ulMaxDisplayDelay;
    unsigned int bAnnexb : 1;
    unsigned int uReserved : 31;
    unsigned int uReserved1[4];
    void* pUserData;
    PFNVIDSEQUENCECALLBACK pfnSequenceCallback;
    PFNVIDDECODECALLBACK pfnDecodePicture;
    PFNVIDDISPLAYCALLBACK pfnDisplayPicture;
    PFNVIDOPPOINTCALLBACK pfnGetOperatingPoint;
    PFNVIDSEIMSGCALLBACK pfnGetSEIMsg;
    void* pvReserved2[5];
    void* pExtVideoInfo;
};

// Dynamic function pointer typedefs
using PfnCuInit = CUresult(__stdcall*)(unsigned int);
using PfnCuD3D11GetDevice = CUresult(__stdcall*)(CUdevice*, IDXGIAdapter*);
using PfnCuCtxCreate_v2 = CUresult(__stdcall*)(CUcontext*, unsigned int, CUdevice);
using PfnCuCtxDestroy_v2 = CUresult(__stdcall*)(CUcontext);
using PfnCuCtxPushCurrent_v2 = CUresult(__stdcall*)(CUcontext);
using PfnCuCtxPopCurrent_v2 = CUresult(__stdcall*)(CUcontext*);
using PfnCuMemAllocHost_v2 = CUresult(__stdcall*)(void**, size_t);
using PfnCuMemFreeHost = CUresult(__stdcall*)(void*);
using PfnCuMemcpy2D_v2 = CUresult(__stdcall*)(const CUDA_MEMCPY2D_v2*);

using PfnCuvidCtxLockCreate = CUresult(__stdcall*)(CUvideoctxlock*, CUcontext);
using PfnCuvidCtxLockDestroy = CUresult(__stdcall*)(CUvideoctxlock);
using PfnCuvidCreateVideoParser = CUresult(__stdcall*)(CUvideoparser*, CUVIDPARSERPARAMS*);
using PfnCuvidDestroyVideoParser = CUresult(__stdcall*)(CUvideoparser);
using PfnCuvidParseVideoData = CUresult(__stdcall*)(CUvideoparser, CUVIDSOURCEDATAPACKET*);
using PfnCuvidCreateDecoder = CUresult(__stdcall*)(CUvideodecoder*, CUVIDDECODECREATEINFO*);
using PfnCuvidDestroyDecoder = CUresult(__stdcall*)(CUvideodecoder);
using PfnCuvidDecodePicture = CUresult(__stdcall*)(CUvideodecoder, void*);
using PfnCuvidMapVideoFrame64 = CUresult(__stdcall*)(CUvideodecoder, int, CUdeviceptr*, unsigned int*, CUVIDPROCPARAMS*);
using PfnCuvidUnmapVideoFrame64 = CUresult(__stdcall*)(CUvideodecoder, CUdeviceptr);

int __stdcall SequenceCallbackThunk(void* userData, CUVIDEOFORMAT* fmt) {
    return userData ? static_cast<NvdecDecoder*>(userData)->HandleVideoSequence(fmt) : 0;
}

int __stdcall DecodeCallbackThunk(void* userData, void* picParams) {
    return userData ? static_cast<NvdecDecoder*>(userData)->HandlePictureDecode(picParams) : 0;
}

int __stdcall DisplayCallbackThunk(void* userData, CUVIDPARSERDISPINFO* dispInfo) {
    return userData ? static_cast<NvdecDecoder*>(userData)->HandlePictureDisplay(dispInfo) : 0;
}

} // namespace

struct NvdecDecoder::Impl {
    HMODULE hCuda = nullptr;
    HMODULE hCuvid = nullptr;

    PfnCuInit cuInit = nullptr;
    PfnCuD3D11GetDevice cuD3D11GetDevice = nullptr;
    PfnCuCtxCreate_v2 cuCtxCreate = nullptr;
    PfnCuCtxDestroy_v2 cuCtxDestroy = nullptr;
    PfnCuCtxPushCurrent_v2 cuCtxPushCurrent = nullptr;
    PfnCuCtxPopCurrent_v2 cuCtxPopCurrent = nullptr;
    PfnCuMemAllocHost_v2 cuMemAllocHost = nullptr;
    PfnCuMemFreeHost cuMemFreeHost = nullptr;
    PfnCuMemcpy2D_v2 cuMemcpy2D = nullptr;

    PfnCuvidCtxLockCreate cuvidCtxLockCreate = nullptr;
    PfnCuvidCtxLockDestroy cuvidCtxLockDestroy = nullptr;
    PfnCuvidCreateVideoParser cuvidCreateVideoParser = nullptr;
    PfnCuvidDestroyVideoParser cuvidDestroyVideoParser = nullptr;
    PfnCuvidParseVideoData cuvidParseVideoData = nullptr;
    PfnCuvidCreateDecoder cuvidCreateDecoder = nullptr;
    PfnCuvidDestroyDecoder cuvidDestroyDecoder = nullptr;
    PfnCuvidDecodePicture cuvidDecodePicture = nullptr;
    PfnCuvidMapVideoFrame64 cuvidMapVideoFrame64 = nullptr;
    PfnCuvidUnmapVideoFrame64 cuvidUnmapVideoFrame64 = nullptr;

    CUdevice cuDev = 0;
    CUcontext cuCtx = nullptr;
    CUvideoctxlock ctxLock = nullptr;
    CUvideoparser parser = nullptr;
    CUvideodecoder decoder = nullptr;

    uint32_t decW = 0;
    uint32_t decH = 0;
    uint32_t decSurfCount = 0;
    bool dec10Bit = false;
    cudaVideoCodec decCodec = cudaVideoCodec_H264;

    void* pinnedNv12 = nullptr;
    size_t pinnedNv12Cap = 0;
};

NvdecDecoder::~NvdecDecoder() {
    Shutdown();
}

std::wstring NvdecDecoder::BackendName() const {
    if (m_codec == CodecType::HEVC10 || m_is10Bit) return L"HEVC 10-Bit (NVDEC Direct)";
    return (m_codec == CodecType::HEVC) ? L"HEVC (NVDEC Direct)" : L"H.264 (NVDEC Direct)";
}

bool NvdecDecoder::EnsurePinnedBuffer(size_t bytes) {
    if (!m_impl || bytes == 0) return false;
    if (m_impl->pinnedNv12 && m_impl->pinnedNv12Cap >= bytes) return true;
    if (m_impl->pinnedNv12) {
        m_impl->cuMemFreeHost(m_impl->pinnedNv12);
        m_impl->pinnedNv12 = nullptr;
        m_impl->pinnedNv12Cap = 0;
    }
    if (m_impl->cuMemAllocHost(&m_impl->pinnedNv12, bytes) != CUDA_SUCCESS || !m_impl->pinnedNv12) {
        m_impl->pinnedNv12 = nullptr;
        m_impl->pinnedNv12Cap = 0;
        return false;
    }
    m_impl->pinnedNv12Cap = bytes;
    return true;
}

bool NvdecDecoder::Initialize(ID3D11Device* device,
                              ID3D11DeviceContext* context,
                              uint32_t width,
                              uint32_t height,
                              CodecType codec) {
    Logger::Instance().Trace("NVDEC", L"Initialize begin codec=" + std::to_wstring(static_cast<int>(codec)) +
                                      L" " + std::to_wstring(width) + L"x" + std::to_wstring(height));
    Shutdown();
    if (!device || !context || width < 16 || height < 16) return false;
    if (codec != CodecType::H264 && codec != CodecType::HEVC && codec != CodecType::HEVC10) return false;

    Logger::Instance().SetThreadBreadcrumb("NVDEC", L"Load nvcuda/nvcuvid");
    m_impl = new Impl();
    m_impl->hCuda = LoadLibraryW(L"nvcuda.dll");
    m_impl->hCuvid = LoadLibraryW(L"nvcuvid.dll");
    if (!m_impl->hCuda || !m_impl->hCuvid) {
        Logger::Instance().Trace("NVDEC", L"nvcuda.dll or nvcuvid.dll not found");
        Logger::Instance().ClearThreadBreadcrumb("NVDEC");
        Shutdown();
        return false;
    }

    auto loadCuda = [&](const char* name) { return GetProcAddress(m_impl->hCuda, name); };
    auto loadCuvid = [&](const char* name) { return GetProcAddress(m_impl->hCuvid, name); };

    m_impl->cuInit = reinterpret_cast<PfnCuInit>(loadCuda("cuInit"));
    m_impl->cuD3D11GetDevice = reinterpret_cast<PfnCuD3D11GetDevice>(loadCuda("cuD3D11GetDevice"));
    m_impl->cuCtxCreate = reinterpret_cast<PfnCuCtxCreate_v2>(loadCuda("cuCtxCreate_v2"));
    m_impl->cuCtxDestroy = reinterpret_cast<PfnCuCtxDestroy_v2>(loadCuda("cuCtxDestroy_v2"));
    m_impl->cuCtxPushCurrent = reinterpret_cast<PfnCuCtxPushCurrent_v2>(loadCuda("cuCtxPushCurrent_v2"));
    m_impl->cuCtxPopCurrent = reinterpret_cast<PfnCuCtxPopCurrent_v2>(loadCuda("cuCtxPopCurrent_v2"));
    m_impl->cuMemAllocHost = reinterpret_cast<PfnCuMemAllocHost_v2>(loadCuda("cuMemAllocHost_v2"));
    m_impl->cuMemFreeHost = reinterpret_cast<PfnCuMemFreeHost>(loadCuda("cuMemFreeHost"));
    m_impl->cuMemcpy2D = reinterpret_cast<PfnCuMemcpy2D_v2>(loadCuda("cuMemcpy2D_v2"));

    m_impl->cuvidCtxLockCreate = reinterpret_cast<PfnCuvidCtxLockCreate>(loadCuvid("cuvidCtxLockCreate"));
    m_impl->cuvidCtxLockDestroy = reinterpret_cast<PfnCuvidCtxLockDestroy>(loadCuvid("cuvidCtxLockDestroy"));
    m_impl->cuvidCreateVideoParser = reinterpret_cast<PfnCuvidCreateVideoParser>(loadCuvid("cuvidCreateVideoParser"));
    m_impl->cuvidDestroyVideoParser = reinterpret_cast<PfnCuvidDestroyVideoParser>(loadCuvid("cuvidDestroyVideoParser"));
    m_impl->cuvidParseVideoData = reinterpret_cast<PfnCuvidParseVideoData>(loadCuvid("cuvidParseVideoData"));
    m_impl->cuvidCreateDecoder = reinterpret_cast<PfnCuvidCreateDecoder>(loadCuvid("cuvidCreateDecoder"));
    m_impl->cuvidDestroyDecoder = reinterpret_cast<PfnCuvidDestroyDecoder>(loadCuvid("cuvidDestroyDecoder"));
    m_impl->cuvidDecodePicture = reinterpret_cast<PfnCuvidDecodePicture>(loadCuvid("cuvidDecodePicture"));
    m_impl->cuvidMapVideoFrame64 = reinterpret_cast<PfnCuvidMapVideoFrame64>(loadCuvid("cuvidMapVideoFrame64"));
    m_impl->cuvidUnmapVideoFrame64 = reinterpret_cast<PfnCuvidUnmapVideoFrame64>(loadCuvid("cuvidUnmapVideoFrame64"));

    if (!m_impl->cuInit || !m_impl->cuD3D11GetDevice || !m_impl->cuCtxCreate || !m_impl->cuCtxDestroy ||
        !m_impl->cuCtxPushCurrent || !m_impl->cuCtxPopCurrent || !m_impl->cuMemAllocHost ||
        !m_impl->cuMemFreeHost || !m_impl->cuMemcpy2D || !m_impl->cuvidCtxLockCreate ||
        !m_impl->cuvidCtxLockDestroy || !m_impl->cuvidCreateVideoParser || !m_impl->cuvidDestroyVideoParser ||
        !m_impl->cuvidParseVideoData || !m_impl->cuvidCreateDecoder || !m_impl->cuvidDestroyDecoder ||
        !m_impl->cuvidDecodePicture || !m_impl->cuvidMapVideoFrame64 || !m_impl->cuvidUnmapVideoFrame64) {
        Shutdown();
        return false;
    }

    if (m_impl->cuInit(0) != CUDA_SUCCESS) {
        Shutdown();
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgiDev))) ||
        FAILED(dxgiDev->GetAdapter(&adapter)) || !adapter) {
        Shutdown();
        return false;
    }

    if (m_impl->cuD3D11GetDevice(&m_impl->cuDev, adapter.Get()) != CUDA_SUCCESS) {
        Shutdown();
        return false;
    }

    if (m_impl->cuCtxCreate(&m_impl->cuCtx, CU_CTX_SCHED_AUTO, m_impl->cuDev) != CUDA_SUCCESS || !m_impl->cuCtx) {
        Shutdown();
        return false;
    }

    // Pop context from init thread so Decode thread pushes/pops cleanly
    CUcontext popped = nullptr;
    m_impl->cuCtxPopCurrent(&popped);

    if (m_impl->cuvidCtxLockCreate(&m_impl->ctxLock, m_impl->cuCtx) != CUDA_SUCCESS || !m_impl->ctxLock) {
        Shutdown();
        return false;
    }

    m_device = device;
    m_context = context;
    m_codec = codec;
    m_is10Bit = (codec == CodecType::HEVC10);
    m_width = width;
    m_height = height;

    CUVIDPARSERPARAMS pp{};
    pp.CodecType = (codec == CodecType::HEVC || codec == CodecType::HEVC10) ? cudaVideoCodec_HEVC : cudaVideoCodec_H264;
    pp.ulMaxNumDecodeSurfaces = 6;
    pp.ulClockRate = 1000000;
    pp.ulErrorThreshold = 100;
    pp.ulMaxDisplayDelay = 0; // Zero-latency display order
    pp.bAnnexb = 1;
    pp.pUserData = this;
    pp.pfnSequenceCallback = SequenceCallbackThunk;
    pp.pfnDecodePicture = DecodeCallbackThunk;
    pp.pfnDisplayPicture = DisplayCallbackThunk;

    if (m_impl->cuvidCreateVideoParser(&m_impl->parser, &pp) != CUDA_SUCCESS || !m_impl->parser) {
        Logger::Instance().Trace("NVDEC", L"cuvidCreateVideoParser failed");
        Logger::Instance().ClearThreadBreadcrumb("NVDEC");
        Shutdown();
        return false;
    }

    m_initialized = true;
    Logger::Instance().ClearThreadBreadcrumb("NVDEC");
    Logger::Instance().Info("NVDEC-INIT",
        BackendName() + L" ready (" + std::to_wstring(width) + L"x" + std::to_wstring(height) + L")");
    return true;
}

int NvdecDecoder::HandleVideoSequence(void* videoFormatPtr) {
    if (!m_impl || !videoFormatPtr) return 0;
    const auto* fmt = static_cast<const CUVIDEOFORMAT*>(videoFormatPtr);

    uint32_t dispW = (fmt->display_area.right > fmt->display_area.left)
        ? static_cast<uint32_t>(fmt->display_area.right - fmt->display_area.left)
        : fmt->coded_width;
    uint32_t dispH = (fmt->display_area.bottom > fmt->display_area.top)
        ? static_cast<uint32_t>(fmt->display_area.bottom - fmt->display_area.top)
        : fmt->coded_height;
    if (dispW < 16 || dispH < 16) return 0;

    const bool is10Bit = (fmt->bit_depth_luma_minus8 > 0);
    Logger::Instance().Trace("NVDEC-SEQ", L"HandleVideoSequence disp=" + std::to_wstring(dispW) + L"x" + std::to_wstring(dispH) +
                                          L" codec=" + std::to_wstring(fmt->codec) +
                                          L" bitDepth=" + std::to_wstring(8 + fmt->bit_depth_luma_minus8) +
                                          L" chroma=" + std::to_wstring(fmt->chroma_format));
    uint32_t numSurfaces = std::max<uint32_t>(4u, static_cast<uint32_t>(fmt->min_num_decode_surfaces) + 2u);
    if (m_impl->decoder && m_impl->decW == dispW && m_impl->decH == dispH &&
        m_impl->decCodec == fmt->codec && m_impl->dec10Bit == is10Bit && m_impl->decSurfCount >= numSurfaces) {
        return static_cast<int>(m_impl->decSurfCount);
    }

    if (m_impl->decoder) {
        m_impl->cuvidDestroyDecoder(m_impl->decoder);
        m_impl->decoder = nullptr;
    }

    CUVIDDECODECREATEINFO info{};
    info.ulWidth = fmt->coded_width;
    info.ulHeight = fmt->coded_height;
    info.ulNumDecodeSurfaces = numSurfaces;
    info.CodecType = fmt->codec;
    info.ChromaFormat = fmt->chroma_format;
    info.ulCreationFlags = cudaVideoCreate_PreferCUVID;
    info.bitDepthMinus8 = fmt->bit_depth_luma_minus8;
    info.ulMaxWidth = std::max<uint32_t>(fmt->coded_width, dispW);
    info.ulMaxHeight = std::max<uint32_t>(fmt->coded_height, dispH);
    info.display_area.left = static_cast<short>(fmt->display_area.left);
    info.display_area.top = static_cast<short>(fmt->display_area.top);
    info.display_area.right = static_cast<short>(fmt->display_area.right);
    info.display_area.bottom = static_cast<short>(fmt->display_area.bottom);
    info.OutputFormat = is10Bit ? cudaVideoSurfaceFormat_P016 : cudaVideoSurfaceFormat_NV12;
    info.DeinterlaceMode = cudaVideoDeinterlaceMode_Weave;
    info.ulTargetWidth = dispW;
    info.ulTargetHeight = dispH;
    info.ulNumOutputSurfaces = 2;
    info.vidLock = m_impl->ctxLock;

    CUresult decRes = m_impl->cuvidCreateDecoder(&m_impl->decoder, &info);
    if (decRes != CUDA_SUCCESS || !m_impl->decoder) {
        Logger::Instance().Warn("NVDEC-SEQ", L"cuvidCreateDecoder failed res=" + std::to_wstring(decRes) +
                                             L" is10Bit=" + (is10Bit ? L"true" : L"false"));
        m_impl->decoder = nullptr;
        return 0;
    }

    m_impl->decW = dispW;
    m_impl->decH = dispH;
    m_impl->decCodec = fmt->codec;
    m_impl->dec10Bit = is10Bit;
    m_impl->decSurfCount = numSurfaces;
    m_is10Bit = is10Bit;
    m_width = dispW;
    m_height = dispH;
    return static_cast<int>(numSurfaces);
}

int NvdecDecoder::HandlePictureDecode(void* picParamsPtr) {
    if (!m_impl || !m_impl->decoder || !picParamsPtr) return 0;
    return (m_impl->cuvidDecodePicture(m_impl->decoder, picParamsPtr) == CUDA_SUCCESS) ? 1 : 0;
}

int NvdecDecoder::HandlePictureDisplay(void* dispInfoPtr) {
    if (!m_impl || !m_impl->decoder || !dispInfoPtr) return 0;
    const auto* disp = static_cast<const CUVIDPARSERDISPINFO*>(dispInfoPtr);
    const uint32_t w = m_impl->decW;
    const uint32_t h = m_impl->decH;
    if (w < 2 || h < 2) return 0;

    CUVIDPROCPARAMS proc{};
    proc.progressive_frame = disp->progressive_frame;
    proc.second_field = 0;
    proc.top_field_first = disp->top_field_first;
    proc.unpaired_field = 0;

    CUdeviceptr devPtr = 0;
    unsigned int pitch = 0;
    const bool is10Bit = m_impl->dec10Bit;
    const uint32_t rowBytes = is10Bit ? (w * 2u) : w;
    if (m_impl->cuvidMapVideoFrame64(m_impl->decoder, disp->picture_index, &devPtr, &pitch, &proc) != CUDA_SUCCESS ||
        devPtr == 0 || pitch < rowBytes) {
        return 0;
    }

    const uint32_t uvH = h / 2;
    const size_t tightYBytes = static_cast<size_t>(rowBytes) * h;
    const size_t tightTotalBytes = tightYBytes + static_cast<size_t>(rowBytes) * uvH;
    bool ok = false;

    if (EnsurePinnedBuffer(tightTotalBytes)) {
        auto* dstBase = static_cast<uint8_t*>(m_impl->pinnedNv12);

        CUDA_MEMCPY2D_v2 cpY{};
        cpY.srcMemoryType = CU_MEMORYTYPE_DEVICE;
        cpY.srcDevice = devPtr;
        cpY.srcPitch = pitch;
        cpY.dstMemoryType = CU_MEMORYTYPE_HOST;
        cpY.dstHost = dstBase;
        cpY.dstPitch = rowBytes;
        cpY.WidthInBytes = rowBytes;
        cpY.Height = h;

        CUDA_MEMCPY2D_v2 cpUv{};
        cpUv.srcMemoryType = CU_MEMORYTYPE_DEVICE;
        cpUv.srcDevice = devPtr + static_cast<CUdeviceptr>(pitch) * h;
        cpUv.srcPitch = pitch;
        cpUv.dstMemoryType = CU_MEMORYTYPE_HOST;
        cpUv.dstHost = dstBase + tightYBytes;
        cpUv.dstPitch = rowBytes;
        cpUv.WidthInBytes = rowBytes;
        cpUv.Height = uvH;

        if (m_impl->cuMemcpy2D(&cpY) == CUDA_SUCCESS &&
            m_impl->cuMemcpy2D(&cpUv) == CUDA_SUCCESS) {
            if (m_curOutBgraCpu) {
                m_curOutBgraCpu->resize(static_cast<size_t>(w) * h * 4);
                if (!is10Bit) {
                    CpuNv12ToBgra(dstBase, w, dstBase + tightYBytes, w, w, h, m_curOutBgraCpu->data());
                } else {
                    // Downsample 16-bit P016 MSB -> 8-bit NV12 scratch for CPU BGRA fallback
                    std::vector<uint8_t> tmp8(static_cast<size_t>(w) * h + static_cast<size_t>(w) * uvH);
                    const auto* src16 = reinterpret_cast<const uint16_t*>(dstBase);
                    for (size_t i = 0; i < tmp8.size(); ++i) {
                        tmp8[i] = static_cast<uint8_t>(src16[i] >> 8);
                    }
                    CpuNv12ToBgra(tmp8.data(), w, tmp8.data() + static_cast<size_t>(w) * h, w, w, h, m_curOutBgraCpu->data());
                }
                ok = true;
            }
            if (m_curOutNv12Tex && m_context) {
                D3D11_TEXTURE2D_DESC td{};
                m_curOutNv12Tex->GetDesc(&td);
                const bool fmtOk = is10Bit ? (td.Format == DXGI_FORMAT_P010) : (td.Format == DXGI_FORMAT_NV12);
                if (fmtOk && td.Width == w && td.Height == h) {
                    if (is10Bit && m_device) {
                        bool staged = false;
                        bool needStg = !m_stagingOutTex;
                        if (!needStg) {
                            D3D11_TEXTURE2D_DESC sd{};
                            m_stagingOutTex->GetDesc(&sd);
                            if (sd.Width != w || sd.Height != h || sd.Format != td.Format) {
                                m_stagingOutTex.Reset();
                                needStg = true;
                            }
                        }
                        if (needStg) {
                            D3D11_TEXTURE2D_DESC stDesc{};
                            stDesc.Width = w;
                            stDesc.Height = h;
                            stDesc.MipLevels = 1;
                            stDesc.ArraySize = 1;
                            stDesc.Format = td.Format;
                            stDesc.SampleDesc.Count = 1;
                            stDesc.Usage = D3D11_USAGE_STAGING;
                            stDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                            m_device->CreateTexture2D(&stDesc, nullptr, &m_stagingOutTex);
                        }
                        if (m_stagingOutTex) {
                            D3D11_MAPPED_SUBRESOURCE mapped{};
                            if (SUCCEEDED(m_context->Map(m_stagingOutTex.Get(), 0, D3D11_MAP_WRITE, 0, &mapped)) && mapped.pData) {
                                const uint32_t totalRows = h + (h / 2u);
                                const uint32_t copyBytes = (rowBytes < mapped.RowPitch) ? rowBytes : mapped.RowPitch;
                                const auto* srcRows = static_cast<const uint8_t*>(dstBase);
                                auto* dstRows = static_cast<uint8_t*>(mapped.pData);
                                for (uint32_t row = 0; row < totalRows; ++row) {
                                    std::memcpy(dstRows + static_cast<size_t>(row) * mapped.RowPitch,
                                                srcRows + static_cast<size_t>(row) * rowBytes,
                                                copyBytes);
                                }
                                m_context->Unmap(m_stagingOutTex.Get(), 0);
                                m_context->CopyResource(m_curOutNv12Tex, m_stagingOutTex.Get());
                                staged = true;
                            }
                        }
                        if (!staged) {
                            m_context->UpdateSubresource(m_curOutNv12Tex, 0, nullptr, dstBase, rowBytes, 0);
                        }
                    } else {
                        m_context->UpdateSubresource(m_curOutNv12Tex, 0, nullptr, dstBase, rowBytes, 0);
                    }
                    m_curDecodedToNv12 = true;
                    ok = true;
                }
            }
        }
    }

    m_impl->cuvidUnmapVideoFrame64(m_impl->decoder, devPtr);
    if (ok) {
        m_curProduced = true;
    }
    return 1;
}

bool NvdecDecoder::Decode(const uint8_t* annexBData,
                          size_t dataSize,
                          uint64_t timestampUs,
                          ID3D11Texture2D* outNv12Texture,
                          std::vector<uint8_t>* outBgraCpu,
                          uint32_t* outWidth,
                          uint32_t* outHeight,
                          bool* outDecodedToNv12) {
    if (outDecodedToNv12) *outDecodedToNv12 = false;
    if (!m_initialized || !m_impl || !m_impl->parser || !annexBData || dataSize == 0 || dataSize > kMaxFrameBytes) {
        return false;
    }

    if (m_impl->cuCtxPushCurrent(m_impl->cuCtx) != CUDA_SUCCESS) {
        return false;
    }

    m_curOutNv12Tex = outNv12Texture;
    m_curOutBgraCpu = outBgraCpu;
    m_curProduced = false;
    m_curDecodedToNv12 = false;

    CUVIDSOURCEDATAPACKET pkt{};
    pkt.flags = CUVID_PKT_TIMESTAMP | CUVID_PKT_ENDOFPICTURE;
    pkt.payload_size = static_cast<unsigned long>(dataSize);
    pkt.payload = annexBData;
    pkt.timestamp = static_cast<CUvideotimestamp>(timestampUs);

    CUresult res = m_impl->cuvidParseVideoData(m_impl->parser, &pkt);

    m_curOutNv12Tex = nullptr;
    m_curOutBgraCpu = nullptr;

    CUcontext popped = nullptr;
    m_impl->cuCtxPopCurrent(&popped);

    if (res != CUDA_SUCCESS) {
        return false;
    }
    if (m_curProduced) {
        if (outWidth) *outWidth = m_width;
        if (outHeight) *outHeight = m_height;
        if (outDecodedToNv12) *outDecodedToNv12 = m_curDecodedToNv12;
        return true;
    }
    return false;
}

void NvdecDecoder::Shutdown() {
    m_initialized = false;
    m_is10Bit = false;
    m_device = nullptr;
    m_context = nullptr;
    m_curOutNv12Tex = nullptr;
    m_curOutBgraCpu = nullptr;

    if (m_impl) {
        if (m_impl->cuCtx && m_impl->cuCtxPushCurrent) {
            m_impl->cuCtxPushCurrent(m_impl->cuCtx);
        }
        if (m_impl->parser && m_impl->cuvidDestroyVideoParser) {
            m_impl->cuvidDestroyVideoParser(m_impl->parser);
            m_impl->parser = nullptr;
        }
        if (m_impl->decoder && m_impl->cuvidDestroyDecoder) {
            m_impl->cuvidDestroyDecoder(m_impl->decoder);
            m_impl->decoder = nullptr;
        }
        if (m_impl->pinnedNv12 && m_impl->cuMemFreeHost) {
            m_impl->cuMemFreeHost(m_impl->pinnedNv12);
            m_impl->pinnedNv12 = nullptr;
            m_impl->pinnedNv12Cap = 0;
        }
        if (m_impl->ctxLock && m_impl->cuvidCtxLockDestroy) {
            m_impl->cuvidCtxLockDestroy(m_impl->ctxLock);
            m_impl->ctxLock = nullptr;
        }
        if (m_impl->cuCtx && m_impl->cuCtxPopCurrent) {
            CUcontext popped = nullptr;
            m_impl->cuCtxPopCurrent(&popped);
        }
        if (m_impl->cuCtx && m_impl->cuCtxDestroy) {
            m_impl->cuCtxDestroy(m_impl->cuCtx);
            m_impl->cuCtx = nullptr;
        }
        if (m_impl->hCuvid) {
            FreeLibrary(m_impl->hCuvid);
            m_impl->hCuvid = nullptr;
        }
        if (m_impl->hCuda) {
            FreeLibrary(m_impl->hCuda);
            m_impl->hCuda = nullptr;
        }
        delete m_impl;
        m_impl = nullptr;
    }
}

} // namespace s2p
