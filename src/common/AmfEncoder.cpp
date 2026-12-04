#include "AmfEncoder.h"
#include "AmfMinimal.h"
#include "CodecH264.h"
#include "Logger.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cstring>

#pragma comment(lib, "d3dcompiler.lib")

namespace s2p {

using namespace s2p::amf_abi;

namespace {

inline bool IsHevcCodec(CodecType c) {
    return c == CodecType::HEVC || c == CodecType::HEVC10;
}

// Ultra-fast cs_5_0 Compute Shader: converts BGRA Full (0..255) -> exact BT.709 Studio NV12 or P010
// on free Radeon shader cores, avoiding multimedia-engine contention with VCN VideoProcessorBlt!
const char* kBgraToYuvCsHlsl = R"HLSL(
Texture2D<float4> SrcBgra : register(t0);
RWTexture2D<unorm float>  OutY  : register(u0);
RWTexture2D<unorm float2> OutUV : register(u1);

cbuffer Params : register(b0) {
    uint Width;
    uint Height;
    uint Is10Bit;
    uint Pad;
};

float RgbToY709(float3 rgb) {
    float luma = dot(rgb, float3(0.2126, 0.7152, 0.0722));
    return (16.0 / 255.0) + luma * (219.0 / 255.0);
}

float2 RgbToUv709(float3 rgb) {
    float u = dot(rgb, float3(-0.114572, -0.385428,  0.500000));
    float v = dot(rgb, float3( 0.500000, -0.454153, -0.045847));
    return float2((128.0 / 255.0) + u * (224.0 / 255.0),
                  (128.0 / 255.0) + v * (224.0 / 255.0));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 tid : SV_DispatchThreadID) {
    uint x = tid.x * 2u;
    uint y = tid.y * 2u;
    if (x >= Width || y >= Height) return;

    uint x1 = min(x + 1u, Width - 1u);
    uint y1 = min(y + 1u, Height - 1u);

    float3 c00 = SrcBgra.Load(int3(int(x),  int(y),  0)).rgb;
    float3 c10 = SrcBgra.Load(int3(int(x1), int(y),  0)).rgb;
    float3 c01 = SrcBgra.Load(int3(int(x),  int(y1), 0)).rgb;
    float3 c11 = SrcBgra.Load(int3(int(x1), int(y1), 0)).rgb;

    OutY[uint2(x,  y )] = saturate(RgbToY709(c00));
    if (x + 1u < Width) {
        OutY[uint2(x1, y )] = saturate(RgbToY709(c10));
    }
    if (y + 1u < Height) {
        OutY[uint2(x,  y1)] = saturate(RgbToY709(c01));
        if (x + 1u < Width) {
            OutY[uint2(x1, y1)] = saturate(RgbToY709(c11));
        }
    }

    float3 avgRgb = 0.25 * (c00 + c10 + c01 + c11);
    OutUV[tid.xy] = saturate(RgbToUv709(avgRgb));
}
)HLSL";

struct alignas(16) CsColorParams {
    uint32_t width;
    uint32_t height;
    uint32_t is10Bit;
    uint32_t pad;
};

bool AnnexBHasStartHeaders(const uint8_t* data, size_t size, CodecType codec) {
    if (!data || size < 5) return false;
    for (size_t i = 0; i + 4 < size; ++i) {
        size_t scLen = 0;
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            scLen = 3;
        } else if (i + 5 <= size && data[i] == 0 && data[i + 1] == 0 &&
                   data[i + 2] == 0 && data[i + 3] == 1) {
            scLen = 4;
        }
        if (scLen > 0 && i + scLen < size) {
            const uint8_t h = data[i + scLen];
            if (IsHevcCodec(codec)) {
                const uint8_t nalu = static_cast<uint8_t>((h >> 1) & 0x3F);
                if (nalu == 32 || nalu == 33 || nalu == 34) return true; // VPS/SPS/PPS
            } else {
                const uint8_t nalu = static_cast<uint8_t>(h & 0x1F);
                if (nalu == 7 || nalu == 8) return true; // SPS/PPS
            }
        }
    }
    return false;
}

bool AnnexBHasIdr(const uint8_t* data, size_t size, CodecType codec) {
    if (!data || size < 5) return false;
    for (size_t i = 0; i + 4 < size; ++i) {
        size_t scLen = 0;
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            scLen = 3;
        } else if (i + 5 <= size && data[i] == 0 && data[i + 1] == 0 &&
                   data[i + 2] == 0 && data[i + 3] == 1) {
            scLen = 4;
        }
        if (scLen > 0 && i + scLen < size) {
            const uint8_t h = data[i + scLen];
            if (IsHevcCodec(codec)) {
                const uint8_t nalu = static_cast<uint8_t>((h >> 1) & 0x3F);
                if (nalu >= 16 && nalu <= 21) return true; // BLA/IDR/CRA IRAP
            } else {
                const uint8_t nalu = static_cast<uint8_t>(h & 0x1F);
                if (nalu == 5 || nalu == 7) return true;
            }
        }
    }
    return false;
}

} // namespace

AmfEncoder::~AmfEncoder() {
    Shutdown();
}

std::wstring AmfEncoder::BackendName() const {
    if (m_codec == CodecType::HEVC10) {
        return m_useCsColor ? L"HEVC 10-Bit (AMF+CS)" : L"HEVC 10-Bit (AMF Direct)";
    }
    if (m_codec == CodecType::HEVC) {
        return m_useCsColor ? L"HEVC (AMF+CS)" : L"HEVC (AMF Direct)";
    }
    return m_useCsColor ? L"H.264 (AMF+CS)" : L"H.264 (AMF Direct)";
}

