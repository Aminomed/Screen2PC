#include "D3D11Renderer.h"
#include "../common/AppIcon.h"
#include "../common/KvmInput.h"
#include "../common/Lang.h"
#include "../common/Logger.h"
#include "../common/NetworkQuality.h"

#include <d3dcompiler.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

namespace s2p {

namespace {

class StreamDropTarget final : public IDropTarget {
public:
    explicit StreamDropTarget(D3D11Renderer* owner) : m_owner(owner) {}
    void Detach() { m_owner = nullptr; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refCount; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_refCount;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* pDataObj, DWORD, POINTL, DWORD* pdwEffect) override {
        m_hasFiles = HasDropFiles(pDataObj);
        if (pdwEffect) *pdwEffect = m_hasFiles ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        if (m_hasFiles && m_owner) {
            m_owner->NotifyOleDragState(true);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* pdwEffect) override {
        if (pdwEffect) *pdwEffect = m_hasFiles ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        m_hasFiles = false;
        if (m_owner) {
            m_owner->NotifyOleDragState(false);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD, POINTL, DWORD* pdwEffect) override {
        m_hasFiles = false;
        if (m_owner) {
            m_owner->NotifyOleDragState(false);
        }
        std::vector<std::wstring> files;
        if (pDataObj) {
            FORMATETC fmt{ CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
            STGMEDIUM stg{};
            if (SUCCEEDED(pDataObj->GetData(&fmt, &stg))) {
                if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
                    HDROP hDrop = static_cast<HDROP>(GlobalLock(stg.hGlobal));
                    if (hDrop) {
                        UINT cnt = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
                        files.reserve(cnt);
                        for (UINT i = 0; i < cnt; ++i) {
                            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                            if (len > 0 && len < 32768) {
                                std::wstring path(len, L'\0');
                                DragQueryFileW(hDrop, i, path.data(), len + 1);
                                files.push_back(std::move(path));
                            }
                        }
                        GlobalUnlock(stg.hGlobal);
                    }
                }
                ReleaseStgMedium(&stg);
            }
        }
        if (pdwEffect) *pdwEffect = files.empty() ? DROPEFFECT_NONE : DROPEFFECT_COPY;
        if (!files.empty() && m_owner) {
            m_owner->NotifyOleDropFiles(files);
        }
        return S_OK;
    }

private:
    static bool HasDropFiles(IDataObject* pDataObj) {
        if (!pDataObj) return false;
        FORMATETC fmt{ CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        return pDataObj->QueryGetData(&fmt) == S_OK;
    }

    std::atomic<ULONG> m_refCount{ 1 };
    D3D11Renderer* m_owner = nullptr;
    bool m_hasFiles = false;
};

const char* kQuadShaderSrc = R"(
cbuffer QuadCB : register(b0) {
    float4 rectNorm; // xy = offset in clip space (-1..1), zw = size in clip space
};

cbuffer ColorCB : register(b1) {
    float4 params0; // x=gammaPower, y=contrast, z=saturation, w=whiteScale
    float4 params1; // x=redGain, y=greenGain, z=blueGain, w=isHdrOutput
};

struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID) {
    // Full-quad triangle strip: 0:(0,0), 1:(1,0), 2:(0,1), 3:(1,1)
    float2 uv = float2((vid & 1) ? 1.0 : 0.0, (vid & 2) ? 1.0 : 0.0);
    VSOut o;
    float x = rectNorm.x + uv.x * rectNorm.z;
    float y = rectNorm.y - uv.y * rectNorm.w;
    o.pos = float4(x, y, 0.0, 1.0);
    o.uv = uv;
    return o;
}

Texture2D tex0 : register(t0);
Texture2D<float2> texUV : register(t1);
SamplerState samp0 : register(s0);

float3 ApplyColorGrade(float3 rgb) {
    rgb = saturate(rgb);
    rgb = saturate((rgb - 0.5) * params0.y + 0.5);
    rgb = pow(max(rgb, 1e-6), params0.x) * step(1e-6, rgb);
    float luma = dot(rgb, float3(0.2126, 0.7152, 0.0722));
    rgb = lerp(luma.xxx, rgb, params0.z);
    rgb = max(rgb, 0.0) * params1.xyz * params0.w;
    if (params1.w < 0.5) {
        rgb = saturate(rgb);
    }
    return rgb;
}

float4 PSMain(VSOut i) : SV_Target {
    float4 sampleCol = tex0.Sample(samp0, i.uv);
    return float4(ApplyColorGrade(sampleCol.rgb), sampleCol.a);
}

float4 PSMainNv12(VSOut i) : SV_Target {
    uint yW = 1, yH = 1;
    tex0.GetDimensions(yW, yH);
    float2 texel = 1.0 / float2(max(float(yW), 1.0), max(float(yH), 1.0));

    // Exact center luma + 4-neighbor micro-contrast (CAS-style unsharp mask for crisp text over 4:2:0)
    float yC = tex0.Sample(samp0, i.uv).r;
    float yN = tex0.Sample(samp0, i.uv + float2(0.0, -texel.y)).r;
    float yS = tex0.Sample(samp0, i.uv + float2(0.0,  texel.y)).r;
    float yW0 = tex0.Sample(samp0, i.uv + float2(-texel.x, 0.0)).r;
    float yE = tex0.Sample(samp0, i.uv + float2( texel.x, 0.0)).r;
    float yAvg = 0.25 * (yN + yS + yW0 + yE);
    // Clamp sharpening near extremes so there is zero ringing/haloing on white pages
    float edgeDetail = clamp(yC - yAvg, -0.06, 0.06);
    float yVal = saturate(yC + edgeDetail * 0.35);

    // Offset UV sample by +0.25 luma texel horizontally to align MPEG-2/H.264/HEVC left-sited 4:2:0 chroma
    float2 uvVal = texUV.Sample(samp0, i.uv + float2(0.25 * texel.x, 0.0)).rg;
    float y = (yVal - (16.0 / 255.0)) * (255.0 / 219.0);
    float u = (uvVal.x - (128.0 / 255.0)) * (255.0 / 224.0);
    float v = (uvVal.y - (128.0 / 255.0)) * (255.0 / 224.0);
    float3 rgb;
    rgb.r = y + 1.5748 * v;
    rgb.g = y - 0.187324 * u - 0.468124 * v;
    rgb.b = y + 1.8556 * u;
    return float4(ApplyColorGrade(rgb), 1.0);
}
)";

struct QuadCB {
    float x, y, w, h;
};

const wchar_t* kRendererClass = L"Screen2PCRenderWnd";

bool QueryDisplayConfigSdrWhiteScale(const wchar_t* gdiDeviceName, float& outScale) {
    UINT32 numPaths = 0;
    UINT32 numModes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &numPaths, &numModes) != ERROR_SUCCESS || numPaths == 0) {
        return false;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(numPaths);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(numModes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &numPaths, paths.data(), &numModes, modes.data(), nullptr) != ERROR_SUCCESS) {
        return false;
    }

    for (UINT32 i = 0; i < numPaths; ++i) {
        const auto& p = paths[i];
        DISPLAYCONFIG_SOURCE_DEVICE_NAME srcName{};
        srcName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        srcName.header.size = sizeof(srcName);
        srcName.header.adapterId = p.sourceInfo.adapterId;
        srcName.header.id = p.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&srcName.header) == ERROR_SUCCESS &&
            _wcsicmp(srcName.viewGdiDeviceName, gdiDeviceName) == 0) {
            DISPLAYCONFIG_SDR_WHITE_LEVEL sdrWhite{};
            sdrWhite.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            sdrWhite.header.size = sizeof(sdrWhite);
            sdrWhite.header.adapterId = p.targetInfo.adapterId;
            sdrWhite.header.id = p.targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&sdrWhite.header) == ERROR_SUCCESS && sdrWhite.SDRWhiteLevel >= 500) {
                outScale = std::clamp(static_cast<float>(sdrWhite.SDRWhiteLevel) / 1000.0f, 1.0f, 12.5f);
                return true;
            }
            return false;
        }
    }
    return false;
}

LRESULT CALLBACK StaticRenderWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    D3D11Renderer* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<D3D11Renderer*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<D3D11Renderer*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void RegisterRenderClassOnce() {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = StaticRenderWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = s2p::LoadAppLargeIcon();
    wc.hIconSm = s2p::LoadAppSmallIcon();
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kRendererClass;
    RegisterClassExW(&wc);
    registered = true;
}

} // namespace

bool D3D11Renderer::QueryMonitorHdrInfo(HMONITOR hMon, MonitorHdrInfo& out) {
    out = MonitorHdrInfo{};
    out.colorSpaceLabel = L"SDR";
    if (!hMon) return false;

    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) {
        return false;
    }

    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return false;
    }

    bool matched = false;
    for (UINT ai = 0; !matched; ++ai) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) break;

        for (UINT oi = 0; !matched; ++oi) {
            ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND) break;

            ComPtr<IDXGIOutput6> out6;
            if (SUCCEEDED(output.As(&out6)) && out6) {
                DXGI_OUTPUT_DESC1 d1{};
                if (SUCCEEDED(out6->GetDesc1(&d1))) {
                    if (d1.Monitor == hMon || _wcsicmp(d1.DeviceName, mi.szDevice) == 0) {
                        matched = true;
                        out.isHdr = (d1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
                        out.colorSpaceLabel = out.isHdr ? L"HDR10" : L"SDR";
                        break;
                    }
                }
            } else {
                DXGI_OUTPUT_DESC d{};
                if (SUCCEEDED(output->GetDesc(&d))) {
                    if (d.Monitor == hMon || _wcsicmp(d.DeviceName, mi.szDevice) == 0) {
                        matched = true;
                        out.isHdr = false;
                        out.colorSpaceLabel = L"SDR";
                        break;
                    }
                }
            }
        }
    }

    if (out.isHdr) {
        float scale = 2.5f; // Default 200 nits if QueryDisplayConfig is unavailable
        if (QueryDisplayConfigSdrWhiteScale(mi.szDevice, scale)) {
            out.sdrWhiteScale = scale;
        } else {
            out.sdrWhiteScale = 2.5f;
        }
    } else {
        out.sdrWhiteScale = 1.0f;
    }
    return matched;
}