bool AmfEncoder::Initialize(ID3D11Device* device,
                            ID3D11DeviceContext* context,
                            uint32_t width,
                            uint32_t height,
                            uint32_t fps,
                            uint64_t bitrateBps,
                            CodecType codec) {
    Logger::Instance().SetThreadBreadcrumb("AMF", L"Initialize: start codec=" + std::to_wstring(static_cast<int>(codec)) +
                                                   L" " + std::to_wstring(width) + L"x" + std::to_wstring(height));
    Logger::Instance().Trace("AMF", L"Initialize begin: codec=" + std::to_wstring(static_cast<int>(codec)) +
                                    L" size=" + std::to_wstring(width) + L"x" + std::to_wstring(height) +
                                    L" fps=" + std::to_wstring(fps) + L" bps=" + std::to_wstring(bitrateBps));

    Shutdown();
    if (!device || !context || width == 0 || height == 0) {
        Logger::Instance().ClearThreadBreadcrumb("AMF");
        return false;
    }
    if (codec != CodecType::H264 && codec != CodecType::HEVC && codec != CodecType::HEVC10) {
        Logger::Instance().ClearThreadBreadcrumb("AMF");
        return false;
    }

    HMODULE dll = LoadLibraryW(L"amfrt64.dll");
    if (!dll) {
        Logger::Instance().Trace("AMF", L"LoadLibraryW(amfrt64.dll) failed err=" + std::to_wstring(GetLastError()));
        Logger::Instance().ClearThreadBreadcrumb("AMF");
        return false;
    }

    auto fnQueryVer = reinterpret_cast<AMFQueryVersion_Fn>(GetProcAddress(dll, "AMFQueryVersion"));
    auto fnInit = reinterpret_cast<AMFInit_Fn>(GetProcAddress(dll, "AMFInit"));
    if (!fnQueryVer || !fnInit) {
        Logger::Instance().Trace("AMF", L"GetProcAddress AMFQueryVersion/AMFInit missing");
        FreeLibrary(dll);
        Logger::Instance().ClearThreadBreadcrumb("AMF");
        return false;
    }

    amf_uint64 runtimeVer = 0;
    if (fnQueryVer(&runtimeVer) != AMF_OK || runtimeVer == 0) {
        Logger::Instance().Trace("AMF", L"AMFQueryVersion failed");
        FreeLibrary(dll);
        Logger::Instance().ClearThreadBreadcrumb("AMF");
        return false;
    }

    AMFFactory* factory = nullptr;
    AMF_RESULT res = fnInit(std::min<amf_uint64>(runtimeVer, kAmfSdkVersion), &factory);
    if (res != AMF_OK || !factory) {
        res = fnInit(runtimeVer, &factory);
    }
    if (res != AMF_OK || !factory) {
        Logger::Instance().Trace("AMF", L"AMFInit failed res=" + std::to_wstring(static_cast<int>(res)));
        FreeLibrary(dll);
        Logger::Instance().ClearThreadBreadcrumb("AMF");
        return false;
    }

    AMFContext* amfCtx = nullptr;
    if (factory->pVtbl->CreateContext(factory, &amfCtx) != AMF_OK || !amfCtx) {
        Logger::Instance().Trace("AMF", L"CreateContext failed");
        FreeLibrary(dll);
        Logger::Instance().ClearThreadBreadcrumb("AMF");
        return false;
    }

    res = amfCtx->pVtbl->InitDX11(amfCtx, device, AMF_DX11_1);
    if (res != AMF_OK) {
        res = amfCtx->pVtbl->InitDX11(amfCtx, device, AMF_DX11_0);
    }
    if (res != AMF_OK) {
        Logger::Instance().Trace("AMF", L"InitDX11 failed res=" + std::to_wstring(static_cast<int>(res)));
        amfCtx->pVtbl->Release(amfCtx);
        FreeLibrary(dll);
        Logger::Instance().ClearThreadBreadcrumb("AMF");
        return false;
    }

    const bool isHevc = IsHevcCodec(codec);
    const bool is10Bit = (codec == CodecType::HEVC10);
    const AMF_SURFACE_FORMAT amfSurfFmt = is10Bit ? AMF_SURFACE_P010 : AMF_SURFACE_NV12;
    const DXGI_FORMAT dxgiYuvFmt = is10Bit ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;

    const wchar_t* compId = isHevc ? kCompHevc : kCompAvc;
    Logger::Instance().SetThreadBreadcrumb("AMF", std::wstring(L"CreateComponent ") + compId);
    AMFComponent* enc = nullptr;
    if (factory->pVtbl->CreateComponent(factory, amfCtx, compId, &enc) != AMF_OK || !enc) {
        Logger::Instance().Trace("AMF", std::wstring(L"CreateComponent failed comp=") + compId);
        amfCtx->pVtbl->Terminate(amfCtx);
        amfCtx->pVtbl->Release(amfCtx);
        FreeLibrary(dll);
        Logger::Instance().ClearThreadBreadcrumb("AMF");
        return false;
    }

    m_dll = dll;
    m_factory = factory;
    m_amfCtx = amfCtx;
    m_encoder = enc;
    m_codec = codec;
    m_is10Bit = is10Bit;
    m_width = width;
    m_height = height;
    m_fps = std::max<uint32_t>(30, fps);
    m_bitrateBps = std::clamp<uint64_t>(bitrateBps, 2000000ULL, 250000000ULL);
    m_device = device;
    m_context = context;

    auto setProp = [&](const wchar_t* key, AMFVariantStruct val) -> AMF_RESULT {
        return enc->pVtbl->SetProperty(enc, key, val);
    };

    const amf_int32 w = static_cast<amf_int32>(width);
    const amf_int32 h = static_cast<amf_int32>(height);
    const amf_uint32 fr = m_fps;
    const amf_int64 targetBr = static_cast<amf_int64>(m_bitrateBps);
    const amf_int64 peakBr = static_cast<amf_int64>(m_bitrateBps + (m_bitrateBps / 2));
    // Give AMF enough VBV burst room (~6 frames) so crisp text/UI keyframes & scroll jumps never crush QP to 45+
    const amf_int64 vbvBits = std::max<amf_int64>(targetBr / std::max<amf_int64>(fr / 6, 6), 1000000);

    if (is10Bit) {
        Logger::Instance().SetThreadBreadcrumb("AMF", L"GetCaps HEVC10 capability check");
        AMFCaps* caps = nullptr;
        AMF_RESULT capsRes = enc->pVtbl->GetCaps(enc, &caps);
        amf_int64 maxProfile = 0;
        bool hasP010Input = false;
        int accelType = -1;
        std::wstring fmtList;

        if (capsRes == AMF_OK && caps) {
            accelType = static_cast<int>(caps->pVtbl->GetAccelerationType(caps));
            AMFVariantStruct profVar{};
            if (caps->pVtbl->GetProperty(caps, L"HevcMaxProfile", &profVar) == AMF_OK) {
                if (profVar.type == AMF_VARIANT_INT64) {
                    maxProfile = profVar.int64Value;
                }
                ClearVariant(profVar);
            }
            AMFIOCaps* inCaps = nullptr;
            if (caps->pVtbl->GetInputCaps(caps, &inCaps) == AMF_OK && inCaps) {
                const amf_int32 numFmts = inCaps->pVtbl->GetNumOfFormats(inCaps);
                for (amf_int32 fi = 0; fi < numFmts && fi < 64; ++fi) {
                    AMF_SURFACE_FORMAT sf = AMF_SURFACE_UNKNOWN;
                    amf_bool isNative = false;
                    if (inCaps->pVtbl->GetFormatAt(inCaps, fi, &sf, &isNative) == AMF_OK) {
                        if (!fmtList.empty()) fmtList += L",";
                        fmtList += std::to_wstring(static_cast<int>(sf));
                        if (isNative) fmtList += L"(N)";
                        if (sf == AMF_SURFACE_P010) {
                            hasP010Input = true;
                        }
                    }
                }
                inCaps->pVtbl->Release(inCaps);
            }
            caps->pVtbl->Release(caps);
        }

        Logger::Instance().Info("AMF-CAPS",
            L"HEVC10 hardware caps: capsRes=" + std::to_wstring(static_cast<int>(capsRes)) +
            L" accel=" + std::to_wstring(accelType) +
            L" HevcMaxProfile=" + std::to_wstring(maxProfile) +
            L" hasP010=" + (hasP010Input ? L"true" : L"false") +
            L" inFormats=[" + fmtList + L"]");

        if (capsRes != AMF_OK || accelType != static_cast<int>(AMF_ACCEL_HARDWARE) ||
            maxProfile < kHevcProfileMain10 || !hasP010Input) {
            Logger::Instance().Warn("AMF-INIT",
                L"GPU hardware VCN does not support 10-bit HEVC Main10/P010 encoding (HevcMaxProfile=" +
                std::to_wstring(maxProfile) + L", hasP010=" + (hasP010Input ? L"true" : L"false") +
                L") — rejecting HEVC10 cleanly for 8-bit HEVC fallback.");
            Logger::Instance().ClearThreadBreadcrumb("AMF");
            Shutdown();
            return false;
        }
    }

    if (isHevc) {
        setProp(L"HevcUsage", MakeInt64(kHevcUsageUltraLowLatency));
        setProp(L"HevcQualityPreset", MakeInt64(kHevcQualitySpeed));
        setProp(L"HevcProfile", MakeInt64(is10Bit ? kHevcProfileMain10 : kHevcProfileMain));
        if (is10Bit) {
            setProp(L"HevcColorBitDepth", MakeInt64(10)); // AMF_COLOR_BIT_DEPTH_10
        }
        setProp(L"HevcFrameSize", MakeSize(w, h));
        setProp(L"HevcFrameRate", MakeRate(fr, 1));
        setProp(L"HevcMaxNumRefFrames", MakeInt64(1));
        setProp(L"LowLatencyInternal", MakeBool(true));
        setProp(L"HevcRateControlMethod", MakeInt64(kHevcRcLatencyConstrainedVbr));
        setProp(L"HevcTargetBitrate", MakeInt64(targetBr));
        setProp(L"HevcPeakBitrate", MakeInt64(peakBr));
        setProp(L"HevcVBVBufferSize", MakeInt64(vbvBits));
        setProp(L"HevcInitialVBVBufferFullness", MakeInt64(64));
        setProp(L"HevcMinQP_I", MakeInt64(12));
        setProp(L"HevcMaxQP_I", MakeInt64(is10Bit ? 26 : 28));
        setProp(L"HevcMinQP_P", MakeInt64(12));
        setProp(L"HevcMaxQP_P", MakeInt64(is10Bit ? 28 : 30));
        setProp(L"HevcDeBlockingFilter", MakeBool(true));
        setProp(L"HevcFillerDataEnable", MakeBool(false));
        setProp(L"HevcRateControlSkipFrameEnable", MakeBool(false));
        setProp(L"HevcHeaderInsertionMode", MakeInt64(kHevcHdrInsertIdrAligned));
        setProp(L"HevcGOPSize", MakeInt64(300));
        setProp(L"HevcGOPSPerIDR", MakeInt64(1));
        setProp(L"HevcSlicesPerFrame", MakeInt64(1));
        setProp(L"HevcEnableVBAQ", MakeBool(true));
        // Embed BT.709 Studio colorimetry in HEVC VUI (exact names from AMD VideoEncoderHEVC.h)
        setProp(L"HevcInColorProfile", MakeInt64(1));      // AMF_VIDEO_CONVERTER_COLOR_PROFILE_709
        setProp(L"HevcOutColorProfile", MakeInt64(1));     // BT.709
        setProp(L"HevcNominalRange", MakeInt64(0));        // Studio 16..235 (matches PSMainNv12)
        setProp(L"HevcInColorPrimaries", MakeInt64(1));    // BT.709
        setProp(L"HevcOutColorPrimaries", MakeInt64(1));   // BT.709
        setProp(L"HevcInColorTransferChar", MakeInt64(1)); // BT.709
        setProp(L"HevcOutColorTransferChar", MakeInt64(1));// BT.709
        setProp(L"HevcQueryTimeout", MakeInt64(8));
    } else {
        setProp(L"Usage", MakeInt64(kAvcUsageUltraLowLatency));
        setProp(L"QualityPreset", MakeInt64(kAvcQualitySpeed));
        setProp(L"Profile", MakeInt64(kAvcProfileConstrainedBaseline));
        setProp(L"FrameSize", MakeSize(w, h));
        setProp(L"FrameRate", MakeRate(fr, 1));
        setProp(L"MaxNumRefFrames", MakeInt64(1));
        setProp(L"BPicturesPattern", MakeInt64(0));
        setProp(L"LowLatencyInternal", MakeBool(true));
        setProp(L"CABACEnable", MakeInt64(kAvcCodingCalv));
        setProp(L"RateControlMethod", MakeInt64(kAvcRcLatencyConstrainedVbr));
        setProp(L"TargetBitrate", MakeInt64(targetBr));
        setProp(L"PeakBitrate", MakeInt64(peakBr));
        setProp(L"VBVBufferSize", MakeInt64(vbvBits));
        setProp(L"InitialVBVBufferFullness", MakeInt64(64));
        setProp(L"MinQP", MakeInt64(12));
        setProp(L"MaxQP", MakeInt64(30));
        setProp(L"FillerDataEnable", MakeBool(false));
        setProp(L"RateControlSkipFrameEnable", MakeBool(false));
        setProp(L"HeaderInsertionSpacing", MakeInt64(300));
        setProp(L"IDRPeriod", MakeInt64(300));
        setProp(L"SlicesPerFrame", MakeInt64(1));
        setProp(L"EnableVBAQ", MakeBool(true));
        setProp(L"InColorProfile", MakeInt64(1));      // BT.709
        setProp(L"OutColorProfile", MakeInt64(1));     // BT.709
        setProp(L"FullRangeColor", MakeBool(false));   // Studio 16..235 (matches PSMainNv12)
        setProp(L"ColorPrimaries", MakeInt64(1));      // BT.709
        setProp(L"TransferCharacteristic", MakeInt64(1)); // BT.709
        setProp(L"QueryTimeout", MakeInt64(8));
    }

    if (m_is10Bit && m_device) {
        UINT fmtSupport = 0;
        if (FAILED(m_device->CheckFormatSupport(DXGI_FORMAT_P010, &fmtSupport)) ||
            (fmtSupport & D3D11_FORMAT_SUPPORT_TEXTURE2D) == 0) {
            Logger::Instance().Warn("AMF-INIT", L"GPU/D3D11 does not support DXGI_FORMAT_P010 — HEVC 10-Bit unavailable");
            Logger::Instance().ClearThreadBreadcrumb("AMF");
            Shutdown();
            return false;
        }
        Logger::Instance().Trace("AMF", L"DXGI_FORMAT_P010 CheckFormatSupport=0x" + FormatHr(static_cast<long>(fmtSupport)));
    }
    Logger::Instance().SetThreadBreadcrumb("AMF", L"enc->Init fmt=" + std::to_wstring(static_cast<int>(amfSurfFmt)) +
                                                   L" " + std::to_wstring(w) + L"x" + std::to_wstring(h));
    Logger::Instance().Trace("AMF", L"Calling encoder->Init(fmt=" + std::to_wstring(static_cast<int>(amfSurfFmt)) +
                                    L", " + std::to_wstring(w) + L"x" + std::to_wstring(h) + L")");
    res = enc->pVtbl->Init(enc, amfSurfFmt, w, h);
    Logger::Instance().Trace("AMF", L"encoder->Init returned res=" + std::to_wstring(static_cast<int>(res)));
    if (res != AMF_OK && codec == CodecType::H264) {
        // Fallback to Baseline profile if ConstrainedBaseline was rejected by older VCE
        setProp(L"Profile", MakeInt64(kAvcProfileBaseline));
        res = enc->pVtbl->Init(enc, AMF_SURFACE_NV12, w, h);
        Logger::Instance().Trace("AMF", L"encoder->Init Baseline fallback returned res=" + std::to_wstring(static_cast<int>(res)));
    }
    if (res != AMF_OK) {
        Logger::Instance().Warn("AMF-INIT",
            L"encoder->Init failed (codec=" + std::to_wstring(static_cast<int>(codec)) +
            L", res=" + std::to_wstring(static_cast<int>(res)) + L")");
        Logger::Instance().ClearThreadBreadcrumb("AMF");
        Shutdown();
        return false;
    }
    m_encoderInitialized = true;

    // Grab ExtraData (SPS/PPS[/VPS]) if exposed
    AMFVariantStruct extraVar{};
    const wchar_t* extraKey = isHevc ? L"HevcExtraData" : L"ExtraData";
    if (enc->pVtbl->GetProperty(enc, extraKey, &extraVar) == AMF_OK) {
        if (extraVar.type == AMF_VARIANT_INTERFACE && extraVar.pInterface) {
            AMFBuffer* buf = nullptr;
            if (extraVar.pInterface->pVtbl->QueryInterface(
                    extraVar.pInterface, &kIID_AMFBuffer, reinterpret_cast<void**>(&buf)) == AMF_OK && buf) {
                const amf_size sz = buf->pVtbl->GetSize(buf);
                const void* ptr = buf->pVtbl->GetNative(buf);
                if (sz > 0 && ptr) {
                    m_extradata.resize(sz);
                    std::memcpy(m_extradata.data(), ptr, sz);
                }
                buf->pVtbl->Release(buf);
            }
        }
        ClearVariant(extraVar);
    }
    Logger::Instance().Trace("AMF", L"Extradata bytes=" + std::to_wstring(m_extradata.size()));

    // Allocate 3 AMF DX11 NV12/P010 surfaces in a ring
    Logger::Instance().SetThreadBreadcrumb("AMF", L"AllocSurface ring");
    for (size_t i = 0; i < kRingSize; ++i) {
        AMF_RESULT allocRes = m_amfCtx->pVtbl->AllocSurface(m_amfCtx, AMF_MEMORY_DX11, amfSurfFmt,
                                                            w, h, &m_amfSurfaces[i]);
        if (allocRes != AMF_OK || !m_amfSurfaces[i]) {
            Logger::Instance().Trace("AMF", L"AllocSurface failed slot=" + std::to_wstring(i) +
                                            L" res=" + std::to_wstring(static_cast<int>(allocRes)));
            Logger::Instance().ClearThreadBreadcrumb("AMF");
            Shutdown();
            return false;
        }
        AMFPlane* plane = m_amfSurfaces[i]->pVtbl->GetPlaneAt(m_amfSurfaces[i], 0);
        if (!plane) {
            Logger::Instance().Trace("AMF", L"GetPlaneAt(0) returned null slot=" + std::to_wstring(i));
            Logger::Instance().ClearThreadBreadcrumb("AMF");
            Shutdown();
            return false;
        }
        auto* tex = reinterpret_cast<ID3D11Texture2D*>(plane->pVtbl->GetNative(plane));
        if (!tex) {
            Logger::Instance().Trace("AMF", L"Plane->GetNative returned null slot=" + std::to_wstring(i));
            Logger::Instance().ClearThreadBreadcrumb("AMF");
            Shutdown();
            return false;
        }
        m_amfTextures[i] = tex;
    }

    // Prefer our cs_5_0 Compute Shader BGRA -> NV12/P010 converter so the Radeon multimedia engine
    // does NOT stall competing between VideoProcessorBlt and VCN encode!
    Logger::Instance().SetThreadBreadcrumb("AMF", L"InitComputeColorConverter");
    m_useCsColor = InitComputeColorConverter();
    Logger::Instance().Trace("AMF", L"InitComputeColorConverter=" + std::wstring(m_useCsColor ? L"true" : L"false") +
                                    L" directCsWrite=" + (m_directCsWrite ? L"true" : L"false"));

    if (!m_useCsColor) {
        // Fallback: D3D11 VideoProcessor for exact BGRA Full (0..255) -> NV12/P010 BT.709 Studio
        if (FAILED(device->QueryInterface(__uuidof(ID3D11VideoDevice), reinterpret_cast<void**>(m_videoDev.GetAddressOf()))) ||
            FAILED(context->QueryInterface(__uuidof(ID3D11VideoContext), reinterpret_cast<void**>(m_videoCtx.GetAddressOf())))) {
            Logger::Instance().Trace("AMF", L"QueryInterface ID3D11VideoDevice/Context failed");
            Logger::Instance().ClearThreadBreadcrumb("AMF");
            Shutdown();
            return false;
        }

        D3D11_VIDEO_PROCESSOR_CONTENT_DESC contentDesc{};
        contentDesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        contentDesc.InputFrameRate = { m_fps, 1 };
        contentDesc.InputWidth = width;
        contentDesc.InputHeight = height;
        contentDesc.OutputFrameRate = { m_fps, 1 };
        contentDesc.OutputWidth = width;
        contentDesc.OutputHeight = height;
        contentDesc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        if (FAILED(m_videoDev->CreateVideoProcessorEnumerator(&contentDesc, m_vpEnum.GetAddressOf())) ||
            FAILED(m_videoDev->CreateVideoProcessor(m_vpEnum.Get(), 0, m_vp.GetAddressOf()))) {
            Shutdown();
            return false;
        }

        m_videoCtx->VideoProcessorSetStreamAutoProcessingMode(m_vp.Get(), 0, FALSE);
        Microsoft::WRL::ComPtr<ID3D11VideoContext1> vc1;
        if (SUCCEEDED(m_videoCtx.As(&vc1)) && vc1) {
            vc1->VideoProcessorSetStreamColorSpace1(m_vp.Get(), 0, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
            vc1->VideoProcessorSetOutputColorSpace1(m_vp.Get(), DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709);
        } else {
            D3D11_VIDEO_PROCESSOR_COLOR_SPACE inCs{};
            inCs.Usage = 0;
            inCs.RGB_Range = 0;
            inCs.YCbCr_Matrix = 1;
            inCs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
            m_videoCtx->VideoProcessorSetStreamColorSpace(m_vp.Get(), 0, &inCs);

            D3D11_VIDEO_PROCESSOR_COLOR_SPACE outCs{};
            outCs.Usage = 0;
            outCs.RGB_Range = 1;
            outCs.YCbCr_Matrix = 1;
            outCs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
            m_videoCtx->VideoProcessorSetOutputColorSpace(m_vp.Get(), &outCs);
        }

        m_directVpWrite = true;
        for (size_t i = 0; i < kRingSize; ++i) {
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outDesc{};
            outDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
            if (FAILED(m_videoDev->CreateVideoProcessorOutputView(
                    m_amfTextures[i], m_vpEnum.Get(), &outDesc, m_amfVpOutViews[i].GetAddressOf()))) {
                m_directVpWrite = false;
            }
        }

        if (!m_directVpWrite) {
            D3D11_TEXTURE2D_DESC yuvDesc{};
            yuvDesc.Width = width;
            yuvDesc.Height = height;
            yuvDesc.MipLevels = 1;
            yuvDesc.ArraySize = 1;
            yuvDesc.Format = dxgiYuvFmt;
            yuvDesc.SampleDesc.Count = 1;
            yuvDesc.Usage = D3D11_USAGE_DEFAULT;
            yuvDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(m_device->CreateTexture2D(&yuvDesc, nullptr, m_vpNv12Tex.GetAddressOf()))) {
                Shutdown();
                return false;
            }
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outDesc{};
            outDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
            if (FAILED(m_videoDev->CreateVideoProcessorOutputView(
                    m_vpNv12Tex.Get(), m_vpEnum.Get(), &outDesc, m_vpOutView.GetAddressOf()))) {
                Shutdown();
                return false;
            }
        }
    }

    m_initialized = true;
    Logger::Instance().ClearThreadBreadcrumb("AMF");
    Logger::Instance().Info("AMF-INIT",
        BackendName() + L" initialized " + std::to_wstring(width) + L"x" + std::to_wstring(height) +
        L"@" + std::to_wstring(m_fps) + L"Hz (" + std::to_wstring(m_bitrateBps / 1000000ULL) +
        L" Mbps, csColor=" + (m_useCsColor ? (m_directCsWrite ? L"direct" : L"copy") : L"vp") + L")");
    return true;
}

bool AmfEncoder::InitComputeColorConverter() {
    if (!m_device || !m_context || m_width < 2 || m_height < 2) return false;

    Microsoft::WRL::ComPtr<ID3DBlob> csBlob;
    Microsoft::WRL::ComPtr<ID3DBlob> errBlob;
    HRESULT hr = D3DCompile(kBgraToYuvCsHlsl,
                            std::strlen(kBgraToYuvCsHlsl),
                            "AmfBgraToYuv.hlsl",
                            nullptr, nullptr,
                            "CSMain", "cs_5_0",
                            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                            &csBlob, &errBlob);
    if (FAILED(hr) || !csBlob) return false;

    if (FAILED(m_device->CreateComputeShader(csBlob->GetBufferPointer(), csBlob->GetBufferSize(), nullptr, &m_csColor))) {
        return false;
    }

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = sizeof(CsColorParams);
    cbDesc.Usage = D3D11_USAGE_DEFAULT;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    CsColorParams params{ m_width, m_height, m_is10Bit ? 1u : 0u, 0u };
    D3D11_SUBRESOURCE_DATA cbData{ &params, 0, 0 };
    if (FAILED(m_device->CreateBuffer(&cbDesc, &cbData, &m_csCb))) {
        m_csColor.Reset();
        return false;
    }

    const DXGI_FORMAT yuvFmt = m_is10Bit ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
    const DXGI_FORMAT yUavFmt = m_is10Bit ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
    const DXGI_FORMAT uvUavFmt = m_is10Bit ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;

    D3D11_UNORDERED_ACCESS_VIEW_DESC yDesc{};
    yDesc.Format = yUavFmt;
    yDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    yDesc.Texture2D.MipSlice = 0;

    D3D11_UNORDERED_ACCESS_VIEW_DESC uvDesc{};
    uvDesc.Format = uvUavFmt;
    uvDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    uvDesc.Texture2D.MipSlice = 0;

    // First try direct UAVs on the AMF DX11 textures (zero copy!) for 8-bit NV12.
    // For 10-bit P010, always use intermediate UAV texture + CopyResource so AMD VCN sees
    // cleanly transitioned/tiled P010 surfaces without UAV write hazards.
    m_directCsWrite = !m_is10Bit;
    if (m_directCsWrite) {
        for (size_t i = 0; i < kRingSize; ++i) {
            if (FAILED(m_device->CreateUnorderedAccessView(m_amfTextures[i], &yDesc, &m_amfCsYUavs[i])) ||
                FAILED(m_device->CreateUnorderedAccessView(m_amfTextures[i], &uvDesc, &m_amfCsUvUavs[i]))) {
                m_directCsWrite = false;
                for (size_t j = 0; j < kRingSize; ++j) {
                    m_amfCsYUavs[j].Reset();
                    m_amfCsUvUavs[j].Reset();
                }
                break;
            }
        }
    }

    if (m_directCsWrite) {
        return true;
    }

    // Otherwise create a single UAV-capable NV12/P010 intermediate texture + GPU CopyResource into AMF slot
    D3D11_TEXTURE2D_DESC td{};
    td.Width = m_width;
    td.Height = m_height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = yuvFmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_csYuvTex)) ||
        FAILED(m_device->CreateUnorderedAccessView(m_csYuvTex.Get(), &yDesc, &m_csYUav)) ||
        FAILED(m_device->CreateUnorderedAccessView(m_csYuvTex.Get(), &uvDesc, &m_csUvUav))) {
        m_csUvUav.Reset();
        m_csYUav.Reset();
        m_csYuvTex.Reset();
        m_csCb.Reset();
        m_csColor.Reset();
        return false;
    }

    return true;
}