D3D11Renderer::D3D11Renderer() {
    m_wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

D3D11Renderer::~D3D11Renderer() {
    Destroy();
    if (m_wakeEvent) {
        CloseHandle(m_wakeEvent);
        m_wakeEvent = nullptr;
    }
}

void D3D11Renderer::SignalWake() {
    if (m_wakeEvent) {
        SetEvent(m_wakeEvent);
    }
}

void D3D11Renderer::ShowFromHidden() {
    m_hiddenByUser.store(false);
    if (m_hwnd && IsWindow(m_hwnd)) {
        if (IsIconic(m_hwnd)) {
            ShowWindow(m_hwnd, SW_RESTORE);
        } else {
            ShowWindow(m_hwnd, SW_SHOW);
        }
        SetForegroundWindow(m_hwnd);
    }
    m_needRepaint.store(true);
    SignalWake();
}

void D3D11Renderer::SetColorConfig(const MonitorColorConfig& cfg) {
    MonitorColorConfig clamped = cfg;
    ClampColorConfig(clamped);
    if (clamped.hdrOutputEnabled != m_colorConfig.hdrOutputEnabled && m_monitorIsHdr) {
        m_needSwapChainRebuild = true;
    }
    if (clamped != m_colorConfig) {
        m_colorConfig = clamped;
        m_colorCbDirty = true;
        m_needRepaint.store(true);
    }
}

void D3D11Renderer::SetSmoothVSync(bool enabled) {
    bool prev = m_smoothVSync.exchange(enabled, std::memory_order_relaxed);
    if (prev != enabled) {
        m_needRepaint.store(true, std::memory_order_release);
        SignalWake();
    }
}

void D3D11Renderer::UpdateTitle() {
    if (!m_hwnd) return;
    std::wstring kvmState;
    if (!m_kvmEnabled) {
        kvmState = L"[KVM AUS - Strg+Alt+K]";
    } else if (m_kvmCaptured) {
        kvmState = L"[KVM AN (Alle Bildschirme) - ESC / Strg+Alt+K loest Maus]";
    } else {
        kvmState = L"[KVM BEREIT (Klick ins Bild) - Strg+Alt+K]";
    }
    std::wstring hdrTag = m_hdrSwapChain ? L" [HDR scRGB]" : L"";
    std::wstring title = L"Screen2PC Display " + std::to_wstring(m_monitorIndex + 1) +
                         L" (" + std::to_wstring(m_srcWidth) + L"x" + std::to_wstring(m_srcHeight) +
                         L")" + hdrTag + L" - F11 Vollbild / ESC Fenster - " + kvmState;
    SetWindowTextW(m_hwnd, title.c_str());
}

void D3D11Renderer::UpdateCursorClip() {
    if (!m_hwnd || !m_kvmEnabled || !m_kvmCaptured) {
        ClipCursor(nullptr);
        return;
    }
    RECT rc{};
    if (!GetClientRect(m_hwnd, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) {
        return;
    }
    POINT tl{ rc.left, rc.top };
    POINT br{ rc.right, rc.bottom };
    ClientToScreen(m_hwnd, &tl);
    ClientToScreen(m_hwnd, &br);

    RECT clip{ tl.x, tl.y, br.x, br.y };
    if (clip.right - clip.left > 16 && clip.bottom - clip.top > 16) {
        clip.left += 8;
        clip.top += 8;
        clip.right -= 8;
        clip.bottom -= 8;
    }
    ClipCursor(&clip);
}

void D3D11Renderer::SetKvmCapture(bool captured) {
    if (!m_kvmEnabled) captured = false;
    if (captured == m_kvmCaptured) {
        if (captured) UpdateCursorClip();
        return;
    }
    m_kvmCaptured = captured;
    m_pendingRelDx = 0;
    m_pendingRelDy = 0;
    m_relAccumX = 0.0;
    m_relAccumY = 0.0;
    m_wheelAccumV = 0.0;
    m_wheelAccumH = 0.0;
    m_hasLastAbsRaw = false;

    if (m_kvmCaptured && m_hwnd) {
        UpdateCursorClip();
        SetCursor(nullptr);
    } else {
        ClipCursor(nullptr);
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    }
    UpdateTitle();
}

void D3D11Renderer::SetKvmMouseSpeedPct(uint32_t pct) {
    m_kvmMouseSpeedPct.store(KvmInput::ClampSpeedPct(pct), std::memory_order_relaxed);
}

void D3D11Renderer::SetKvmScrollSpeedPct(uint32_t pct) {
    m_kvmScrollSpeedPct.store(KvmInput::ClampSpeedPct(pct), std::memory_order_relaxed);
}

void D3D11Renderer::ReleaseRemoteModifiers(bool force) {
    if ((!force && !m_kvmEnabled) || !m_kvmKeyCb) return;
    struct ModSpec {
        uint16_t vk;
        uint8_t isExtended;
    };
    const ModSpec mods[] = {
        { VK_LCONTROL, 0 },
        { VK_RCONTROL, 1 },
        { VK_LMENU,    0 },
        { VK_RMENU,    1 },
        { VK_LSHIFT,   0 },
        { VK_RSHIFT,   0 },
        { VK_LWIN,     1 },
        { VK_RWIN,     1 }
    };
    for (const auto& m : mods) {
        KvmKeyEvent ev{};
        ev.vk = m.vk;
        ev.scanCode = static_cast<uint16_t>(MapVirtualKeyW(m.vk, MAPVK_VK_TO_VSC));
        ev.isDown = 0;
        ev.isExtended = m.isExtended;
        ev.flags = (ev.scanCode != 0) ? kKeyFlagUseScancode : kKeyFlagNone;
        m_kvmKeyCb(ev);
    }
}

void D3D11Renderer::ExecutePanicReleaseOnWindowThread() {
    m_suppressKeyUpMask = 0;
    m_suppressKeyUpVk = 0;
    m_suppressEscUp = false;
    m_escReleasedCapture = true;
    m_unicodeDownMap.clear();
    ReleaseRemoteModifiers(true);
    SetKvmCapture(false);
    if (m_kvmEnabled) {
        m_kvmEnabled = false;
        if (m_kvmToggleCb) {
            m_kvmToggleCb(false);
        }
    }
    if (m_fullscreen) {
        SetFullscreen(false);
    }
    UpdateTitle();
    m_needRepaint.store(true, std::memory_order_release);
    SignalWake();
}

void D3D11Renderer::ForcePanicRelease() {
    HWND hwnd = m_hwnd;
    if (!hwnd) {
        ReleaseRemoteModifiers(true);
        m_kvmEnabled = false;
        m_kvmCaptured = false;
        if (m_kvmToggleCb) {
            m_kvmToggleCb(false);
        }
        return;
    }
    if (GetCurrentThreadId() == GetWindowThreadProcessId(hwnd, nullptr)) {
        ExecutePanicReleaseOnWindowThread();
    } else {
        ReleaseRemoteModifiers(true);
        PostMessageW(hwnd, WM_APP + 120, 0, 0);
        SignalWake();
    }
}

void D3D11Renderer::SetKvmEnabled(bool enabled) {
    if (!enabled) {
        m_suppressKeyUpMask = 0;
        m_suppressKeyUpVk = 0;
        m_unicodeDownMap.clear();
        SetKvmCapture(false);
        ReleaseRemoteModifiers();
    }
    m_kvmEnabled = enabled;
    if (enabled && m_hwnd && GetForegroundWindow() == m_hwnd && m_fullscreen && !m_escReleasedCapture) {
        SetKvmCapture(true);
    }
    UpdateTitle();
}

void D3D11Renderer::FlushRelativeMouseMove() {
    if (!m_kvmEnabled || !m_kvmMouseCb) {
        m_pendingRelDx = 0;
        m_pendingRelDy = 0;
        return;
    }
    if (m_pendingRelDx == 0 && m_pendingRelDy == 0) {
        return;
    }
    int32_t scaledDx = 0;
    int32_t scaledDy = 0;
    KvmInput::ScaleRelativeDelta(
        m_pendingRelDx, m_pendingRelDy,
        m_kvmMouseSpeedPct.load(std::memory_order_relaxed),
        m_relAccumX, m_relAccumY, scaledDx, scaledDy);
    m_pendingRelDx = 0;
    m_pendingRelDy = 0;
    if (scaledDx == 0 && scaledDy == 0) {
        return;
    }
    KvmMouseEvent ev{};
    ev.monitorIndex = m_monitorIndex;
    ev.action = kMouseMove;
    ev.isRelative = 1;
    ev.normX = static_cast<float>(scaledDx);
    ev.normY = static_cast<float>(scaledDy);
    ev.wheelDelta = 0;
    m_kvmMouseCb(ev);

    // Seamless Edge KVM (100% user-mode, hook-free): if the Laptop cursor is already against
    // the configured edge and the user pushes further past it, release KVM capture cleanly.
    const auto edge = static_cast<EdgeKvmMode>(m_edgeKvmMode.load(std::memory_order_relaxed));
    if (m_kvmCaptured && edge != EdgeKvmMode::Off && m_cursorVisible && m_srcWidth >= 64 && m_srcHeight >= 64) {
        const int32_t maxX = static_cast<int32_t>(m_srcWidth) - 1;
        const int32_t maxY = static_cast<int32_t>(m_srcHeight) - 1;
        int32_t pushDelta = 0;
        if (edge == EdgeKvmMode::Left && m_cursorX <= 3 && scaledDx < 0) pushDelta = -scaledDx;
        else if (edge == EdgeKvmMode::Right && m_cursorX >= maxX - 3 && scaledDx > 0) pushDelta = scaledDx;
        else if (edge == EdgeKvmMode::Top && m_cursorY <= 3 && scaledDy < 0) pushDelta = -scaledDy;
        else if (edge == EdgeKvmMode::Bottom && m_cursorY >= maxY - 3 && scaledDy > 0) pushDelta = scaledDy;

        if (pushDelta > 0) {
            const uint64_t now = GetTickCount64();
            if (m_edgePushStartTick == 0) m_edgePushStartTick = now;
            m_edgeOvershootPx += pushDelta;
            if (m_edgeOvershootPx >= 24 && (now - m_edgePushStartTick) >= 70) {
                m_edgeOvershootPx = 0;
                m_edgePushStartTick = 0;
                m_edgeReleaseTick = now;
                m_escReleasedCapture = false;
                SetKvmCapture(false);
                if (m_hwnd) {
                    RECT wr{};
                    if (GetWindowRect(m_hwnd, &wr)) {
                        int px = (wr.left + wr.right) / 2;
                        int py = (wr.top + wr.bottom) / 2;
                        if (edge == EdgeKvmMode::Left) {
                            px = wr.left - 8;
                            py = wr.top + static_cast<int>((static_cast<int64_t>(std::clamp(m_cursorY, 0, maxY)) * (wr.bottom - wr.top)) / std::max(1, maxY));
                        } else if (edge == EdgeKvmMode::Right) {
                            px = wr.right + 8;
                            py = wr.top + static_cast<int>((static_cast<int64_t>(std::clamp(m_cursorY, 0, maxY)) * (wr.bottom - wr.top)) / std::max(1, maxY));
                        } else if (edge == EdgeKvmMode::Top) {
                            px = wr.left + static_cast<int>((static_cast<int64_t>(std::clamp(m_cursorX, 0, maxX)) * (wr.right - wr.left)) / std::max(1, maxX));
                            py = wr.top - 8;
                        } else if (edge == EdgeKvmMode::Bottom) {
                            px = wr.left + static_cast<int>((static_cast<int64_t>(std::clamp(m_cursorX, 0, maxX)) * (wr.right - wr.left)) / std::max(1, maxX));
                            py = wr.bottom + 8;
                        }
                        SetCursorPos(px, py);
                    }
                }
            }
        } else {
            m_edgeOvershootPx = 0;
            m_edgePushStartTick = 0;
        }
    } else {
        m_edgeOvershootPx = 0;
        m_edgePushStartTick = 0;
    }
}

void D3D11Renderer::WarpSurfaceCursorToClientPoint(int32_t clientX, int32_t clientY) {
    if (!m_kvmEnabled || !m_kvmMouseCb) return;
    float nx = 0.0f, ny = 0.0f;
    if (!KvmInput::MapWindowClientToDisplayNorm(
            clientX, clientY, m_winWidth, m_winHeight, m_srcWidth, m_srcHeight, nx, ny)) {
        return;
    }
    KvmMouseEvent ev{};
    ev.monitorIndex = m_monitorIndex;
    ev.action = kMouseMove;
    ev.isRelative = 0;
    ev.normX = nx;
    ev.normY = ny;
    ev.wheelDelta = 0;
    m_kvmMouseCb(ev);
}

void D3D11Renderer::EmitMouseEvent(uint8_t action, int32_t clientX, int32_t clientY, int32_t wheelDelta) {
    if (!m_kvmEnabled || !m_kvmMouseCb) return;

    if (action == kMouseWheel || action == kMouseHWheel) {
        double& accum = (action == kMouseWheel) ? m_wheelAccumV : m_wheelAccumH;
        wheelDelta = KvmInput::ScaleScrollDelta(
            wheelDelta, m_kvmScrollSpeedPct.load(std::memory_order_relaxed), accum);
        if (wheelDelta == 0) {
            return;
        }
    }

    if (m_kvmCaptured) {
        if (action == kMouseMove) {
            return; // Handled via WM_INPUT raw deltas for unrestricted multi-monitor roaming
        }
        FlushRelativeMouseMove();
        KvmMouseEvent ev{};
        ev.monitorIndex = m_monitorIndex;
        ev.action = action;
        ev.isRelative = 1;
        ev.normX = 0.0f;
        ev.normY = 0.0f;
        ev.wheelDelta = wheelDelta;
        m_kvmMouseCb(ev);
        return;
    }

    float nx = 0.0f, ny = 0.0f;
    bool inside = KvmInput::MapWindowClientToDisplayNorm(
        clientX, clientY, m_winWidth, m_winHeight, m_srcWidth, m_srcHeight, nx, ny);

    bool isButtonUp = (action == kMouseLeftUp || action == kMouseRightUp ||
                       action == kMouseMidUp || action == kMouseX1Up || action == kMouseX2Up);
    if (!inside && !isButtonUp) {
        return;
    }

    if (action == kMouseMove) {
        if (m_fullscreen && !m_escReleasedCapture && GetForegroundWindow() == m_hwnd && inside) {
            WarpSurfaceCursorToClientPoint(clientX, clientY);
            SetKvmCapture(true);
        }
        return;
    }

    bool isButtonDown = (action == kMouseLeftDown || action == kMouseRightDown ||
                         action == kMouseMidDown || action == kMouseX1Down || action == kMouseX2Down);
    if (isButtonDown && inside) {
        m_escReleasedCapture = false;
        WarpSurfaceCursorToClientPoint(clientX, clientY);
        SetKvmCapture(true);
        KvmMouseEvent ev{};
        ev.monitorIndex = m_monitorIndex;
        ev.action = action;
        ev.isRelative = 1;
        ev.normX = 0.0f;
        ev.normY = 0.0f;
        ev.wheelDelta = wheelDelta;
        m_kvmMouseCb(ev);
        return;
    }

    KvmMouseEvent ev{};
    ev.monitorIndex = m_monitorIndex;
    ev.action = action;
    ev.isRelative = 0;
    ev.normX = nx;
    ev.normY = ny;
    ev.wheelDelta = wheelDelta;
    m_kvmMouseCb(ev);
}

bool D3D11Renderer::Create(uint32_t monitorIndex,
                           const RECT& targetMonitorRect,
                           uint32_t sourceWidth,
                           uint32_t sourceHeight,
                           bool startFullscreen) {
    Destroy();
    RegisterRenderClassOnce();
    if (!m_wakeEvent) {
        m_wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }

    m_monitorIndex = monitorIndex;
    m_targetRect = targetMonitorRect;
    m_srcWidth = std::max<uint32_t>(sourceWidth, 1);
    m_srcHeight = std::max<uint32_t>(sourceHeight, 1);
    m_fullscreen = startFullscreen;
    m_hiddenByUser.store(false);
    m_hasPendingWork.store(false);
    m_deviceLost.store(false);
    m_kvmCaptured = false;
    m_escReleasedCapture = false;
    m_suppressEscUp = false;

    int monW = targetMonitorRect.right - targetMonitorRect.left;
    int monH = targetMonitorRect.bottom - targetMonitorRect.top;
    if (monW <= 0) monW = static_cast<int>(m_srcWidth);
    if (monH <= 0) monH = static_cast<int>(m_srcHeight);

    DWORD style = m_fullscreen ? WS_POPUP : WS_OVERLAPPEDWINDOW;
    int x = m_fullscreen ? targetMonitorRect.left : (targetMonitorRect.left + 80);
    int y = m_fullscreen ? targetMonitorRect.top : (targetMonitorRect.top + 80);
    int w = m_fullscreen ? monW : std::clamp(monW - 160, std::min(monW, 320), 1280);
    int h = m_fullscreen ? monH : std::clamp(monH - 160, std::min(monH, 240), 720);

    std::wstring title = L"Screen2PC Display " + std::to_wstring(monitorIndex + 1);

    m_hwnd = CreateWindowExW(
        0, kRendererClass, title.c_str(), style,
        x, y, w, h, nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (!m_hwnd) {
        Logger::Instance().Error("RND-WND", L"CreateWindowExW failed, err=" + std::to_wstring(GetLastError()));
        return false;
    }

    m_currentMonitor = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
    MonitorHdrInfo hdrInfo{};
    QueryMonitorHdrInfo(m_currentMonitor, hdrInfo);
    m_monitorIsHdr = hdrInfo.isHdr;
    m_osSdrWhiteScale = hdrInfo.sdrWhiteScale;
    m_needSwapChainRebuild = false;

    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x02;
    rid.dwFlags = 0;
    rid.hwndTarget = nullptr; // Follow active keyboard focus across stream windows
    RegisterRawInputDevices(&rid, 1, sizeof(rid));

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    m_winWidth = std::max<uint32_t>(1, static_cast<uint32_t>(rc.right - rc.left));
    m_winHeight = std::max<uint32_t>(1, static_cast<uint32_t>(rc.bottom - rc.top));

    bool ok = false;
    {
        std::lock_guard<std::mutex> gpuLock(m_gpuMutex);
        ok = CreateDeviceAndShaders() &&
             CreateSwapChain(m_winWidth, m_winHeight) &&
             EnsureFrameTexture(m_srcWidth, m_srcHeight);
        if (ok) {
            m_deviceGen.fetch_add(1, std::memory_order_release);
        }
    }
    if (!ok) {
        Destroy();
        return false;
    }
    UpdateTitle();

    ShowWindow(m_hwnd, (m_fullscreen && monitorIndex > 0) ? SW_SHOWNOACTIVATE : SW_SHOW);
    UpdateWindow(m_hwnd);
    if (m_fullscreen && monitorIndex == 0) {
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);
    }
    auto* dropTarget = new StreamDropTarget(this);
    if (SUCCEEDED(RegisterDragDrop(m_hwnd, dropTarget))) {
        m_dropTarget = dropTarget;
    } else {
        dropTarget->Detach();
        dropTarget->Release();
        DragAcceptFiles(m_hwnd, TRUE);
    }
    return true;
}

void D3D11Renderer::Destroy() {
    SetKvmCapture(false);
    if (m_hwnd && GetCapture() == m_hwnd) {
        ReleaseCapture();
    }
    m_hudDraggingVol = false;
    m_dragHoverActive.store(false, std::memory_order_relaxed);
    if (m_dropTarget) {
        if (m_hwnd && IsWindow(m_hwnd)) {
            RevokeDragDrop(m_hwnd);
        }
        static_cast<StreamDropTarget*>(m_dropTarget)->Detach();
        m_dropTarget->Release();
        m_dropTarget = nullptr;
    }
    {
        std::lock_guard<std::mutex> fl(m_cpuFrameMutex);
        m_pendingCpuFrame = PendingCpuFrame{};
    }
    {
        std::lock_guard<std::mutex> cl(m_cursorMutex);
        m_pendingCursor = PendingCursorUpdate{};
    }
    {
        std::lock_guard<std::mutex> gpuLock(m_gpuMutex);
        m_deviceGen.fetch_add(1, std::memory_order_release);
        if (m_frameLatencyWaitable) {
            CloseHandle(m_frameLatencyWaitable);
            m_frameLatencyWaitable = nullptr;
        }
        m_cursorSrv.Reset();
        m_cursorTex.Reset();
        m_hudSrv.Reset();
        m_hudTex.Reset();
        m_hudLastKey.clear();
        m_dragOverlaySrv.Reset();
        m_dragOverlayTex.Reset();
        m_dragOverlayW = 0;
        m_dragOverlayH = 0;
        m_dragOverlayDpi = 0;
        m_toastSrv.Reset();
        m_toastTex.Reset();
        m_toastLastKey.clear();
        m_toastTexW = 0;
        m_toastTexH = 0;
        for (int i = 0; i < 2; ++i) {
            m_nv12UvSrv[i].Reset();
            m_nv12YSrv[i].Reset();
            m_nv12Tex[i].Reset();
        }
        m_nv12ReadIdx.store(0, std::memory_order_relaxed);
        m_frameSrv.Reset();
        m_frameTex.Reset();
        m_colorCbOverlay.Reset();
        m_colorCb.Reset();
        m_colorCbDirty = true;
        m_quadCb.Reset();
        m_alphaBlend.Reset();
        m_sampler.Reset();
        m_psNv12.Reset();
        m_ps.Reset();
        m_vs.Reset();
        m_rtv.Reset();
        m_swapChain.Reset();
        m_context.Reset();
        m_device.Reset();
        m_swapChainFlags = 0;
        m_allowTearing = false;
        m_useTearingOnPresent = true;
    }
    m_hdrSwapChain = false;
    m_monitorIsHdr = false;
    m_deviceLost.store(false);
    m_frameIsNv12.store(false);
    m_needSwapChainRebuild = false;
    m_currentMonitor = nullptr;

    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool D3D11Renderer::CreateDeviceAndShaders() {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    D3D_FEATURE_LEVEL flOut{};
    const D3D_FEATURE_LEVEL fls[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        fls, _countof(fls), D3D11_SDK_VERSION,
        &m_device, &flOut, &m_context);

    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            fls, _countof(fls), D3D11_SDK_VERSION,
            &m_device, &flOut, &m_context);
    }
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            fls, _countof(fls), D3D11_SDK_VERSION,
            &m_device, &flOut, &m_context);
    }
    if (FAILED(hr)) {
        Logger::Instance().Error("RND-D3D", L"D3D11CreateDevice failed: " + FormatHr(hr));
        return false;
    }

    // Allow multithreaded access for Media Foundation D3D11VA / VideoProcessor
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(m_device.As(&mt))) {
        mt->SetMultithreadProtected(TRUE);
    }

    ComPtr<ID3DBlob> vsBlob, psBlob, psNv12Blob, errBlob;
    hr = D3DCompile(kQuadShaderSrc, std::strlen(kQuadShaderSrc), nullptr, nullptr, nullptr,
                    "VSMain", "vs_5_0", 0, 0, &vsBlob, &errBlob);
    if (FAILED(hr)) {
        Logger::Instance().Error("RND-VS", L"D3DCompile VS failed: " + FormatHr(hr));
        return false;
    }
    hr = D3DCompile(kQuadShaderSrc, std::strlen(kQuadShaderSrc), nullptr, nullptr, nullptr,
                    "PSMain", "ps_5_0", 0, 0, &psBlob, &errBlob);
    if (FAILED(hr)) {
        Logger::Instance().Error("RND-PS", L"D3DCompile PS failed: " + FormatHr(hr));
        return false;
    }
    hr = D3DCompile(kQuadShaderSrc, std::strlen(kQuadShaderSrc), nullptr, nullptr, nullptr,
                    "PSMainNv12", "ps_5_0", 0, 0, &psNv12Blob, &errBlob);
    if (FAILED(hr)) {
        Logger::Instance().Error("RND-PS-NV12", L"D3DCompile PSMainNv12 failed: " + FormatHr(hr));
        return false;
    }

    if (FAILED(m_device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_vs)) ||
        FAILED(m_device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &m_ps)) ||
        FAILED(m_device->CreatePixelShader(psNv12Blob->GetBufferPointer(), psNv12Blob->GetBufferSize(), nullptr, &m_psNv12))) {
        return false;
    }

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(m_device->CreateSamplerState(&sd, &m_sampler))) return false;

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(m_device->CreateBlendState(&bd, &m_alphaBlend))) return false;

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(QuadCB);
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_device->CreateBuffer(&cbd, nullptr, &m_quadCb))) return false;

    D3D11_BUFFER_DESC ccbd{};
    ccbd.ByteWidth = sizeof(ColorShaderConstants);
    ccbd.Usage = D3D11_USAGE_DYNAMIC;
    ccbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ccbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_device->CreateBuffer(&ccbd, nullptr, &m_colorCb))) return false;
    if (FAILED(m_device->CreateBuffer(&ccbd, nullptr, &m_colorCbOverlay))) return false;
    m_colorCbDirty = true;

    CreateDefaultCursorTexture();
    return true;
}