bool AmfEncoder::ConvertBgraToYuvCompute(ID3D11Texture2D* bgraTex, size_t slot) {
    if (!m_useCsColor || !m_csColor || !bgraTex) return false;

    if (m_cachedCsInTex != bgraTex || !m_cachedCsInSrv) {
        m_cachedCsInSrv.Reset();
        m_cachedCsInTex = nullptr;
        D3D11_TEXTURE2D_DESC td{};
        bgraTex->GetDesc(&td);
        if ((td.BindFlags & D3D11_BIND_SHADER_RESOURCE) == 0) {
            return false;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = (td.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || td.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS)
                             ? DXGI_FORMAT_B8G8R8A8_UNORM
                             : td.Format;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MipLevels = 1;
        if (FAILED(m_device->CreateShaderResourceView(bgraTex, &srvDesc, &m_cachedCsInSrv))) {
            return false;
        }
        m_cachedCsInTex = bgraTex;
    }

    ID3D11ShaderResourceView* srv = m_cachedCsInSrv.Get();
    ID3D11UnorderedAccessView* uavs[2] = {
        m_directCsWrite ? m_amfCsYUavs[slot].Get() : m_csYUav.Get(),
        m_directCsWrite ? m_amfCsUvUavs[slot].Get() : m_csUvUav.Get()
    };
    ID3D11Buffer* cb = m_csCb.Get();

    const UINT groupsX = ((m_width + 1u) / 2u + 7u) / 8u;
    const UINT groupsY = ((m_height + 1u) / 2u + 7u) / 8u;

    m_context->CSSetShader(m_csColor.Get(), nullptr, 0);
    m_context->CSSetConstantBuffers(0, 1, &cb);
    m_context->CSSetShaderResources(0, 1, &srv);
    m_context->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
    m_context->Dispatch(groupsX, groupsY, 1);

    ID3D11ShaderResourceView* nullSrv = nullptr;
    ID3D11UnorderedAccessView* nullUavs[2] = { nullptr, nullptr };
    m_context->CSSetShaderResources(0, 1, &nullSrv);
    m_context->CSSetUnorderedAccessViews(0, 2, nullUavs, nullptr);
    m_context->CSSetShader(nullptr, nullptr, 0);

    if (!m_directCsWrite) {
        m_context->CopyResource(m_amfTextures[slot], m_csYuvTex.Get());
    }
    return true;
}

bool AmfEncoder::EncodeTexture(ID3D11Texture2D* bgraTex,
                               bool forceKeyframe,
                               std::vector<uint8_t>& outAnnexB,
                               bool& outIsKeyframe) {
    outAnnexB.clear();
    outIsKeyframe = false;
    if (!m_initialized || !bgraTex || !m_encoder) return false;

    const size_t slot = m_ringIdx;
    m_ringIdx = (m_ringIdx + 1) % kRingSize;

    const bool traceFrame = (m_frameCounter < 3);
    if (traceFrame) {
        Logger::Instance().Trace("AMF-ENC", L"EncodeTexture begin frame=" + std::to_wstring(m_frameCounter) +
                                            L" codec=" + std::to_wstring(static_cast<int>(m_codec)) +
                                            L" csColor=" + (m_useCsColor ? (m_directCsWrite ? L"direct" : L"copy") : L"vp"));
    }

    if (m_useCsColor) {
        if (!ConvertBgraToYuvCompute(bgraTex, slot)) {
            Logger::Instance().Warn("AMF-ENC", L"ConvertBgraToYuvCompute failed");
            return false;
        }
    } else {
        if (m_cachedInputTex != bgraTex) {
            m_cachedInputView.Reset();
            m_cachedInputTex = bgraTex;
            D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inDesc{};
            inDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
            if (FAILED(m_videoDev->CreateVideoProcessorInputView(
                    bgraTex, m_vpEnum.Get(), &inDesc, m_cachedInputView.GetAddressOf()))) {
                m_cachedInputTex = nullptr;
                return false;
            }
        }

        ID3D11VideoProcessorOutputView* vpOut = m_directVpWrite ? m_amfVpOutViews[slot].Get() : m_vpOutView.Get();
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable = TRUE;
        stream.pInputSurface = m_cachedInputView.Get();
        if (FAILED(m_videoCtx->VideoProcessorBlt(m_vp.Get(), vpOut, 0, 1, &stream))) {
            return false;
        }

        if (!m_directVpWrite) {
            m_context->CopyResource(m_amfTextures[slot], m_vpNv12Tex.Get());
        }
    }
    // Kick off BGRA->NV12/P010 conversion on the Radeon iGPU immediately before SubmitInput
    m_context->Flush();

    const bool isHevc = IsHevcCodec(m_codec);
    AMFSurface* surf = m_amfSurfaces[slot];
    const amf_pts pts = static_cast<amf_pts>((m_frameCounter++ * 10000000ULL) / m_fps);
    surf->pVtbl->SetPts(surf, pts);

    if (isHevc) {
        surf->pVtbl->SetProperty(surf, L"HevcForcePictureType",
                                 MakeInt64(forceKeyframe ? kHevcPicIdr : kHevcPicNone));
        surf->pVtbl->SetProperty(surf, L"HevcInsertHeader", MakeBool(forceKeyframe));
    } else {
        surf->pVtbl->SetProperty(surf, L"ForcePictureType",
                                 MakeInt64(forceKeyframe ? kAvcPicIdr : kAvcPicNone));
        surf->pVtbl->SetProperty(surf, L"InsertSPS", MakeBool(forceKeyframe));
        surf->pVtbl->SetProperty(surf, L"InsertPPS", MakeBool(forceKeyframe));
    }

    if (traceFrame) {
        Logger::Instance().Trace("AMF-ENC", L"Calling SubmitInput codec=" + std::to_wstring(static_cast<int>(m_codec)) +
                                            L" frame=" + std::to_wstring(m_frameCounter));
        Logger::Instance().SetThreadBreadcrumb("AMF-ENC", L"SubmitInput codec=" + std::to_wstring(static_cast<int>(m_codec)) +
                                                           L" frame=" + std::to_wstring(m_frameCounter));
    }

    AMF_RESULT res = AMF_INPUT_FULL;
    for (int retry = 0; retry < 30; ++retry) {
        res = m_encoder->pVtbl->SubmitInput(m_encoder, reinterpret_cast<AMFData*>(surf));
        if (res != AMF_INPUT_FULL) break;
        if (retry < 4) SwitchToThread(); else Sleep(1);
    }
    if (res != AMF_OK && res != AMF_NEED_MORE_INPUT) {
        Logger::Instance().Trace("AMF-ENC", L"SubmitInput failed res=" + std::to_wstring(static_cast<int>(res)) +
                                            L" codec=" + std::to_wstring(static_cast<int>(m_codec)));
        if (traceFrame) Logger::Instance().ClearThreadBreadcrumb("AMF-ENC");
        return false;
    }

    if (traceFrame) {
        Logger::Instance().SetThreadBreadcrumb("AMF-ENC", L"QueryOutput codec=" + std::to_wstring(static_cast<int>(m_codec)) +
                                                           L" frame=" + std::to_wstring(m_frameCounter));
    }
    AMFData* outData = nullptr;
    for (int poll = 0; poll < 40; ++poll) {
        res = m_encoder->pVtbl->QueryOutput(m_encoder, &outData);
        if (outData != nullptr) break;
        if (res != AMF_REPEAT && res != AMF_OK) break;
        if (poll < 4) SwitchToThread(); else Sleep(1);
    }
    if (traceFrame) Logger::Instance().ClearThreadBreadcrumb("AMF-ENC");
    if (!outData) {
        Logger::Instance().Trace("AMF-ENC", L"QueryOutput empty/failed res=" + std::to_wstring(static_cast<int>(res)) +
                                            L" codec=" + std::to_wstring(static_cast<int>(m_codec)));
        return false;
    }
    if (traceFrame) {
        Logger::Instance().Trace("AMF-ENC", L"Frame encoded ok frame=" + std::to_wstring(m_frameCounter) +
                                            L" codec=" + std::to_wstring(static_cast<int>(m_codec)));
    }

    AMFBuffer* buf = nullptr;
    bool ok = false;
    if (outData->pVtbl->QueryInterface(outData, &kIID_AMFBuffer, reinterpret_cast<void**>(&buf)) == AMF_OK && buf) {
        const void* ptr = buf->pVtbl->GetNative(buf);
        const amf_size sz = buf->pVtbl->GetSize(buf);
        if (ptr && sz > 0) {
            outAnnexB.resize(sz);
            std::memcpy(outAnnexB.data(), ptr, sz);

            AMFVariantStruct dtVar{};
            const wchar_t* dtKey = isHevc ? L"HevcOutputDataType" : L"OutputDataType";
            if (buf->pVtbl->GetProperty(buf, dtKey, &dtVar) == AMF_OK) {
                if (dtVar.type == AMF_VARIANT_INT64) {
                    const amf_int64 idrVal = isHevc ? kHevcOutIdr : kAvcOutIdr;
                    const amf_int64 iVal   = isHevc ? kHevcOutI   : kAvcOutI;
                    if (dtVar.int64Value == idrVal || dtVar.int64Value == iVal) {
                        outIsKeyframe = true;
                    }
                }
                ClearVariant(dtVar);
            }
            if (!outIsKeyframe) {
                outIsKeyframe = AnnexBHasIdr(outAnnexB.data(), outAnnexB.size(), m_codec);
            }

            if (outIsKeyframe && !m_extradata.empty() &&
                !AnnexBHasStartHeaders(outAnnexB.data(), outAnnexB.size(), m_codec)) {
                std::vector<uint8_t> combined;
                combined.reserve(m_extradata.size() + outAnnexB.size());
                combined.insert(combined.end(), m_extradata.begin(), m_extradata.end());
                combined.insert(combined.end(), outAnnexB.begin(), outAnnexB.end());
                outAnnexB.swap(combined);
            }

            if (m_codec == CodecType::H264 && outIsKeyframe) {
                EnsureLowLatencyH264Stream(outAnnexB);
            }
            ok = !outAnnexB.empty();
        }
        buf->pVtbl->Release(buf);
    }
    outData->pVtbl->Release(outData);
    return ok;
}

void AmfEncoder::SetBitrate(uint64_t bitrateBps) {
    if (!m_initialized || !m_encoder) return;
    m_bitrateBps = std::clamp<uint64_t>(bitrateBps, 2000000ULL, 250000000ULL);
    const amf_int64 targetBr = static_cast<amf_int64>(m_bitrateBps);
    const amf_int64 peakBr = static_cast<amf_int64>(m_bitrateBps + (m_bitrateBps / 2));
    const amf_int64 vbvBits = std::max<amf_int64>(targetBr / std::max<amf_int64>(m_fps / 6, 6), 1000000);
    if (IsHevcCodec(m_codec)) {
        m_encoder->pVtbl->SetProperty(m_encoder, L"HevcTargetBitrate", MakeInt64(targetBr));
        m_encoder->pVtbl->SetProperty(m_encoder, L"HevcPeakBitrate", MakeInt64(peakBr));
        m_encoder->pVtbl->SetProperty(m_encoder, L"HevcVBVBufferSize", MakeInt64(vbvBits));
    } else {
        m_encoder->pVtbl->SetProperty(m_encoder, L"TargetBitrate", MakeInt64(targetBr));
        m_encoder->pVtbl->SetProperty(m_encoder, L"PeakBitrate", MakeInt64(peakBr));
        m_encoder->pVtbl->SetProperty(m_encoder, L"VBVBufferSize", MakeInt64(vbvBits));
    }
}

void AmfEncoder::Shutdown() {
    m_initialized = false;
    m_is10Bit = false;
    m_useCsColor = false;
    m_directCsWrite = false;
    m_cachedInputView.Reset();
    m_cachedInputTex = nullptr;
    m_cachedCsInSrv.Reset();
    m_cachedCsInTex = nullptr;
    m_extradata.clear();

    for (size_t i = 0; i < kRingSize; ++i) {
        m_amfCsYUavs[i].Reset();
        m_amfCsUvUavs[i].Reset();
        m_amfVpOutViews[i].Reset();
        m_amfTextures[i] = nullptr;
        if (m_amfSurfaces[i]) {
            m_amfSurfaces[i]->pVtbl->Release(m_amfSurfaces[i]);
            m_amfSurfaces[i] = nullptr;
        }
    }

    m_csUvUav.Reset();
    m_csYUav.Reset();
    m_csYuvTex.Reset();
    m_csCb.Reset();
    m_csColor.Reset();

    m_vpOutView.Reset();
    m_vpNv12Tex.Reset();
    m_vp.Reset();
    m_vpEnum.Reset();
    m_videoCtx.Reset();
    m_videoDev.Reset();
    m_context.Reset();
    m_device.Reset();

    if (m_encoder || m_amfCtx || m_dll) {
        Logger::Instance().Trace("AMF", L"Shutdown begin");
        Logger::Instance().SetThreadBreadcrumb("AMF", L"Shutdown");
    }

    if (m_encoder) {
        if (m_encoderInitialized) {
            Logger::Instance().Trace("AMF", L"Calling encoder->Terminate");
            m_encoder->pVtbl->Terminate(m_encoder);
            m_encoderInitialized = false;
        }
        Logger::Instance().Trace("AMF", L"Calling encoder->Release");
        m_encoder->pVtbl->Release(m_encoder);
        m_encoder = nullptr;
    }
    if (m_amfCtx) {
        Logger::Instance().Trace("AMF", L"Calling amfCtx->Terminate/Release");
        m_amfCtx->pVtbl->Terminate(m_amfCtx);
        m_amfCtx->pVtbl->Release(m_amfCtx);
        m_amfCtx = nullptr;
    }
    m_factory = nullptr;
    if (m_dll) {
        Logger::Instance().Trace("AMF", L"Calling FreeLibrary(amfrt64.dll)");
        FreeLibrary(m_dll);
        m_dll = nullptr;
        Logger::Instance().Trace("AMF", L"Shutdown complete");
    }
    Logger::Instance().ClearThreadBreadcrumb("AMF");
}

} // namespace s2p