void D3D11Renderer::CreateDefaultCursorTexture() {
    if (!m_device) return;
    const uint32_t w = 16;
    const uint32_t h = 24;
    std::vector<uint8_t> bgra(w * h * 4, 0);
    for (uint32_t y = 0; y < 18; ++y) {
        uint32_t rowWidth = std::min<uint32_t>(y + 1, 12);
        for (uint32_t x = 0; x <= rowWidth; ++x) {
            bool border = (x == 0 || x == rowWidth || y == 17);
            size_t idx = (static_cast<size_t>(y) * w + x) * 4;
            bgra[idx + 0] = border ? 0 : 255;
            bgra[idx + 1] = border ? 0 : 255;
            bgra[idx + 2] = border ? 0 : 255;
            bgra[idx + 3] = 255;
        }
    }
    m_cursorW = w;
    m_cursorH = h;
    m_cursorHotX = 0;
    m_cursorHotY = 0;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = bgra.data();
    init.SysMemPitch = w * 4;
    if (SUCCEEDED(m_device->CreateTexture2D(&td, &init, &m_cursorTex))) {
        m_device->CreateShaderResourceView(m_cursorTex.Get(), nullptr, &m_cursorSrv);
    }
}

bool D3D11Renderer::CreateSwapChain(uint32_t w, uint32_t h) {
    if (!m_device || !m_hwnd) return false;
    if (m_frameLatencyWaitable) {
        CloseHandle(m_frameLatencyWaitable);
        m_frameLatencyWaitable = nullptr;
    }
    m_rtv.Reset();
    m_swapChain.Reset();
    m_swapChainFlags = 0;
    m_allowTearing = false;
    m_useTearingOnPresent = true;
    if (m_context) {
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
        m_context->Flush();
    }

    ComPtr<IDXGIDevice> dxgiDev;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(m_device.As(&dxgiDev)) ||
        FAILED(dxgiDev->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
        return false;
    }

    bool tearingSupported = false;
    ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(factory.As(&factory5)) && factory5) {
        BOOL allow = FALSE;
        if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow)))) {
            tearingSupported = (allow == TRUE);
        }
    }

    const UINT tearingBit = tearingSupported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    const UINT waitableBit = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    UINT flagCandidates[4]{};
    size_t candCount = 0;
    auto addCandidate = [&](UINT f) {
        for (size_t i = 0; i < candCount; ++i) {
            if (flagCandidates[i] == f) return;
        }
        flagCandidates[candCount++] = f;
    };
    addCandidate(tearingBit | waitableBit);
    addCandidate(tearingBit);
    addCandidate(waitableBit);
    addCandidate(0);

    const bool wantHdr = m_monitorIsHdr && m_colorConfig.hdrOutputEnabled;
    m_hdrSwapChain = false;

    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = std::max<uint32_t>(w, 1);
    scd.Height = std::max<uint32_t>(h, 1);
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.Scaling = DXGI_SCALING_STRETCH;

    if (wantHdr) {
        scd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        for (size_t i = 0; i < candCount; ++i) {
            scd.Flags = flagCandidates[i];
            ComPtr<IDXGISwapChain1> candidateSc;
            HRESULT hrHdr = factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd, &scd, nullptr, nullptr, &candidateSc);
            if (SUCCEEDED(hrHdr) && candidateSc) {
                ComPtr<IDXGISwapChain3> sc3;
                UINT support = 0;
                if (SUCCEEDED(candidateSc.As(&sc3)) &&
                    SUCCEEDED(sc3->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709, &support)) &&
                    (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) &&
                    SUCCEEDED(sc3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709))) {
                    m_swapChain = candidateSc;
                    m_swapChainFlags = scd.Flags;
                    m_hdrSwapChain = true;
                    break;
                }
            }
        }
    }

    if (!m_swapChain) {
        scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        HRESULT lastHr = E_FAIL;
        for (size_t i = 0; i < candCount; ++i) {
            scd.Flags = flagCandidates[i];
            ComPtr<IDXGISwapChain1> candidateSc;
            lastHr = factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd, &scd, nullptr, nullptr, &candidateSc);
            if (SUCCEEDED(lastHr) && candidateSc) {
                m_swapChain = candidateSc;
                m_swapChainFlags = scd.Flags;
                break;
            }
        }
        if (!m_swapChain) {
            Logger::Instance().Error("RND-SC", L"CreateSwapChainForHwnd failed: " + FormatHr(lastHr));
            return false;
        }
        ComPtr<IDXGISwapChain3> sc3;
        if (SUCCEEDED(m_swapChain.As(&sc3))) {
            sc3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        }
    }

    m_allowTearing = ((m_swapChainFlags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0);
    if ((m_swapChainFlags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) != 0) {
        ComPtr<IDXGISwapChain2> sc2;
        if (SUCCEEDED(m_swapChain.As(&sc2)) && sc2) {
            sc2->SetMaximumFrameLatency(1);
            m_frameLatencyWaitable = sc2->GetFrameLatencyWaitableObject();
        }
    } else {
        ComPtr<IDXGIDevice1> dxgiDev1;
        if (SUCCEEDED(dxgiDev.As(&dxgiDev1)) && dxgiDev1) {
            dxgiDev1->SetMaximumFrameLatency(1);
        }
    }

    factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER);

    ComPtr<ID3D11Texture2D> backBuf;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf))) ||
        FAILED(m_device->CreateRenderTargetView(backBuf.Get(), nullptr, &m_rtv))) {
        return false;
    }

    m_colorCbDirty = true;
    Logger::Instance().Info("RND-CLR",
        L"Monitor #" + std::to_wstring(m_monitorIndex + 1) +
        (m_hdrSwapChain
            ? (L": scRGB 16-bit HDR active (whiteScale=" + std::to_wstring(m_osSdrWhiteScale) + L")")
            : L": SDR 8-bit B8G8R8A8 active") +
        L" | tearing=" + (m_allowTearing ? L"1" : L"0") +
        L" | waitable=" + (m_frameLatencyWaitable ? L"1" : L"0"));
    return true;
}

void D3D11Renderer::RebuildSwapChainIfNeeded() {
    if (!m_hwnd || !m_device) return;
    HMONITOR curMon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
    if (!m_needSwapChainRebuild && curMon == m_currentMonitor) {
        return;
    }

    m_needSwapChainRebuild = false;
    m_currentMonitor = curMon;

    MonitorHdrInfo hdrInfo{};
    QueryMonitorHdrInfo(curMon, hdrInfo);
    bool wantHdr = hdrInfo.isHdr && m_colorConfig.hdrOutputEnabled;
    bool monitorChangedHdr = (hdrInfo.isHdr != m_monitorIsHdr) || (wantHdr != m_hdrSwapChain);
    m_monitorIsHdr = hdrInfo.isHdr;
    m_osSdrWhiteScale = hdrInfo.sdrWhiteScale;
    m_colorCbDirty = true;

    if (monitorChangedHdr) {
        CreateSwapChain(m_winWidth, m_winHeight);
        UpdateTitle();
    }
    m_needRepaint.store(true);
}

void D3D11Renderer::ResizeSwapChain(uint32_t w, uint32_t h) {
    if (!m_swapChain || !m_context || !m_device || w == 0 || h == 0) return;
    m_winWidth = w;
    m_winHeight = h;
    m_rtv.Reset();
    m_context->OMSetRenderTargets(0, nullptr, nullptr);
    HRESULT hr = m_swapChain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, m_swapChainFlags);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        m_deviceLost.store(true);
        return;
    }
    if (SUCCEEDED(hr)) {
        ComPtr<ID3D11Texture2D> backBuf;
        if (SUCCEEDED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf)))) {
            m_device->CreateRenderTargetView(backBuf.Get(), nullptr, &m_rtv);
        }
    }
    m_needRepaint.store(true);
}

bool D3D11Renderer::EnsureFrameTexture(uint32_t width, uint32_t height, bool is10Bit) {
    if (!m_device) return false;
    uint32_t targetW = std::max<uint32_t>(width, 2) & ~1u;
    uint32_t targetH = std::max<uint32_t>(height, 2) & ~1u;
    if (m_frameTex && m_srcWidth == std::max<uint32_t>(width, 1) && m_srcHeight == std::max<uint32_t>(height, 1) &&
        m_nv12Is10Bit == is10Bit && m_nv12Tex[0] != nullptr) {
        return true;
    }
    m_srcWidth = std::max<uint32_t>(width, 1);
    m_srcHeight = std::max<uint32_t>(height, 1);
    UpdateTitle();
    m_frameSrv.Reset();
    m_frameTex.Reset();
    for (int i = 0; i < 2; ++i) {
        m_nv12UvSrv[i].Reset();
        m_nv12YSrv[i].Reset();
        m_nv12Tex[i].Reset();
    }
    m_nv12ReadIdx.store(0, std::memory_order_relaxed);
    m_frameIsNv12.store(false);
    m_nv12Is10Bit = false;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = m_srcWidth;
    td.Height = m_srcHeight;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;

    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_frameTex)) ||
        FAILED(m_device->CreateShaderResourceView(m_frameTex.Get(), nullptr, &m_frameSrv))) {
        return false;
    }

    auto createYuvRing = [&](bool use10Bit) -> bool {
        D3D11_TEXTURE2D_DESC nvd{};
        nvd.Width = targetW;
        nvd.Height = targetH;
        nvd.MipLevels = 1;
        nvd.ArraySize = 1;
        nvd.Format = use10Bit ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
        nvd.SampleDesc.Count = 1;
        nvd.Usage = D3D11_USAGE_DEFAULT;
        nvd.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SHADER_RESOURCE_VIEW_DESC yDesc{};
        yDesc.Format = use10Bit ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
        yDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        yDesc.Texture2D.MipLevels = 1;

        D3D11_SHADER_RESOURCE_VIEW_DESC uvDesc{};
        uvDesc.Format = use10Bit ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
        uvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        uvDesc.Texture2D.MipLevels = 1;

        for (int i = 0; i < 2; ++i) {
            m_nv12UvSrv[i].Reset();
            m_nv12YSrv[i].Reset();
            m_nv12Tex[i].Reset();
            if (FAILED(m_device->CreateTexture2D(&nvd, nullptr, &m_nv12Tex[i])) || !m_nv12Tex[i] ||
                FAILED(m_device->CreateShaderResourceView(m_nv12Tex[i].Get(), &yDesc, &m_nv12YSrv[i])) ||
                FAILED(m_device->CreateShaderResourceView(m_nv12Tex[i].Get(), &uvDesc, &m_nv12UvSrv[i]))) {
                for (int j = 0; j <= i; ++j) {
                    m_nv12UvSrv[j].Reset();
                    m_nv12YSrv[j].Reset();
                    m_nv12Tex[j].Reset();
                }
                return false;
            }
        }
        return true;
    };

    if (is10Bit && createYuvRing(true)) {
        m_nv12Is10Bit = true;
    } else {
        createYuvRing(false);
        m_nv12Is10Bit = false;
    }

    return true;
}

void D3D11Renderer::QueueCpuFrame(const uint8_t* bgra,
                                  uint32_t strideBytes,
                                  uint32_t width,
                                  uint32_t height,
                                  uint32_t dirtyX,
                                  uint32_t dirtyY,
                                  uint32_t dirtyW,
                                  uint32_t dirtyH) {
    if (!bgra || width == 0 || height == 0 ||
        static_cast<uint64_t>(strideBytes) < static_cast<uint64_t>(width) * 4) {
        return;
    }
    const size_t rowBytes = static_cast<size_t>(width) * 4;
    const size_t totalBytes = rowBytes * height;
    {
        std::lock_guard<std::mutex> lock(m_cpuFrameMutex);
        const bool dimChanged = (m_pendingCpuFrame.width != width ||
                                 m_pendingCpuFrame.height != height ||
                                 m_pendingCpuFrame.bgra.size() != totalBytes);
        m_pendingCpuFrame.bgra.resize(totalBytes);

        uint32_t targetX = dimChanged ? 0 : dirtyX;
        uint32_t targetY = dimChanged ? 0 : dirtyY;
        uint32_t targetW = dimChanged ? width : dirtyW;
        uint32_t targetH = dimChanged ? height : dirtyH;

        if (m_pendingCpuFrame.dirty && !dimChanged) {
            if (m_pendingCpuFrame.dirtyW == 0 || m_pendingCpuFrame.dirtyH == 0 || dirtyW == 0 || dirtyH == 0) {
                targetX = 0;
                targetY = 0;
                targetW = width;
                targetH = height;
            } else {
                uint32_t ux0 = std::min(m_pendingCpuFrame.dirtyX, dirtyX);
                uint32_t uy0 = std::min(m_pendingCpuFrame.dirtyY, dirtyY);
                uint32_t ux1 = std::min(width, std::max(m_pendingCpuFrame.dirtyX + m_pendingCpuFrame.dirtyW, dirtyX + dirtyW));
                uint32_t uy1 = std::min(height, std::max(m_pendingCpuFrame.dirtyY + m_pendingCpuFrame.dirtyH, dirtyY + dirtyH));
                targetX = ux0;
                targetY = uy0;
                targetW = (ux1 > ux0) ? (ux1 - ux0) : width;
                targetH = (uy1 > uy0) ? (uy1 - uy0) : height;
            }
        }

        uint32_t y0 = 0, y1 = height;
        uint32_t x0 = 0, x1 = width;
        if (!dimChanged && targetW > 0 && targetH > 0 && targetX < width && targetY < height) {
            x0 = targetX;
            x1 = std::min(width, targetX + targetW);
            y0 = targetY;
            y1 = std::min(height, targetY + targetH);
        }
        if (strideBytes == rowBytes && x0 == 0 && x1 == width && y0 == 0 && y1 == height) {
            std::memcpy(m_pendingCpuFrame.bgra.data(), bgra, totalBytes);
        } else {
            const size_t copyBytes = static_cast<size_t>(x1 - x0) * 4;
            const size_t xOffBytes = static_cast<size_t>(x0) * 4;
            for (uint32_t y = y0; y < y1; ++y) {
                std::memcpy(m_pendingCpuFrame.bgra.data() + static_cast<size_t>(y) * rowBytes + xOffBytes,
                            bgra + static_cast<size_t>(y) * strideBytes + xOffBytes,
                            copyBytes);
            }
        }
        m_pendingCpuFrame.dirtyX = targetX;
        m_pendingCpuFrame.dirtyY = targetY;
        m_pendingCpuFrame.dirtyW = targetW;
        m_pendingCpuFrame.dirtyH = targetH;
        m_pendingCpuFrame.width = width;
        m_pendingCpuFrame.height = height;
        m_pendingCpuFrame.stride = static_cast<uint32_t>(rowBytes);
        m_pendingCpuFrame.dirty = true;
    }
    m_frameIsNv12.store(false, std::memory_order_release);
    m_hasPendingWork.store(true, std::memory_order_release);
    SignalWake();
}

void D3D11Renderer::QueueCursorUpdate(bool visible,
                                      int32_t x,
                                      int32_t y,
                                      bool shapeChanged,
                                      uint8_t shapeType,
                                      uint32_t width,
                                      uint32_t height,
                                      uint32_t pitch,
                                      uint32_t hotX,
                                      uint32_t hotY,
                                      const uint8_t* shapeData,
                                      size_t shapeDataSize) {
    {
        std::lock_guard<std::mutex> lock(m_cursorMutex);
        m_pendingCursor.posDirty = true;
        m_pendingCursor.visible = visible;
        m_pendingCursor.x = x;
        m_pendingCursor.y = y;
        if (shapeChanged && shapeData && shapeDataSize > 0 && width > 0 && height > 0) {
            m_pendingCursor.shapeDirty = true;
            m_pendingCursor.shapeType = shapeType;
            m_pendingCursor.width = width;
            m_pendingCursor.height = height;
            m_pendingCursor.pitch = pitch;
            m_pendingCursor.hotX = hotX;
            m_pendingCursor.hotY = hotY;
            m_pendingCursor.shapeData.assign(shapeData, shapeData + shapeDataSize);
        }
    }
    m_hasPendingWork.store(true, std::memory_order_release);
    SignalWake();
}

void D3D11Renderer::MarkGpuFrameUpdated(bool isNv12) {
    {
        std::lock_guard<std::mutex> lock(m_cpuFrameMutex);
        m_pendingCpuFrame.dirty = false;
    }
    m_frameIsNv12.store(isNv12, std::memory_order_release);
    m_hasPendingWork.store(true, std::memory_order_release);
    SignalWake();
}

void D3D11Renderer::SwapNv12BuffersAndMarkUpdated() {
    uint32_t cur = m_nv12ReadIdx.load(std::memory_order_relaxed);
    m_nv12ReadIdx.store(1u - cur, std::memory_order_release);
    MarkGpuFrameUpdated(true);
}

void D3D11Renderer::UploadCpuBgra(const uint8_t* bgra,
                                  uint32_t strideBytes,
                                  uint32_t width,
                                  uint32_t height,
                                  uint32_t dirtyX,
                                  uint32_t dirtyY,
                                  uint32_t dirtyW,
                                  uint32_t dirtyH) {
    if (!m_context || !bgra || width == 0 || height == 0 ||
        static_cast<uint64_t>(strideBytes) < static_cast<uint64_t>(width) * 4) {
        return;
    }
    const bool hadTex = (m_frameTex != nullptr && m_srcWidth == width && m_srcHeight == height);
    if (!EnsureFrameTexture(width, height) || !m_frameTex) return;

    if (hadTex && dirtyW > 0 && dirtyH > 0 &&
        dirtyX < width && dirtyY < height &&
        (dirtyX > 0 || dirtyY > 0 || dirtyW < width || dirtyH < height)) {
        uint32_t x1 = std::min(width, dirtyX + dirtyW);
        uint32_t y1 = std::min(height, dirtyY + dirtyH);
        if (x1 > dirtyX && y1 > dirtyY) {
            D3D11_BOX box{};
            box.left = dirtyX;
            box.top = dirtyY;
            box.front = 0;
            box.right = x1;
            box.bottom = y1;
            box.back = 1;
            const uint8_t* subPtr = bgra + static_cast<size_t>(dirtyY) * strideBytes + static_cast<size_t>(dirtyX) * 4;
            m_context->UpdateSubresource(m_frameTex.Get(), 0, &box, subPtr, strideBytes, 0);
            m_frameIsNv12.store(false, std::memory_order_release);
            return;
        }
    }

    m_context->UpdateSubresource(m_frameTex.Get(), 0, nullptr, bgra, strideBytes, 0);
    m_frameIsNv12.store(false, std::memory_order_release);
}

void D3D11Renderer::UpdateCursor(bool visible,
                                 int32_t x,
                                 int32_t y,
                                 bool shapeChanged,
                                 uint8_t shapeType,
                                 uint32_t width,
                                 uint32_t height,
                                 uint32_t pitch,
                                 uint32_t hotX,
                                 uint32_t hotY,
                                 const uint8_t* shapeData,
                                 size_t shapeDataSize) {
    m_cursorVisible = visible;
    m_cursorX = x;
    m_cursorY = y;
    if (shapeChanged && shapeData && shapeDataSize > 0 && width > 0 && height > 0) {
        m_cursorHotX = hotX;
        m_cursorHotY = hotY;
        UpdateCursorTexture(shapeType, width, height, pitch, shapeData, shapeDataSize);
    }
}

void D3D11Renderer::UpdateCursorTexture(uint8_t shapeType,
                                        uint32_t width,
                                        uint32_t height,
                                        uint32_t pitch,
                                        const uint8_t* data,
                                        size_t dataSize) {
    if (!m_device || !data) return;
    // Convert Monochrome (1), Color (2), or MaskedColor (4) to BGRA32
    uint32_t actualH = 0;
    if (!ValidateCursorShapeBuffer(shapeType, width, height, pitch, dataSize, actualH)) {
        return;
    }

    std::vector<uint8_t> bgra(static_cast<size_t>(width) * actualH * 4, 0);
    std::vector<uint8_t> xorMask(static_cast<size_t>(width) * actualH, 0);

    if (shapeType == 2 || shapeType == 4) {
        for (uint32_t y = 0; y < actualH; ++y) {
            const uint8_t* srcRow = data + static_cast<size_t>(y) * pitch;
            uint8_t* dstRow = bgra.data() + static_cast<size_t>(y) * width * 4;
            for (uint32_t x = 0; x < width; ++x) {
                if (shapeType == 4) {
                    // DXGI MaskedColor: alpha == 0 -> opaque RGB; alpha != 0 -> XOR with screen!
                    if (srcRow[x * 4 + 3] == 0) {
                        dstRow[x * 4 + 0] = srcRow[x * 4 + 0];
                        dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
                        dstRow[x * 4 + 2] = srcRow[x * 4 + 2];
                        dstRow[x * 4 + 3] = 255;
                    } else if (srcRow[x * 4 + 0] != 0 || srcRow[x * 4 + 1] != 0 || srcRow[x * 4 + 2] != 0) {
                        xorMask[static_cast<size_t>(y) * width + x] = 1;
                        dstRow[x * 4 + 0] = 20;
                        dstRow[x * 4 + 1] = 20;
                        dstRow[x * 4 + 2] = 20;
                        dstRow[x * 4 + 3] = 255;
                    } else {
                        dstRow[x * 4 + 3] = 0;
                    }
                } else {
                    dstRow[x * 4 + 0] = srcRow[x * 4 + 0];
                    dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
                    dstRow[x * 4 + 2] = srcRow[x * 4 + 2];
                    dstRow[x * 4 + 3] = srcRow[x * 4 + 3];
                }
            }
        }
    } else if (shapeType == 1) {
        const size_t maskBytes = static_cast<size_t>(actualH) * pitch;
        for (uint32_t y = 0; y < actualH; ++y) {
            const uint8_t* andRow = data + static_cast<size_t>(y) * pitch;
            const uint8_t* xorRow = data + maskBytes + static_cast<size_t>(y) * pitch;
            uint8_t* dstRow = bgra.data() + static_cast<size_t>(y) * width * 4;
            for (uint32_t x = 0; x < width; ++x) {
                uint8_t bit = static_cast<uint8_t>(0x80 >> (x & 7));
                bool andBit = (andRow[x >> 3] & bit) != 0;
                bool xorBit = (xorRow[x >> 3] & bit) != 0;
                if (!andBit && !xorBit) { // Black
                    dstRow[x * 4 + 0] = 0;
                    dstRow[x * 4 + 1] = 0;
                    dstRow[x * 4 + 2] = 0;
                    dstRow[x * 4 + 3] = 255;
                } else if (!andBit && xorBit) { // White
                    dstRow[x * 4 + 0] = 255;
                    dstRow[x * 4 + 1] = 255;
                    dstRow[x * 4 + 2] = 255;
                    dstRow[x * 4 + 3] = 255;
                } else if (andBit && !xorBit) { // Transparent
                    dstRow[x * 4 + 3] = 0;
                } else { // Inverted (I-Beam text cursor!) -> crisp dark core + white halo added below
                    xorMask[static_cast<size_t>(y) * width + x] = 1;
                    dstRow[x * 4 + 0] = 20;
                    dstRow[x * 4 + 1] = 20;
                    dstRow[x * 4 + 2] = 20;
                    dstRow[x * 4 + 3] = 255;
                }
            }
        }
    }

    // Add 1px high-contrast white halo around any XOR pixels so text cursors stay visible on both white & dark pages!
    for (uint32_t y = 0; y < actualH; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t idx = static_cast<size_t>(y) * width + x;
            if (bgra[idx * 4 + 3] != 0) continue;
            bool touchesXor = false;
            for (int dy = -1; dy <= 1 && !touchesXor; ++dy) {
                int ny = static_cast<int>(y) + dy;
                if (ny < 0 || ny >= static_cast<int>(actualH)) continue;
                for (int dx = -1; dx <= 1; ++dx) {
                    int nx = static_cast<int>(x) + dx;
                    if (nx >= 0 && nx < static_cast<int>(width) &&
                        xorMask[static_cast<size_t>(ny) * width + nx]) {
                        touchesXor = true;
                        break;
                    }
                }
            }
            if (touchesXor) {
                bgra[idx * 4 + 0] = 255;
                bgra[idx * 4 + 1] = 255;
                bgra[idx * 4 + 2] = 255;
                bgra[idx * 4 + 3] = 215;
            }
        }
    }

    m_cursorW = width;
    m_cursorH = actualH;
    m_cursorSrv.Reset();
    m_cursorTex.Reset();

    D3D11_TEXTURE2D_DESC td{};
    td.Width = width;
    td.Height = actualH;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = bgra.data();
    init.SysMemPitch = width * 4;

    if (SUCCEEDED(m_device->CreateTexture2D(&td, &init, &m_cursorTex))) {
        m_device->CreateShaderResourceView(m_cursorTex.Get(), nullptr, &m_cursorSrv);
    }
}

void D3D11Renderer::SetHudStats(double fps, double mbps, double latencyMs, const std::wstring& codecLabel) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(m_hudMutex);
        if (std::abs(m_hudStats.fps - fps) >= 0.05 ||
            std::abs(m_hudStats.mbps - mbps) >= 0.05 ||
            std::abs(m_hudStats.latencyMs - latencyMs) >= 0.05 ||
            m_hudStats.codecLabel != codecLabel) {
            m_hudStats.fps = fps;
            m_hudStats.mbps = mbps;
            m_hudStats.latencyMs = latencyMs;
            m_hudStats.codecLabel = codecLabel;
            changed = true;
        }
    }
    if (changed && m_hudVisible.load(std::memory_order_relaxed)) {
        m_needRepaint.store(true, std::memory_order_release);
        SignalWake();
    }
}

void D3D11Renderer::SetHudVisible(bool visible) {
    bool prev = m_hudVisible.exchange(visible, std::memory_order_relaxed);
    if (prev != visible) {
        m_needRepaint.store(true, std::memory_order_release);
        SignalWake();
    }
}

void D3D11Renderer::SetHudAutoHide(bool autoHide) {
    bool prev = m_hudAutoHide.exchange(autoHide, std::memory_order_relaxed);
    if (prev != autoHide) {
        if (!autoHide) {
            m_hudTopHover = false;
        }
        m_needRepaint.store(true, std::memory_order_release);
        SignalWake();
    }
}

void D3D11Renderer::SetHudAudioVolumePct(uint32_t pct) {
    uint32_t clamped = std::clamp<uint32_t>(pct, 0u, 100u);
    uint32_t prev = m_hudAudioVolumePct.exchange(clamped, std::memory_order_relaxed);
    if (prev != clamped) {
        m_needRepaint.store(true, std::memory_order_release);
        SignalWake();
    }
}

void D3D11Renderer::SetHudNetworkQuality(uint8_t quality) {
    uint8_t prev = m_hudNetQuality.exchange(quality, std::memory_order_relaxed);
    if (prev != quality) {
        m_needRepaint.store(true, std::memory_order_release);
        SignalWake();
    }
}

void D3D11Renderer::SetHudProfileLabel(const std::wstring& profileLabel) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(m_hudMutex);
        if (m_hudProfileLabel != profileLabel) {
            m_hudProfileLabel = profileLabel;
            changed = true;
        }
    }
    if (changed) {
        m_needRepaint.store(true, std::memory_order_release);
        SignalWake();
    }
}

void D3D11Renderer::SetHudEncrypted(bool encrypted) {
    bool prev = m_hudEncrypted.exchange(encrypted, std::memory_order_relaxed);
    if (prev != encrypted) {
        m_needRepaint.store(true, std::memory_order_release);
        SignalWake();
    }
}

void D3D11Renderer::SetHotkeys(const ReceiverHotkeys& hk) {
    std::lock_guard<std::mutex> lock(m_hotkeysMutex);
    m_hotkeys = hk;
}

void D3D11Renderer::SetTransferToast(bool active, const std::wstring& fileName, int pct, double speedMBps) {
    {
        std::lock_guard<std::mutex> lock(m_toastMutex);
        m_toast.active = active;
        m_toast.fileName = fileName;
        m_toast.pct = std::clamp(pct, 0, 100);
        m_toast.speedMBps = std::max(0.0, speedMBps);
        m_toast.completedTick = (active && m_toast.pct >= 100) ? GetTickCount64() : 0;
    }
    m_needRepaint.store(true, std::memory_order_release);
    SignalWake();
}

void D3D11Renderer::NotifyOleDragState(bool active) {
    bool prev = m_dragHoverActive.exchange(active, std::memory_order_relaxed);
    if (prev != active) {
        m_needRepaint.store(true, std::memory_order_release);
        SignalWake();
    }
}

void D3D11Renderer::NotifyOleDropFiles(const std::vector<std::wstring>& files) {
    m_dragHoverActive.store(false, std::memory_order_relaxed);
    m_needRepaint.store(true, std::memory_order_release);
    SignalWake();
    if (!files.empty() && m_fileDropCb) {
        m_fileDropCb(files);
    }
}

uint32_t D3D11Renderer::HudVolumeFromX(int mx) const {
    const RECT& rc = m_hudBtnRects[kHudVolBarIdx];
    const int w = rc.right - rc.left;
    if (w <= 8) {
        return m_hudAudioVolumePct.load(std::memory_order_relaxed);
    }
    UINT dpi = m_hwnd ? GetDpiForWindow(m_hwnd) : 96;
    if (dpi < 72) dpi = 96;
    const int pad = MulDiv(6, static_cast<int>(dpi), 96);
    const int left = rc.left + pad;
    const int right = std::max<int>(left + 1, static_cast<int>(rc.right) - pad);
    const int clampedX = std::clamp(mx, left, right);
    return static_cast<uint32_t>(MulDiv(clampedX - left, 100, right - left));
}

void D3D11Renderer::UpdateHudTextureIfNeeded() {
    if (!m_device || !m_context || !m_hudVisible.load(std::memory_order_relaxed) || m_winWidth < 240 || m_winHeight < 120) {
        return;
    }

    HudStats stats{};
    std::wstring profileLabel;
    {
        std::lock_guard<std::mutex> lock(m_hudMutex);
        stats = m_hudStats;
        profileLabel = m_hudProfileLabel;
    }
    if (profileLabel.empty()) {
        profileLabel = L"Custom";
    }

    UINT dpi = m_hwnd ? GetDpiForWindow(m_hwnd) : 96;
    if (dpi < 72) dpi = 96;
    auto sc = [&](int px) -> int { return std::max(1, MulDiv(px, static_cast<int>(dpi), 96)); };

    const bool en = lang::IsEnglish();
    const bool autoHide = m_hudAutoHide.load(std::memory_order_relaxed);
    const bool expanded = !autoHide || m_hudHovered || m_hudTopHover || m_hudDraggingVol;
    const bool showActions = (m_hudHovered || m_hudDraggingVol || (autoHide && m_hudTopHover)) && !m_kvmCaptured;
    const bool smoothOn = m_smoothVSync.load(std::memory_order_relaxed);
    const bool audioMuted = m_hudAudioMuted.load(std::memory_order_relaxed);
    const uint32_t volPct = m_hudAudioVolumePct.load(std::memory_order_relaxed);
    const uint8_t netQual = m_hudNetQuality.load(std::memory_order_relaxed);

    COLORREF dotCol = RGB(34, 197, 94);
    if (netQual == 2) {
        dotCol = RGB(239, 68, 68);
    } else if (netQual == 1 || stats.fps < 1.0) {
        dotCol = RGB(245, 158, 11);
    }

    if (!expanded) {
        std::wostringstream keySs;
        keySs << L"COLLAPSED#" << static_cast<unsigned>(netQual) << L"#"
              << (stats.fps >= 1.0 ? 1 : 0) << L"#" << dpi;
        const std::wstring key = keySs.str();
        const int grabW = sc(124);
        const int grabH = sc(10);
        const int left = (static_cast<int>(m_winWidth) - grabW) / 2;
        const int top = sc(4);
        m_hudRect = RECT{ left, top, left + grabW, top + grabH };
        for (int i = 0; i < kHudBtnCount; ++i) m_hudBtnRects[i] = RECT{};

        if (key == m_hudLastKey && m_hudSrv && m_hudTexW == static_cast<uint32_t>(grabW) &&
            m_hudTexH == static_cast<uint32_t>(grabH)) {
            return;
        }

        HDC screenDc = GetDC(nullptr);
        HDC memDc = CreateCompatibleDC(screenDc);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = grabW;
        bmi.bmiHeader.biHeight = -grabH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib || !bits) {
            DeleteDC(memDc);
            if (screenDc) ReleaseDC(nullptr, screenDc);
            return;
        }
        std::memset(bits, 0, static_cast<size_t>(grabW) * grabH * 4);
        HGDIOBJ oldBmp = SelectObject(memDc, dib);

        HBRUSH bgBr = CreateSolidBrush(RGB(20, 22, 28));
        HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(78, 84, 102));
        HGDIOBJ ob = SelectObject(memDc, bgBr);
        HGDIOBJ op = SelectObject(memDc, borderPen);
        RoundRect(memDc, 0, 0, grabW, grabH, grabH, grabH);
        SelectObject(memDc, op);
        SelectObject(memDc, ob);
        DeleteObject(borderPen);
        DeleteObject(bgBr);

        const int dotR = std::max(2, sc(3));
        const int cx = grabW / 2;
        const int cy = grabH / 2;
        HBRUSH dotBr = CreateSolidBrush(dotCol);
        HPEN dotPen = CreatePen(PS_SOLID, 1, dotCol);
        ob = SelectObject(memDc, dotBr);
        op = SelectObject(memDc, dotPen);
        Ellipse(memDc, cx - dotR, cy - dotR, cx + dotR, cy + dotR);
        SelectObject(memDc, op);
        SelectObject(memDc, ob);
        DeleteObject(dotPen);
        DeleteObject(dotBr);

        GdiFlush();
        auto* px = static_cast<uint32_t*>(bits);
        const size_t totalPx = static_cast<size_t>(grabW) * grabH;
        for (size_t i = 0; i < totalPx; ++i) {
            uint32_t c = px[i] & 0x00FFFFFFu;
            if (c != 0) {
                uint32_t r = (c >> 16) & 0xFFu;
                uint32_t g = (c >> 8) & 0xFFu;
                uint32_t b = c & 0xFFu;
                uint32_t alpha = (r <= 24 && g <= 26 && b <= 32) ? 0xB4u : 0xF0u;
                px[i] = (alpha << 24) | c;
            }
        }

        if (!m_hudTex || m_hudTexW != static_cast<uint32_t>(grabW) || m_hudTexH != static_cast<uint32_t>(grabH)) {
            m_hudSrv.Reset();
            m_hudTex.Reset();
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(grabW);
            td.Height = static_cast<UINT>(grabH);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{};
            init.pSysMem = bits;
            init.SysMemPitch = static_cast<UINT>(grabW * 4);
            if (SUCCEEDED(m_device->CreateTexture2D(&td, &init, &m_hudTex))) {
                m_device->CreateShaderResourceView(m_hudTex.Get(), nullptr, &m_hudSrv);
                m_hudTexW = static_cast<uint32_t>(grabW);
                m_hudTexH = static_cast<uint32_t>(grabH);
            }
        } else {
            m_context->UpdateSubresource(m_hudTex.Get(), 0, nullptr, bits, static_cast<UINT>(grabW * 4), 0);
        }
        m_hudLastKey = key;

        SelectObject(memDc, oldBmp);
        DeleteObject(dib);
        DeleteDC(memDc);
        if (screenDc) ReleaseDC(nullptr, screenDc);
        return;
    }

    const bool hudEncrypted = m_hudEncrypted.load(std::memory_order_relaxed);
    std::wostringstream ss;
    ss << std::fixed << std::setprecision(1) << stats.fps << L" FPS  |  "
       << std::setprecision(1) << stats.latencyMs << L" ms  |  "
       << std::setprecision(1) << stats.mbps << L" Mbit/s";
    if (!stats.codecLabel.empty()) {
        ss << L"  |  " << stats.codecLabel;
    }
    if (hudEncrypted) {
        ss << L"  |  AES";
    }
    ss << L"  |  KVM: " << (!m_kvmEnabled ? (en ? L"OFF" : L"AUS") : (m_kvmCaptured ? (en ? L"ACTIVE" : L"AKTIV") : (en ? L"READY" : L"BEREIT")));

    const std::wstring text = ss.str();

    std::wostringstream keySs;
    keySs << text << L"#" << (showActions ? 1 : 0) << L"#" << m_hudHoverBtn
          << L"#" << (m_fullscreen ? 1 : 0) << L"#" << (m_kvmEnabled ? 1 : 0)
          << L"#" << (smoothOn ? 1 : 0) << L"#" << (audioMuted ? 1 : 0)
          << L"#" << volPct << L"#" << static_cast<unsigned>(netQual)
          << L"#" << (autoHide ? 1 : 0) << L"#" << profileLabel
          << L"#" << (hudEncrypted ? 1 : 0)
          << L"#" << (m_hudDraggingVol ? 1 : 0) << L"#" << (en ? 1 : 0) << L"#" << dpi;
    const std::wstring key = keySs.str();

    if (key == m_hudLastKey && m_hudSrv && m_hudTexW > 0 && m_hudTexH > 0) {
        int left = (static_cast<int>(m_winWidth) - static_cast<int>(m_hudTexW)) / 2;
        int top = sc(10);
        m_hudRect = RECT{ left, top, left + static_cast<int>(m_hudTexW), top + static_cast<int>(m_hudTexH) };
        return;
    }

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    HFONT font = CreateFontW(-sc(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(memDc, font);

    SIZE txtSz{};
    GetTextExtentPoint32W(memDc, text.c_str(), static_cast<int>(text.size()), &txtSz);

    const int padX = sc(14);
    const int dotArea = sc(16);
    const int pillH = sc(34);
    const int btnGap = sc(4);
    const int btnW[kHudBtnCount] = {
        sc(54), // 0: Profile
        sc(48), // 1: Codec
        sc(38), // 2: FPS
        sc(56), // 3: Smooth
        sc(50), // 4: Audio / Mute
        sc(64), // 5: Volume slider bar
        sc(40), // 6: KVM
        sc(64), // 7: Fullscreen / Window
        sc(42), // 8: Auto / Pin
        sc(50)  // 9: Hide
    };
    const wchar_t* btnLbl[kHudBtnCount] = {
        profileLabel.c_str(),
        L"Codec",
        L"FPS",
        L"Smooth",
        audioMuted ? (en ? L"Mute" : L"Stumm") : (en ? L"Audio" : L"Ton"),
        L"",
        L"KVM",
        m_fullscreen ? (en ? L"Window" : L"Fenster") : (en ? L"Full" : L"Vollbild"),
        autoHide ? L"Auto" : L"Pin",
        en ? L"Hide" : L"Ausbl."
    };

    int totalBtnsW = 0;
    for (int i = 0; i < kHudBtnCount; ++i) {
        totalBtnsW += btnW[i];
        if (i + 1 < kHudBtnCount) totalBtnsW += btnGap;
    }
    int actionsW = showActions ? (sc(10) + totalBtnsW) : 0;

    int pillW = std::min<int>(static_cast<int>(m_winWidth) - sc(20),
                              padX + dotArea + txtSz.cx + actionsW + padX);
    if (pillW < sc(160)) pillW = sc(160);
    if (showActions && pillW < padX + dotArea + sc(60) + actionsW + padX) {
        actionsW = std::max(0, pillW - padX * 2 - dotArea - sc(40));
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pillW;
    bmi.bmiHeader.biHeight = -pillH; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        SelectObject(memDc, oldFont);
        DeleteObject(font);
        DeleteDC(memDc);
        if (screenDc) ReleaseDC(nullptr, screenDc);
        return;
    }

    std::memset(bits, 0, static_cast<size_t>(pillW) * pillH * 4);
    HGDIOBJ oldBmp = SelectObject(memDc, dib);

    // Draw rounded glass pill background (non-zero RGB so alpha pass distinguishes inside vs outside)
    HBRUSH bgBr = CreateSolidBrush(RGB(18, 21, 29));
    HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(78, 86, 108));
    HGDIOBJ ob = SelectObject(memDc, bgBr);
    HGDIOBJ op = SelectObject(memDc, borderPen);
    RoundRect(memDc, 0, 0, pillW, pillH, pillH, pillH);
    SelectObject(memDc, op);
    SelectObject(memDc, ob);
    DeleteObject(borderPen);
    DeleteObject(bgBr);

    // Quality / health status dot
    int dotR = std::max(3, sc(4));
    int dotCx = padX + dotR;
    int dotCy = pillH / 2;
    HBRUSH dotBr = CreateSolidBrush(dotCol);
    HPEN dotPen = CreatePen(PS_SOLID, 1, dotCol);
    ob = SelectObject(memDc, dotBr);
    op = SelectObject(memDc, dotPen);
    Ellipse(memDc, dotCx - dotR, dotCy - dotR, dotCx + dotR, dotCy + dotR);
    SelectObject(memDc, op);
    SelectObject(memDc, ob);
    DeleteObject(dotPen);
    DeleteObject(dotBr);

    // Stats text
    SetBkMode(memDc, TRANSPARENT);
    SetTextColor(memDc, RGB(240, 242, 248));
    RECT txtRc{ padX + dotArea, 0, std::max(padX + dotArea + sc(20), pillW - padX - actionsW), pillH };
    DrawTextW(memDc, text.c_str(), -1, &txtRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    int left = (static_cast<int>(m_winWidth) - pillW) / 2;
    int top = sc(10);
    m_hudRect = RECT{ left, top, left + pillW, top + pillH };
    for (int i = 0; i < kHudBtnCount; ++i) m_hudBtnRects[i] = RECT{};

    if (showActions && actionsW >= totalBtnsW) {
        int bx = pillW - padX - totalBtnsW;
        int bh = pillH - sc(8);
        int by = sc(4);
        for (int i = 0; i < kHudBtnCount; ++i) {
            RECT brc{ bx, by, bx + btnW[i], by + bh };
            if (i == kHudVolBarIdx) {
                HBRUSH vBr = CreateSolidBrush((m_hudHoverBtn == i || m_hudDraggingVol) ? RGB(50, 56, 72) : RGB(36, 40, 52));
                HPEN vPen = CreatePen(PS_SOLID, 1, RGB(84, 90, 110));
                ob = SelectObject(memDc, vBr);
                op = SelectObject(memDc, vPen);
                RoundRect(memDc, brc.left, brc.top, brc.right, brc.bottom, sc(6), sc(6));
                SelectObject(memDc, op);
                SelectObject(memDc, ob);
                DeleteObject(vPen);
                DeleteObject(vBr);

                const int pad = sc(6);
                const int barL = brc.left + pad;
                const int barR = std::max<int>(barL + 2, static_cast<int>(brc.right) - pad);
                const int barY = (brc.top + brc.bottom) / 2;
                const int trackH = std::max(2, sc(3));
                const int knobX = barL + MulDiv(barR - barL, static_cast<int>(volPct), 100);

                HBRUSH trkBr = CreateSolidBrush(RGB(68, 74, 94));
                RECT trkRc{ barL, barY - trackH / 2, barR, barY + (trackH + 1) / 2 };
                FillRect(memDc, &trkRc, trkBr);
                DeleteObject(trkBr);

                COLORREF fillCol = audioMuted ? RGB(180, 110, 30) : RGB(76, 194, 255);
                HBRUSH fillBr = CreateSolidBrush(fillCol);
                RECT fillRc{ barL, barY - trackH / 2, std::max(barL + 1, knobX), barY + (trackH + 1) / 2 };
                FillRect(memDc, &fillRc, fillBr);
                DeleteObject(fillBr);

                const int kr = std::max(3, sc(4));
                HBRUSH kBr = CreateSolidBrush(RGB(246, 249, 255));
                HPEN kPen = CreatePen(PS_SOLID, 1, fillCol);
                ob = SelectObject(memDc, kBr);
                op = SelectObject(memDc, kPen);
                Ellipse(memDc, knobX - kr, barY - kr, knobX + kr, barY + kr);
                SelectObject(memDc, op);
                SelectObject(memDc, ob);
                DeleteObject(kPen);
                DeleteObject(kBr);
            } else {
                COLORREF bFill = RGB(44, 48, 60);
                if (m_hudHoverBtn == i) {
                    bFill = RGB(59, 130, 246);
                } else if (i == 0 && profileLabel != L"Custom") {
                    bFill = RGB(42, 68, 108);
                } else if (i == 3 && smoothOn) {
                    bFill = RGB(37, 99, 235);
                } else if (i == 4 && audioMuted) {
                    bFill = RGB(180, 83, 9);
                } else if (i == 6 && m_kvmEnabled) {
                    bFill = RGB(37, 99, 235);
                } else if (i == 8 && autoHide) {
                    bFill = RGB(37, 99, 235);
                }
                HBRUSH bBr = CreateSolidBrush(bFill);
                HPEN bPen = CreatePen(PS_SOLID, 1, RGB(84, 90, 110));
                ob = SelectObject(memDc, bBr);
                op = SelectObject(memDc, bPen);
                RoundRect(memDc, brc.left, brc.top, brc.right, brc.bottom, sc(6), sc(6));
                SelectObject(memDc, op);
                SelectObject(memDc, ob);
                DeleteObject(bPen);
                DeleteObject(bBr);

                SetTextColor(memDc, RGB(248, 250, 252));
                DrawTextW(memDc, btnLbl[i], -1, &brc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }

            m_hudBtnRects[i] = RECT{ left + brc.left, top + brc.top, left + brc.right, top + brc.bottom };
            bx += btnW[i] + btnGap;
        }
    }

    GdiFlush();
    auto* px = static_cast<uint32_t*>(bits);
    const size_t totalPx = static_cast<size_t>(pillW) * pillH;
    for (size_t i = 0; i < totalPx; ++i) {
        uint32_t c = px[i] & 0x00FFFFFFu;
        if (c != 0) {
            uint32_t r = (c >> 16) & 0xFFu;
            uint32_t g = (c >> 8) & 0xFFu;
            uint32_t b = c & 0xFFu;
            uint32_t alpha = (r <= 24 && g <= 26 && b <= 32) ? 0xD8u : 0xF8u;
            px[i] = (alpha << 24) | c;
        }
    }

    if (!m_hudTex || m_hudTexW != static_cast<uint32_t>(pillW) || m_hudTexH != static_cast<uint32_t>(pillH)) {
        m_hudSrv.Reset();
        m_hudTex.Reset();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(pillW);
        td.Height = static_cast<UINT>(pillH);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{};
        init.pSysMem = bits;
        init.SysMemPitch = static_cast<UINT>(pillW * 4);
        if (SUCCEEDED(m_device->CreateTexture2D(&td, &init, &m_hudTex))) {
            m_device->CreateShaderResourceView(m_hudTex.Get(), nullptr, &m_hudSrv);
            m_hudTexW = static_cast<uint32_t>(pillW);
            m_hudTexH = static_cast<uint32_t>(pillH);
        }
    } else {
        m_context->UpdateSubresource(m_hudTex.Get(), 0, nullptr, bits, static_cast<UINT>(pillW * 4), 0);
    }

    m_hudLastKey = key;

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    SelectObject(memDc, oldFont);
    DeleteObject(font);
    DeleteDC(memDc);
    if (screenDc) ReleaseDC(nullptr, screenDc);
}

void D3D11Renderer::UpdateDragOverlayTextureIfNeeded() {
    if (!m_device || !m_context) return;
    UINT dpi = m_hwnd ? GetDpiForWindow(m_hwnd) : 96;
    if (dpi < 72) dpi = 96;
    if (m_dragOverlaySrv && m_dragOverlayDpi == dpi) {
        return;
    }

    auto sc = [&](int px) -> int { return std::max(1, MulDiv(px, static_cast<int>(dpi), 96)); };
    const int boxW = sc(440);
    const int boxH = sc(160);
    const bool en = lang::IsEnglish();

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = boxW;
    bmi.bmiHeader.biHeight = -boxH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        DeleteDC(memDc);
        if (screenDc) ReleaseDC(nullptr, screenDc);
        return;
    }
    std::memset(bits, 0, static_cast<size_t>(boxW) * boxH * 4);
    HGDIOBJ oldBmp = SelectObject(memDc, dib);

    HBRUSH bgBr = CreateSolidBrush(RGB(18, 22, 32));
    HPEN bgPen = CreatePen(PS_SOLID, 1, RGB(46, 86, 130));
    HGDIOBJ ob = SelectObject(memDc, bgBr);
    HGDIOBJ op = SelectObject(memDc, bgPen);
    RoundRect(memDc, 0, 0, boxW, boxH, sc(18), sc(18));
    SelectObject(memDc, op);
    SelectObject(memDc, ob);
    DeleteObject(bgPen);
    DeleteObject(bgBr);

    SetBkMode(memDc, TRANSPARENT);
    HPEN dashPen = CreatePen(PS_DASH, std::max(1, sc(2)), RGB(76, 194, 255));
    HGDIOBJ nullBr = GetStockObject(NULL_BRUSH);
    ob = SelectObject(memDc, nullBr);
    op = SelectObject(memDc, dashPen);
    const int ins = sc(10);
    RoundRect(memDc, ins, ins, boxW - ins, boxH - ins, sc(14), sc(14));
    SelectObject(memDc, op);
    SelectObject(memDc, ob);
    DeleteObject(dashPen);

    HFONT fTitle = CreateFontW(-sc(20), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT fSub = CreateFontW(-sc(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(memDc, fTitle);
    SetTextColor(memDc, RGB(242, 246, 252));
    RECT rTitle{ sc(24), sc(42), boxW - sc(24), sc(82) };
    DrawTextW(memDc,
              en ? L"Drop files or folders here" : L"Dateien oder Ordner hier ablegen",
              -1, &rTitle, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(memDc, fSub);
    SetTextColor(memDc, RGB(156, 204, 240));
    RECT rSub{ sc(24), sc(84), boxW - sc(24), sc(118) };
    DrawTextW(memDc,
              en ? L"Direct LAN transfer to Surface Laptop" : L"Direkte LAN-Übertragung zum Surface Laptop",
              -1, &rSub, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(memDc, oldFont);
    DeleteObject(fTitle);
    DeleteObject(fSub);

    GdiFlush();
    auto* px = static_cast<uint32_t*>(bits);
    const size_t totalPx = static_cast<size_t>(boxW) * boxH;
    for (size_t i = 0; i < totalPx; ++i) {
        uint32_t c = px[i] & 0x00FFFFFFu;
        if (c != 0) {
            uint32_t r = (c >> 16) & 0xFFu;
            uint32_t g = (c >> 8) & 0xFFu;
            uint32_t b = c & 0xFFu;
            uint32_t alpha = (r <= 22 && g <= 26 && b <= 36) ? 0xD8u : 0xFAu;
            px[i] = (alpha << 24) | c;
        }
    }

    m_dragOverlaySrv.Reset();
    m_dragOverlayTex.Reset();
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(boxW);
    td.Height = static_cast<UINT>(boxH);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = bits;
    init.SysMemPitch = static_cast<UINT>(boxW * 4);
    if (SUCCEEDED(m_device->CreateTexture2D(&td, &init, &m_dragOverlayTex))) {
        m_device->CreateShaderResourceView(m_dragOverlayTex.Get(), nullptr, &m_dragOverlaySrv);
        m_dragOverlayW = static_cast<uint32_t>(boxW);
        m_dragOverlayH = static_cast<uint32_t>(boxH);
        m_dragOverlayDpi = dpi;
    }

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    if (screenDc) ReleaseDC(nullptr, screenDc);
}

void D3D11Renderer::UpdateToastTextureIfNeeded() {
    if (!m_device || !m_context) return;

    ToastState st{};
    {
        std::lock_guard<std::mutex> lock(m_toastMutex);
        if (m_toast.active && m_toast.completedTick != 0 &&
            GetTickCount64() - m_toast.completedTick >= 3500) {
            m_toast.active = false;
        }
        st = m_toast;
    }

    if (!st.active) {
        if (m_toastSrv || m_toastTex) {
            m_toastSrv.Reset();
            m_toastTex.Reset();
            m_toastTexW = 0;
            m_toastTexH = 0;
            m_toastLastKey.clear();
        }
        return;
    }

    UINT dpi = m_hwnd ? GetDpiForWindow(m_hwnd) : 96;
    if (dpi < 72) dpi = 96;
    const bool en = lang::IsEnglish();

    std::wostringstream keySs;
    keySs << st.fileName << L"#" << st.pct << L"#"
          << std::fixed << std::setprecision(1) << st.speedMBps
          << L"#" << (en ? 1 : 0) << L"#" << dpi;
    const std::wstring key = keySs.str();
    if (key == m_toastLastKey && m_toastSrv && m_toastTexW > 0 && m_toastTexH > 0) {
        return;
    }

    auto sc = [&](int px) -> int { return std::max(1, MulDiv(px, static_cast<int>(dpi), 96)); };
    const int cardW = sc(312);
    const int cardH = sc(68);

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = cardW;
    bmi.bmiHeader.biHeight = -cardH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        DeleteDC(memDc);
        if (screenDc) ReleaseDC(nullptr, screenDc);
        return;
    }
    std::memset(bits, 0, static_cast<size_t>(cardW) * cardH * 4);
    HGDIOBJ oldBmp = SelectObject(memDc, dib);

    HBRUSH bgBr = CreateSolidBrush(RGB(20, 22, 30));
    HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(74, 82, 104));
    HGDIOBJ ob = SelectObject(memDc, bgBr);
    HGDIOBJ op = SelectObject(memDc, borderPen);
    RoundRect(memDc, 0, 0, cardW, cardH, sc(12), sc(12));
    SelectObject(memDc, op);
    SelectObject(memDc, ob);
    DeleteObject(borderPen);
    DeleteObject(bgBr);

    const COLORREF dotCol = (st.pct >= 100) ? RGB(34, 197, 94) : RGB(76, 194, 255);
    const int dotR = std::max(3, sc(4));
    const int dotCx = sc(16);
    const int dotCy = sc(21);
    HBRUSH dotBr = CreateSolidBrush(dotCol);
    HPEN dotPen = CreatePen(PS_SOLID, 1, dotCol);
    ob = SelectObject(memDc, dotBr);
    op = SelectObject(memDc, dotPen);
    Ellipse(memDc, dotCx - dotR, dotCy - dotR, dotCx + dotR, dotCy + dotR);
    SelectObject(memDc, op);
    SelectObject(memDc, ob);
    DeleteObject(dotPen);
    DeleteObject(dotBr);

    HFONT fName = CreateFontW(-sc(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT fInfo = CreateFontW(-sc(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(memDc, fName);
    SetBkMode(memDc, TRANSPARENT);
    SetTextColor(memDc, RGB(242, 245, 252));
    std::wstring title = st.fileName.empty() ? (en ? L"File transfer" : L"Dateiübertragung") : st.fileName;
    RECT rName{ sc(28), sc(10), cardW - sc(14), sc(32) };
    DrawTextW(memDc, title.c_str(), -1, &rName, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    std::wostringstream infoSs;
    if (st.pct >= 100) {
        infoSs << (en ? L"Completed (100%)" : L"Abgeschlossen (100%)");
    } else {
        infoSs << st.pct << L"%";
    }
    if (st.speedMBps > 0.05) {
        infoSs << L"  ·  " << std::fixed << std::setprecision(1) << st.speedMBps << L" MB/s";
    }
    const std::wstring infoStr = infoSs.str();
    SelectObject(memDc, fInfo);
    SetTextColor(memDc, RGB(178, 186, 206));
    RECT rInfo{ sc(16), sc(32), cardW - sc(14), sc(50) };
    DrawTextW(memDc, infoStr.c_str(), -1, &rInfo, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Progress bar
    const int barL = sc(16);
    const int barR = cardW - sc(16);
    const int barT = sc(54);
    const int barB = sc(60);
    HBRUSH trkBr = CreateSolidBrush(RGB(52, 58, 76));
    RECT rTrk{ barL, barT, barR, barB };
    FillRect(memDc, &rTrk, trkBr);
    DeleteObject(trkBr);

    const int fillW = MulDiv(barR - barL, std::clamp(st.pct, 0, 100), 100);
    if (fillW > 0) {
        HBRUSH fBr = CreateSolidBrush(dotCol);
        RECT rFill{ barL, barT, barL + fillW, barB };
        FillRect(memDc, &rFill, fBr);
        DeleteObject(fBr);
    }

    SelectObject(memDc, oldFont);
    DeleteObject(fName);
    DeleteObject(fInfo);

    GdiFlush();
    auto* px = static_cast<uint32_t*>(bits);
    const size_t totalPx = static_cast<size_t>(cardW) * cardH;
    for (size_t i = 0; i < totalPx; ++i) {
        uint32_t c = px[i] & 0x00FFFFFFu;
        if (c != 0) {
            uint32_t r = (c >> 16) & 0xFFu;
            uint32_t g = (c >> 8) & 0xFFu;
            uint32_t b = c & 0xFFu;
            uint32_t alpha = (r <= 24 && g <= 26 && b <= 34) ? 0xDFu : 0xFAu;
            px[i] = (alpha << 24) | c;
        }
    }

    if (!m_toastTex || m_toastTexW != static_cast<uint32_t>(cardW) || m_toastTexH != static_cast<uint32_t>(cardH)) {
        m_toastSrv.Reset();
        m_toastTex.Reset();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(cardW);
        td.Height = static_cast<UINT>(cardH);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{};
        init.pSysMem = bits;
        init.SysMemPitch = static_cast<UINT>(cardW * 4);
        if (SUCCEEDED(m_device->CreateTexture2D(&td, &init, &m_toastTex))) {
            m_device->CreateShaderResourceView(m_toastTex.Get(), nullptr, &m_toastSrv);
            m_toastTexW = static_cast<uint32_t>(cardW);
            m_toastTexH = static_cast<uint32_t>(cardH);
        }
    } else {
        m_context->UpdateSubresource(m_toastTex.Get(), 0, nullptr, bits, static_cast<UINT>(cardW * 4), 0);
    }

    m_toastLastKey = key;

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    if (screenDc) ReleaseDC(nullptr, screenDc);
}

void D3D11Renderer::SetFullscreen(bool fullscreen) {
    if (!m_hwnd || m_fullscreen == fullscreen) return;
    m_fullscreen = fullscreen;
    if (m_fullscreen) {
        m_escReleasedCapture = false;
        SetWindowLongPtrW(m_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        int w = m_targetRect.right - m_targetRect.left;
        int h = m_targetRect.bottom - m_targetRect.top;
        if (w <= 0) w = static_cast<int>(m_srcWidth);
        if (h <= 0) h = static_cast<int>(m_srcHeight);
        SetWindowPos(m_hwnd, HWND_TOP, m_targetRect.left, m_targetRect.top, w, h,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        if (m_kvmEnabled && GetForegroundWindow() == m_hwnd) {
            SetKvmCapture(true);
        }
    } else {
        SetKvmCapture(false);
        SetWindowLongPtrW(m_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        int monW = m_targetRect.right - m_targetRect.left;
        int monH = m_targetRect.bottom - m_targetRect.top;
        if (monW <= 0) monW = static_cast<int>(m_srcWidth);
        if (monH <= 0) monH = static_cast<int>(m_srcHeight);
        int w = std::clamp(monW - 120, std::min(monW, 320), 1280);
        int h = std::clamp(monH - 120, std::min(monH, 240), 720);
        SetWindowPos(m_hwnd, HWND_NOTOPMOST, m_targetRect.left + 60, m_targetRect.top + 60, w, h,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    }
}

void D3D11Renderer::ToggleFullscreen() {
    SetFullscreen(!m_fullscreen);
}

void D3D11Renderer::PumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    FlushRelativeMouseMove();
}

void D3D11Renderer::Present() {
    const bool visibleForPresent = !m_hiddenByUser.load(std::memory_order_acquire) &&
                                   (!m_hwnd || !IsIconic(m_hwnd));

    // Wait outside m_gpuMutex with a short 2ms cap so WM_INPUT mouse messages are never blocked for 8ms!
    if (visibleForPresent && m_frameLatencyWaitable) {
        WaitForSingleObjectEx(m_frameLatencyWaitable, 2, FALSE);
    }

    bool hasCpuFrame = false;
    uint32_t cpuW = 0, cpuH = 0, cpuStride = 0;
    uint32_t cpuDirtyX = 0, cpuDirtyY = 0, cpuDirtyW = 0, cpuDirtyH = 0;
    {
        std::lock_guard<std::mutex> lock(m_cpuFrameMutex);
        if (m_pendingCpuFrame.dirty) {
            hasCpuFrame = true;
            cpuW = m_pendingCpuFrame.width;
            cpuH = m_pendingCpuFrame.height;
            cpuStride = m_pendingCpuFrame.stride;
            cpuDirtyX = m_pendingCpuFrame.dirtyX;
            cpuDirtyY = m_pendingCpuFrame.dirtyY;
            cpuDirtyW = m_pendingCpuFrame.dirtyW;
            cpuDirtyH = m_pendingCpuFrame.dirtyH;
            m_cpuUploadScratch.swap(m_pendingCpuFrame.bgra);
            m_pendingCpuFrame.dirty = false;
        }
    }

    PendingCursorUpdate cursorUpd;
    {
        std::lock_guard<std::mutex> lock(m_cursorMutex);
        if (m_pendingCursor.posDirty || m_pendingCursor.shapeDirty) {
            cursorUpd.posDirty = m_pendingCursor.posDirty;
            cursorUpd.visible = m_pendingCursor.visible;
            cursorUpd.x = m_pendingCursor.x;
            cursorUpd.y = m_pendingCursor.y;
            cursorUpd.shapeDirty = m_pendingCursor.shapeDirty;
            if (cursorUpd.shapeDirty) {
                cursorUpd.shapeType = m_pendingCursor.shapeType;
                cursorUpd.width = m_pendingCursor.width;
                cursorUpd.height = m_pendingCursor.height;
                cursorUpd.pitch = m_pendingCursor.pitch;
                cursorUpd.hotX = m_pendingCursor.hotX;
                cursorUpd.hotY = m_pendingCursor.hotY;
                cursorUpd.shapeData.swap(m_pendingCursor.shapeData);
            }
            m_pendingCursor.posDirty = false;
            m_pendingCursor.shapeDirty = false;
        }
    }

    ComPtr<IDXGISwapChain1> scToPresent;
    UINT presentFlags = 0;
    {
        std::lock_guard<std::mutex> gpuLock(m_gpuMutex);
        if (hasCpuFrame && !m_cpuUploadScratch.empty()) {
            UploadCpuBgra(m_cpuUploadScratch.data(), cpuStride, cpuW, cpuH,
                          cpuDirtyX, cpuDirtyY, cpuDirtyW, cpuDirtyH);
        }
        if (cursorUpd.posDirty || cursorUpd.shapeDirty) {
            UpdateCursor(cursorUpd.visible, cursorUpd.x, cursorUpd.y,
                         cursorUpd.shapeDirty, cursorUpd.shapeType,
                         cursorUpd.width, cursorUpd.height, cursorUpd.pitch,
                         cursorUpd.hotX, cursorUpd.hotY,
                         cursorUpd.shapeDirty ? cursorUpd.shapeData.data() : nullptr,
                         cursorUpd.shapeDirty ? cursorUpd.shapeData.size() : 0);
        }

        if (!visibleForPresent) {
            return;
        }

        RebuildSwapChainIfNeeded();
        if (!m_context || !m_swapChain || !m_rtv || !m_frameSrv) return;

        float winAspect = static_cast<float>(m_winWidth) / static_cast<float>(std::max<uint32_t>(1, m_winHeight));
        float srcAspect = static_cast<float>(m_srcWidth) / static_cast<float>(std::max<uint32_t>(1, m_srcHeight));
        float drawW = 2.0f, drawH = 2.0f, offX = -1.0f, offY = 1.0f;
        if (winAspect > srcAspect) {
            drawW = 2.0f * (srcAspect / winAspect);
            offX = -drawW * 0.5f;
        } else if (srcAspect > winAspect) {
            drawH = 2.0f * (winAspect / srcAspect);
            offY = drawH * 0.5f;
        }

        // Skip full-screen 16-bit HDR backbuffer clear when the video quad covers 100% of pixels
        if (drawW < 1.999f || drawH < 1.999f) {
            const float clearHdr[4] = { 0.0004f, 0.0004f, 0.0008f, 1.0f };
            const float clearSdr[4] = { 0.02f, 0.02f, 0.03f, 1.0f };
            m_context->ClearRenderTargetView(m_rtv.Get(), m_hdrSwapChain ? clearHdr : clearSdr);
        }
        m_context->OMSetRenderTargets(1, m_rtv.GetAddressOf(), nullptr);

        D3D11_VIEWPORT vp{};
        vp.Width = static_cast<float>(m_winWidth);
        vp.Height = static_cast<float>(m_winHeight);
        vp.MaxDepth = 1.0f;
        m_context->RSSetViewports(1, &vp);

        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        m_context->IASetInputLayout(nullptr);
        m_context->VSSetShader(m_vs.Get(), nullptr, 0);
        m_context->PSSetSamplers(0, 1, m_sampler.GetAddressOf());

        // Update cached color constant buffers ONLY when color config, HDR mode, or white scale changes
        if (m_colorCbDirty && m_colorCb && m_colorCbOverlay) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_colorCb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                ColorShaderConstants cb = ComputeColorShaderConstants(m_colorConfig, m_hdrSwapChain, m_osSdrWhiteScale, false);
                std::memcpy(mapped.pData, &cb, sizeof(cb));
                m_context->Unmap(m_colorCb.Get(), 0);
            }
            if (SUCCEEDED(m_context->Map(m_colorCbOverlay.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                ColorShaderConstants cb = ComputeColorShaderConstants(m_colorConfig, m_hdrSwapChain, m_osSdrWhiteScale, true);
                std::memcpy(mapped.pData, &cb, sizeof(cb));
                m_context->Unmap(m_colorCbOverlay.Get(), 0);
            }
            m_colorCbDirty = false;
        }

        auto bindColorCb = [&](bool isCursor) {
            ID3D11Buffer* cb = isCursor ? m_colorCbOverlay.Get() : m_colorCb.Get();
            if (cb) {
                m_context->PSSetConstantBuffers(1, 1, &cb);
            }
        };

        auto drawQuad = [&](float x, float y, float w, float h, ID3D11ShaderResourceView* srv, bool blend, bool isCursor) {
            if (!m_quadCb) return;
            bindColorCb(isCursor);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_quadCb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                QuadCB cb{ x, y, w, h };
                std::memcpy(mapped.pData, &cb, sizeof(cb));
                m_context->Unmap(m_quadCb.Get(), 0);
                m_context->VSSetConstantBuffers(0, 1, m_quadCb.GetAddressOf());
                m_context->PSSetShader(m_ps.Get(), nullptr, 0);
                ID3D11ShaderResourceView* srvs[2] = { srv, nullptr };
                m_context->PSSetShaderResources(0, 2, srvs);
                m_context->OMSetBlendState(blend ? m_alphaBlend.Get() : nullptr, nullptr, 0xFFFFFFFF);
                m_context->Draw(4, 0);
            }
        };

        const uint32_t readIdx = m_nv12ReadIdx.load(std::memory_order_acquire);
        const bool useNv12 = m_frameIsNv12.load(std::memory_order_acquire) &&
                             m_psNv12 && m_nv12YSrv[readIdx] && m_nv12UvSrv[readIdx];
        if (useNv12 && m_quadCb) {
            bindColorCb(false);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_quadCb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                QuadCB cb{ offX, offY, drawW, drawH };
                std::memcpy(mapped.pData, &cb, sizeof(cb));
                m_context->Unmap(m_quadCb.Get(), 0);
                m_context->VSSetConstantBuffers(0, 1, m_quadCb.GetAddressOf());
                m_context->PSSetShader(m_psNv12.Get(), nullptr, 0);
                ID3D11ShaderResourceView* srvs[2] = { m_nv12YSrv[readIdx].Get(), m_nv12UvSrv[readIdx].Get() };
                m_context->PSSetShaderResources(0, 2, srvs);
                m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
                m_context->Draw(4, 0);
                ID3D11ShaderResourceView* nullSrvs[2] = { nullptr, nullptr };
                m_context->PSSetShaderResources(0, 2, nullSrvs);
            }
        } else {
            drawQuad(offX, offY, drawW, drawH, m_frameSrv.Get(), false, false);
        }

        if (m_cursorVisible && m_cursorSrv && m_cursorW > 0 && m_cursorH > 0) {
            float cx = static_cast<float>(m_cursorX - static_cast<int32_t>(m_cursorHotX)) / static_cast<float>(m_srcWidth);
            float cy = static_cast<float>(m_cursorY - static_cast<int32_t>(m_cursorHotY)) / static_cast<float>(m_srcHeight);
            float cw = static_cast<float>(m_cursorW) / static_cast<float>(m_srcWidth);
            float ch = static_cast<float>(m_cursorH) / static_cast<float>(m_srcHeight);
            drawQuad(offX + cx * drawW, offY - cy * drawH, cw * drawW, ch * drawH, m_cursorSrv.Get(), true, true);
        }

        if (m_hudVisible.load(std::memory_order_relaxed) && m_winWidth > 0 && m_winHeight > 0) {
            UpdateHudTextureIfNeeded();
            if (m_hudSrv && m_hudTexW > 0 && m_hudTexH > 0) {
                float hx = -1.0f + (2.0f * static_cast<float>(m_hudRect.left)) / static_cast<float>(m_winWidth);
                float hy = 1.0f - (2.0f * static_cast<float>(m_hudRect.top)) / static_cast<float>(m_winHeight);
                float hw = (2.0f * static_cast<float>(m_hudTexW)) / static_cast<float>(m_winWidth);
                float hh = (2.0f * static_cast<float>(m_hudTexH)) / static_cast<float>(m_winHeight);
                drawQuad(hx, hy, hw, hh, m_hudSrv.Get(), true, true);
            }
        }

        if (m_winWidth > 0 && m_winHeight > 0) {
            if (m_dragHoverActive.load(std::memory_order_relaxed)) {
                UpdateDragOverlayTextureIfNeeded();
                if (m_dragOverlaySrv && m_dragOverlayW > 0 && m_dragOverlayH > 0) {
                    int dxPx = (static_cast<int>(m_winWidth) - static_cast<int>(m_dragOverlayW)) / 2;
                    int dyPx = (static_cast<int>(m_winHeight) - static_cast<int>(m_dragOverlayH)) / 2;
                    float dx = -1.0f + (2.0f * static_cast<float>(dxPx)) / static_cast<float>(m_winWidth);
                    float dy = 1.0f - (2.0f * static_cast<float>(dyPx)) / static_cast<float>(m_winHeight);
                    float dw = (2.0f * static_cast<float>(m_dragOverlayW)) / static_cast<float>(m_winWidth);
                    float dh = (2.0f * static_cast<float>(m_dragOverlayH)) / static_cast<float>(m_winHeight);
                    drawQuad(dx, dy, dw, dh, m_dragOverlaySrv.Get(), true, true);
                }
            }
            UpdateToastTextureIfNeeded();
            if (m_toastSrv && m_toastTexW > 0 && m_toastTexH > 0) {
                UINT tdpi = m_hwnd ? GetDpiForWindow(m_hwnd) : 96;
                if (tdpi < 72) tdpi = 96;
                int margin = MulDiv(16, static_cast<int>(tdpi), 96);
                int txPx = std::max(0, static_cast<int>(m_winWidth) - static_cast<int>(m_toastTexW) - margin);
                int tyPx = std::max(0, static_cast<int>(m_winHeight) - static_cast<int>(m_toastTexH) - margin);
                float tx = -1.0f + (2.0f * static_cast<float>(txPx)) / static_cast<float>(m_winWidth);
                float ty = 1.0f - (2.0f * static_cast<float>(tyPx)) / static_cast<float>(m_winHeight);
                float tw = (2.0f * static_cast<float>(m_toastTexW)) / static_cast<float>(m_winWidth);
                float th = (2.0f * static_cast<float>(m_toastTexH)) / static_cast<float>(m_winHeight);
                drawQuad(tx, ty, tw, th, m_toastSrv.Get(), true, true);
            }
        }

        scToPresent = m_swapChain;
        if (!m_smoothVSync.load(std::memory_order_relaxed) && m_allowTearing && m_useTearingOnPresent) {
            presentFlags |= DXGI_PRESENT_ALLOW_TEARING;
        }
    }

    // Never hold m_gpuMutex across IDXGISwapChain::Present()
    const UINT syncInterval = m_smoothVSync.load(std::memory_order_relaxed) ? 1u : 0u;
    HRESULT hr = scToPresent->Present(syncInterval, presentFlags);
    if (hr == DXGI_ERROR_INVALID_CALL && (presentFlags & DXGI_PRESENT_ALLOW_TEARING) != 0) {
        Logger::Instance().Warn("RND-D3D", L"DXGI_PRESENT_ALLOW_TEARING returned DXGI_ERROR_INVALID_CALL; falling back to standard flip Present.");
        m_useTearingOnPresent = false;
        hr = scToPresent->Present(0, presentFlags & ~DXGI_PRESENT_ALLOW_TEARING);
    }
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        Logger::Instance().Warn("RND-D3D", L"DXGI device lost during Present: " + FormatHr(hr));
        m_deviceLost.store(true);
    }
}

bool D3D11Renderer::ConsumeDeviceLost() {
    bool lost = m_deviceLost.exchange(false);
    if (!lost) {
        std::lock_guard<std::mutex> gpuLock(m_gpuMutex);
        if (m_device && FAILED(m_device->GetDeviceRemovedReason())) {
            lost = true;
        }
    }
    return lost;
}

bool D3D11Renderer::RecreateDeviceAndResources() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return false;

    std::lock_guard<std::mutex> gpuLock(m_gpuMutex);
    m_deviceGen.fetch_add(1, std::memory_order_release);

    if (m_frameLatencyWaitable) {
        CloseHandle(m_frameLatencyWaitable);
        m_frameLatencyWaitable = nullptr;
    }
    m_cursorSrv.Reset();
    m_cursorTex.Reset();
    m_hudSrv.Reset();
    m_hudTex.Reset();
    m_hudLastKey.clear();
    m_dragOverlaySrv.Reset();
    m_dragOverlayTex.Reset();
    m_dragOverlayW = 0;
    m_dragOverlayH = 0;
    m_dragOverlayDpi = 0;
    m_toastSrv.Reset();
    m_toastTex.Reset();
    m_toastTexW = 0;
    m_toastTexH = 0;
    m_toastLastKey.clear();
    for (int i = 0; i < 2; ++i) {
        m_nv12UvSrv[i].Reset();
        m_nv12YSrv[i].Reset();
        m_nv12Tex[i].Reset();
    }
    m_nv12ReadIdx.store(0, std::memory_order_relaxed);
    m_frameSrv.Reset();
    m_frameTex.Reset();
    m_colorCbOverlay.Reset();
    m_colorCb.Reset();
    m_colorCbDirty = true;
    m_quadCb.Reset();
    m_alphaBlend.Reset();
    m_sampler.Reset();
    m_psNv12.Reset();
    m_ps.Reset();
    m_vs.Reset();
    m_rtv.Reset();
    m_swapChain.Reset();
    m_context.Reset();
    m_device.Reset();
    m_swapChainFlags = 0;
    m_allowTearing = false;
    m_useTearingOnPresent = true;
    m_frameIsNv12.store(false);

    m_currentMonitor = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
    MonitorHdrInfo hdrInfo{};
    QueryMonitorHdrInfo(m_currentMonitor, hdrInfo);
    m_monitorIsHdr = hdrInfo.isHdr;
    m_osSdrWhiteScale = hdrInfo.sdrWhiteScale;
    m_needSwapChainRebuild = false;

    if (!CreateDeviceAndShaders() ||
        !CreateSwapChain(m_winWidth, m_winHeight) ||
        !EnsureFrameTexture(m_srcWidth, m_srcHeight, m_nv12Is10Bit)) {
        return false;
    }

    m_deviceLost.store(false);
    m_needRepaint.store(true);
    UpdateTitle();
    SignalWake();
    return true;
}

LRESULT D3D11Renderer::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        m_needRepaint.store(true);
        SignalWake();
        return 0;
    }
    case WM_SETCURSOR:
        if (m_kvmEnabled && m_kvmCaptured && LOWORD(lp) == HTCLIENT) {
            SetCursor(nullptr);
            return TRUE;
        }
        break;
    case WM_DISPLAYCHANGE:
        m_needSwapChainRebuild = true;
        m_needRepaint.store(true);
        SignalWake();
        return 0;
    case WM_MOVE: {
        HMONITOR curMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (curMon != m_currentMonitor) {
            m_needSwapChainRebuild = true;
            m_needRepaint.store(true);
            SignalWake();
        }
        if (m_kvmCaptured) {
            UpdateCursorClip();
        }
        return 0;
    }
    case WM_DPICHANGED: {
        if (!m_fullscreen) {
            const RECT* suggested = reinterpret_cast<const RECT*>(lp);
            if (suggested) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        m_needSwapChainRebuild = true;
        m_needRepaint.store(true);
        SignalWake();
        return 0;
    }
    case WM_SIZE: {
        UINT w = LOWORD(lp);
        UINT h = HIWORD(lp);
        if (w > 0 && h > 0) {
            std::lock_guard<std::mutex> gpuLock(m_gpuMutex);
            if (m_swapChain) {
                ResizeSwapChain(w, h);
            }
        }
        if (m_kvmCaptured) {
            UpdateCursorClip();
        }
        SignalWake();
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            m_hudDraggingVol = false;
            m_hudHovered = false;
            m_hudTopHover = false;
            SetKvmCapture(false);
        }
        break;
    case WM_CAPTURECHANGED:
        if (m_hudDraggingVol) {
            m_hudDraggingVol = false;
            m_needRepaint.store(true);
            SignalWake();
        }
        break;
    case WM_KILLFOCUS: {
        m_suppressKeyUpMask = 0;
        m_suppressKeyUpVk = 0;
        m_suppressEscUp = false;
        m_hudDraggingVol = false;
        SetKvmCapture(false);
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        ReleaseRemoteModifiers();
        break;
    }
    case WM_INPUT: {
        if (!m_kvmEnabled || !m_kvmCaptured) {
            break;
        }
        uint8_t rawBuf[128]{};
        UINT dwSize = sizeof(rawBuf);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, rawBuf, &dwSize, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1)) {
            const auto* raw = reinterpret_cast<const RAWINPUT*>(rawBuf);
            if (raw->header.dwType == RIM_TYPEMOUSE) {
                int32_t dx = 0, dy = 0;
                if ((raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
                    dx = static_cast<int32_t>(raw->data.mouse.lLastX);
                    dy = static_cast<int32_t>(raw->data.mouse.lLastY);
                } else {
                    const bool isVirtualDesk = (raw->data.mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
                    int32_t scrW = std::max<int32_t>(1, GetSystemMetrics(isVirtualDesk ? SM_CXVIRTUALSCREEN : SM_CXSCREEN));
                    int32_t scrH = std::max<int32_t>(1, GetSystemMetrics(isVirtualDesk ? SM_CYVIRTUALSCREEN : SM_CYSCREEN));
                    int32_t px = static_cast<int32_t>((static_cast<int64_t>(raw->data.mouse.lLastX) * scrW) / 65535);
                    int32_t py = static_cast<int32_t>((static_cast<int64_t>(raw->data.mouse.lLastY) * scrH) / 65535);
                    if (m_hasLastAbsRaw) {
                        dx = px - m_lastAbsRawX;
                        dy = py - m_lastAbsRawY;
                    }
                    m_lastAbsRawX = px;
                    m_lastAbsRawY = py;
                    m_hasLastAbsRaw = true;
                }
                m_pendingRelDx += dx;
                m_pendingRelDy += dy;

                // Immediate sub-millisecond UDP dispatch (if no more WM_INPUT messages are queued in the thread queue
                // or >= 1ms has elapsed since last flush, dispatch immediately without waiting for PumpMessages end!)
                MSG nextMsg{};
                if (!PeekMessageW(&nextMsg, hwnd, WM_INPUT, WM_INPUT, PM_NOREMOVE)) {
                    FlushRelativeMouseMove();
                } else {
                    LARGE_INTEGER nowQpc{}, freq{};
                    QueryPerformanceCounter(&nowQpc);
                    QueryPerformanceFrequency(&freq);
                    uint64_t minTicks = static_cast<uint64_t>(std::max<LONGLONG>(1, freq.QuadPart / 1000)); // 1ms (1000 Hz)
                    if (static_cast<uint64_t>(nowQpc.QuadPart) - m_lastMouseFlushQpc >= minTicks) {
                        m_lastMouseFlushQpc = static_cast<uint64_t>(nowQpc.QuadPart);
                        FlushRelativeMouseMove();
                    }
                }
            }
        }
        return 0;
    }
    case WM_APP + 120:
        ExecutePanicReleaseOnWindowThread();
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        const bool isFirst = ((lp & (1 << 30)) == 0);
        const bool ctrl = GetKeyState(VK_CONTROL) < 0;
        const bool alt = GetKeyState(VK_MENU) < 0;
        const bool shift = GetKeyState(VK_SHIFT) < 0;
        const bool win = (GetKeyState(VK_LWIN) < 0) || (GetKeyState(VK_RWIN) < 0);
        const uint32_t vk = static_cast<uint32_t>(wp);

        ReceiverHotkeys hk{};
        {
            std::lock_guard<std::mutex> hkl(m_hotkeysMutex);
            hk = m_hotkeys;
        }
        auto armSuppress = [&](uint32_t mainVk) {
            m_suppressKeyUpVk = mainVk;
            m_suppressKeyUpMask = 0x1u;
            if (ctrl)  m_suppressKeyUpMask |= 0x2u;
            if (alt)   m_suppressKeyUpMask |= 0x4u;
            if (shift) m_suppressKeyUpMask |= 0x8u;
        };

        if (MatchesKeyEvent(hk.panicRelease, vk, ctrl, alt, shift, win)) {
            if (isFirst) {
                armSuppress(vk);
                ExecutePanicReleaseOnWindowThread();
            }
            return 0;
        }
        if ((m_fullscreen || m_kvmCaptured) && MatchesKeyEvent(hk.exitFullscreenKvm, vk, ctrl, alt, shift, win)) {
            if (isFirst) {
                if (vk == VK_ESCAPE) {
                    m_suppressEscUp = true;
                } else {
                    armSuppress(vk);
                }
                m_escReleasedCapture = true;
                if (m_fullscreen) {
                    SetFullscreen(false);
                }
                SetKvmCapture(false);
            }
            return 0;
        }
        if (MatchesKeyEvent(hk.toggleFullscreen, vk, ctrl, alt, shift, win)) {
            if (isFirst) {
                armSuppress(vk);
                ToggleFullscreen();
            }
            return 0;
        }
        if (MatchesKeyEvent(hk.toggleKvm, vk, ctrl, alt, shift, win)) {
            if (isFirst) {
                bool enabling = !m_kvmEnabled;
                m_escReleasedCapture = false;
                armSuppress(vk);
                SetKvmEnabled(enabling);
                if (m_kvmToggleCb) {
                    m_kvmToggleCb(enabling);
                }
            }
            return 0;
        }
        if (MatchesKeyEvent(hk.toggleHud, vk, ctrl, alt, shift, win)) {
            if (isFirst) {
                armSuppress(vk);
                SetHudVisible(!m_hudVisible.load(std::memory_order_relaxed));
            }
            return 0;
        }
        if (msg == WM_SYSKEYDOWN && wp == VK_F4) {
            break;
        }
        if (m_kvmEnabled && m_kvmKeyCb) {
            KvmKeyEvent ev{};
            ev.vk = static_cast<uint16_t>(wp);
            ev.scanCode = static_cast<uint16_t>((lp >> 16) & 0xFF);
            ev.isDown = 1;
            ev.isExtended = (lp & (1 << 24)) ? 1 : 0;

            const auto kbMode = static_cast<KvmKeyboardMode>(m_kvmKeyboardMode.load(std::memory_order_relaxed));
            bool usedUnicode = false;
            if (kbMode == KvmKeyboardMode::UnicodePcLayout) {
                const bool isShortcutChord = win || (ctrl && !alt) || (alt && !ctrl);
                const bool isSpecialKey =
                    (vk == VK_BACK || vk == VK_TAB || vk == VK_RETURN || vk == VK_ESCAPE ||
                     vk == VK_SPACE || (vk >= VK_PRIOR && vk <= VK_DOWN) ||
                     (vk >= VK_F1 && vk <= VK_F24) || vk == VK_INSERT || vk == VK_DELETE ||
                     vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
                     vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
                     vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
                     vk == VK_LWIN || vk == VK_RWIN || vk == VK_CAPITAL);
                if (!isShortcutChord && !isSpecialKey) {
                    BYTE kbState[256]{};
                    if (GetKeyboardState(kbState)) {
                        wchar_t wbuf[8]{};
                        HKL hkl = GetKeyboardLayout(0);
                        int rc = ToUnicodeEx(vk, ev.scanCode, kbState, wbuf, _countof(wbuf), 0, hkl);
                        if (rc == 1 && wbuf[0] >= 0x20 && wbuf[0] != 0x7F) {
                            ev.scanCode = static_cast<uint16_t>(wbuf[0]);
                            ev.flags = kKeyFlagUnicodeChar;
                            m_unicodeDownMap[vk] = ev.scanCode;
                            usedUnicode = true;
                        } else if (rc < 0) {
                            wchar_t dummy[8]{};
                            BYTE emptyState[256]{};
                            ToUnicodeEx(VK_SPACE, 0, emptyState, dummy, _countof(dummy), 0, hkl);
                        }
                    }
                }
            }
            if (!usedUnicode) {
                if (isFirst) {
                    m_unicodeDownMap.erase(vk);
                }
                ev.flags = (ev.scanCode != 0 && vk != VK_PAUSE && vk != VK_NUMLOCK)
                               ? kKeyFlagUseScancode
                               : kKeyFlagNone;
            }
            m_kvmKeyCb(ev);
            return 0;
        }
        break;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP: {
        const uint32_t vk = static_cast<uint32_t>(wp);
        if (vk == VK_ESCAPE && m_suppressEscUp) {
            m_suppressEscUp = false;
            return 0;
        }
        if (msg == WM_SYSKEYUP && vk == VK_F4) {
            break;
        }
        if (m_suppressKeyUpMask != 0) {
            if ((m_suppressKeyUpMask & 0x1u) && vk == m_suppressKeyUpVk) {
                m_suppressKeyUpMask &= ~0x1u;
                m_suppressKeyUpVk = 0;
                return 0;
            }
            if ((m_suppressKeyUpMask & 0x2u) && (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL)) {
                m_suppressKeyUpMask &= ~0x2u;
                return 0;
            }
            if ((m_suppressKeyUpMask & 0x4u) && (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU)) {
                m_suppressKeyUpMask &= ~0x4u;
                return 0;
            }
            if ((m_suppressKeyUpMask & 0x8u) && (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT)) {
                m_suppressKeyUpMask &= ~0x8u;
                return 0;
            }
        }
        if (m_kvmEnabled && m_kvmKeyCb) {
            KvmKeyEvent ev{};
            ev.vk = static_cast<uint16_t>(wp);
            ev.scanCode = static_cast<uint16_t>((lp >> 16) & 0xFF);
            ev.isDown = 0;
            ev.isExtended = (lp & (1 << 24)) ? 1 : 0;
            auto uit = m_unicodeDownMap.find(vk);
            if (uit != m_unicodeDownMap.end()) {
                ev.scanCode = uit->second;
                ev.flags = kKeyFlagUnicodeChar;
                m_unicodeDownMap.erase(uit);
            } else {
                ev.flags = (ev.scanCode != 0 && vk != VK_PAUSE && vk != VK_NUMLOCK)
                               ? kKeyFlagUseScancode
                               : kKeyFlagNone;
            }
            m_kvmKeyCb(ev);
            return 0;
        }
        break;
    }
    case WM_MOUSEMOVE: {
        int mx = static_cast<int16_t>(LOWORD(lp));
        int my = static_cast<int16_t>(HIWORD(lp));
        if (m_hudDraggingVol) {
            uint32_t pct = HudVolumeFromX(mx);
            SetHudAudioVolumePct(pct);
            if (m_hudActionCb) {
                m_hudActionCb(HudAction::SetAudioVolume, pct);
            }
            return 0;
        }
        UINT dpi = m_hwnd ? GetDpiForWindow(m_hwnd) : 96;
        if (dpi < 72) dpi = 96;
        auto sc = [&](int px) -> int { return MulDiv(px, static_cast<int>(dpi), 96); };
        const bool autoHide = m_hudAutoHide.load(std::memory_order_relaxed);
        const bool topZone = autoHide && !m_kvmCaptured && m_winWidth > 0 &&
                             (my >= 0 && my <= sc(44)) &&
                             (std::abs(mx - static_cast<int>(m_winWidth) / 2) <= sc(260));
        if (!m_kvmCaptured && m_hudVisible.load(std::memory_order_relaxed)) {
            RECT hitRc = m_hudRect;
            InflateRect(&hitRc, sc(10), sc(10));
            bool inHud = PtInRect(&hitRc, POINT{ mx, my }) != FALSE;
            int hoverBtn = -1;
            if (inHud || topZone) {
                for (int i = 0; i < kHudBtnCount; ++i) {
                    if (PtInRect(&m_hudBtnRects[i], POINT{ mx, my })) {
                        hoverBtn = i;
                        break;
                    }
                }
            }
            if (inHud != m_hudHovered || topZone != m_hudTopHover || hoverBtn != m_hudHoverBtn) {
                m_hudHovered = inHud;
                m_hudTopHover = topZone;
                m_hudHoverBtn = hoverBtn;
                m_needRepaint.store(true);
                SignalWake();
            }
        } else if (m_hudHovered || m_hudTopHover || m_hudHoverBtn != -1) {
            m_hudHovered = false;
            m_hudTopHover = false;
            m_hudHoverBtn = -1;
            m_needRepaint.store(true);
            SignalWake();
        }
        // Seamless Edge KVM Auto-Enter (100% user-mode, hook-free):
        // When the PC cursor enters through the configured edge after cooldown, engage KVM capture cleanly.
        const auto edge = static_cast<EdgeKvmMode>(m_edgeKvmMode.load(std::memory_order_relaxed));
        if (!m_kvmCaptured && m_kvmEnabled && edge != EdgeKvmMode::Off &&
            !m_hudHovered && !m_hudTopHover && !m_hudDraggingVol &&
            m_winWidth >= 64 && m_winHeight >= 64) {
            const uint64_t now = GetTickCount64();
            if (now - m_edgeReleaseTick >= 450) {
                bool atEdge = false;
                if (edge == EdgeKvmMode::Left && mx <= 8) atEdge = true;
                else if (edge == EdgeKvmMode::Right && mx >= static_cast<int>(m_winWidth) - 9) atEdge = true;
                else if (edge == EdgeKvmMode::Top && my <= 8) atEdge = true;
                else if (edge == EdgeKvmMode::Bottom && my >= static_cast<int>(m_winHeight) - 9) atEdge = true;
                if (atEdge) {
                    m_escReleasedCapture = false;
                    if (GetFocus() != hwnd) {
                        SetForegroundWindow(hwnd);
                        SetFocus(hwnd);
                    }
                    WarpSurfaceCursorToClientPoint(mx, my);
                    SetKvmCapture(true);
                    break;
                }
            }
        }
        EmitMouseEvent(kMouseMove, mx, my);
        break;
    }
    case WM_LBUTTONDOWN: {
        int mx = static_cast<int16_t>(LOWORD(lp));
        int my = static_cast<int16_t>(HIWORD(lp));
        if (!m_kvmCaptured && m_hudVisible.load(std::memory_order_relaxed) && (m_hudHovered || m_hudTopHover)) {
            for (int i = 0; i < kHudBtnCount; ++i) {
                if (PtInRect(&m_hudBtnRects[i], POINT{ mx, my })) {
                    if (i == 0) {
                        if (m_hudActionCb) m_hudActionCb(HudAction::CycleProfile, 0);
                    } else if (i == 1) {
                        if (m_hudActionCb) m_hudActionCb(HudAction::CycleCodec, 0);
                    } else if (i == 2) {
                        if (m_hudActionCb) m_hudActionCb(HudAction::CycleFps, 0);
                    } else if (i == 3) {
                        if (m_hudActionCb) m_hudActionCb(HudAction::ToggleSmooth, 0);
                    } else if (i == 4) {
                        if (m_hudActionCb) m_hudActionCb(HudAction::ToggleAudioMute, 0);
                    } else if (i == kHudVolBarIdx) {
                        m_hudDraggingVol = true;
                        SetCapture(hwnd);
                        uint32_t pct = HudVolumeFromX(mx);
                        SetHudAudioVolumePct(pct);
                        if (m_hudActionCb) m_hudActionCb(HudAction::SetAudioVolume, pct);
                    } else if (i == 6) {
                        bool enabling = !m_kvmEnabled;
                        m_escReleasedCapture = false;
                        SetKvmEnabled(enabling);
                        if (m_kvmToggleCb) m_kvmToggleCb(enabling);
                    } else if (i == 7) {
                        ToggleFullscreen();
                    } else if (i == 8) {
                        if (m_hudActionCb) m_hudActionCb(HudAction::ToggleAutoHide, 0);
                    } else if (i == 9) {
                        PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    }
                    return 0;
                }
            }
        }
        if (GetFocus() != hwnd) {
            SetForegroundWindow(hwnd);
            SetFocus(hwnd);
        }
        SetCapture(hwnd);
        EmitMouseEvent(kMouseLeftDown, mx, my);
        return 0;
    }
    case WM_LBUTTONUP:
        if (m_hudDraggingVol) {
            m_hudDraggingVol = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            m_needRepaint.store(true);
            SignalWake();
            return 0;
        }
        if (GetCapture() == hwnd) ReleaseCapture();
        EmitMouseEvent(kMouseLeftUp, static_cast<int16_t>(LOWORD(lp)), static_cast<int16_t>(HIWORD(lp)));
        return 0;
    case WM_RBUTTONDOWN:
        if (GetFocus() != hwnd) {
            SetForegroundWindow(hwnd);
            SetFocus(hwnd);
        }
        EmitMouseEvent(kMouseRightDown, static_cast<int16_t>(LOWORD(lp)), static_cast<int16_t>(HIWORD(lp)));
        return 0;
    case WM_RBUTTONUP:
        EmitMouseEvent(kMouseRightUp, static_cast<int16_t>(LOWORD(lp)), static_cast<int16_t>(HIWORD(lp)));
        return 0;
    case WM_MBUTTONDOWN:
        if (GetFocus() != hwnd) {
            SetForegroundWindow(hwnd);
            SetFocus(hwnd);
        }
        EmitMouseEvent(kMouseMidDown, static_cast<int16_t>(LOWORD(lp)), static_cast<int16_t>(HIWORD(lp)));
        return 0;
    case WM_MBUTTONUP:
        EmitMouseEvent(kMouseMidUp, static_cast<int16_t>(LOWORD(lp)), static_cast<int16_t>(HIWORD(lp)));
        return 0;
    case WM_XBUTTONDOWN:
        if (GetFocus() != hwnd) {
            SetForegroundWindow(hwnd);
            SetFocus(hwnd);
        }
        EmitMouseEvent((HIWORD(wp) == XBUTTON1) ? kMouseX1Down : kMouseX2Down,
                       static_cast<int16_t>(LOWORD(lp)), static_cast<int16_t>(HIWORD(lp)));
        return TRUE;
    case WM_XBUTTONUP:
        EmitMouseEvent((HIWORD(wp) == XBUTTON1) ? kMouseX1Up : kMouseX2Up,
                       static_cast<int16_t>(LOWORD(lp)), static_cast<int16_t>(HIWORD(lp)));
        return TRUE;
    case WM_MOUSEWHEEL: {
        POINT pt{ static_cast<LONG>(static_cast<int16_t>(LOWORD(lp))), static_cast<LONG>(static_cast<int16_t>(HIWORD(lp))) };
        ScreenToClient(hwnd, &pt);
        EmitMouseEvent(kMouseWheel, pt.x, pt.y, static_cast<int16_t>(HIWORD(wp)));
        return 0;
    }
    case WM_MOUSEHWHEEL: {
        POINT pt{ static_cast<LONG>(static_cast<int16_t>(LOWORD(lp))), static_cast<LONG>(static_cast<int16_t>(HIWORD(lp))) };
        ScreenToClient(hwnd, &pt);
        EmitMouseEvent(kMouseHWheel, pt.x, pt.y, static_cast<int16_t>(HIWORD(wp)));
        return 0;
    }
    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wp);
        UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
        std::vector<std::wstring> files;
        files.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len > 0 && len < 32768) {
                std::wstring path(len, L'\0');
                DragQueryFileW(hDrop, i, path.data(), len + 1);
                files.push_back(std::move(path));
            }
        }
        DragFinish(hDrop);
        if (!files.empty() && m_fileDropCb) {
            m_fileDropCb(files);
        }
        return 0;
    }
    case WM_CLOSE:
        SetKvmCapture(false);
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        ReleaseRemoteModifiers();
        m_hiddenByUser.store(true);
        ShowWindow(hwnd, SW_HIDE);
        SignalWake();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace s2p
