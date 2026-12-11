#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <ole2.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "../common/Protocol.h"
#include "../common/ColorProfile.h"
#include "../common/Hotkeys.h"

namespace s2p {

class D3D11Renderer {
public:
    enum class HudAction : uint8_t {
        CycleCodec = 0,
        CycleFps = 1,
        ToggleSmooth = 2,
        ToggleAudioMute = 3,
        CycleProfile = 4,
        SetAudioVolume = 5,
        ToggleAutoHide = 6
    };

    using FileDropCallback  = std::function<void(const std::vector<std::wstring>&)>;
    using KvmMouseCallback  = std::function<void(const KvmMouseEvent&)>;
    using KvmKeyCallback    = std::function<void(const KvmKeyEvent&)>;
    using KvmToggleCallback = std::function<void(bool)>;
    using HudActionCallback = std::function<void(HudAction, uint32_t)>;

    D3D11Renderer();
    ~D3D11Renderer();

    D3D11Renderer(const D3D11Renderer&) = delete;
    D3D11Renderer& operator=(const D3D11Renderer&) = delete;

    void SetFileDropCallback(FileDropCallback cb) { m_fileDropCb = std::move(cb); }
    void SetHudActionCallback(HudActionCallback cb) { m_hudActionCb = std::move(cb); }
    void SetKvmCallbacks(KvmMouseCallback mouseCb, KvmKeyCallback keyCb, KvmToggleCallback toggleCb = nullptr) {
        m_kvmMouseCb = std::move(mouseCb);
        m_kvmKeyCb = std::move(keyCb);
        m_kvmToggleCb = std::move(toggleCb);
    }
    void SetKvmEnabled(bool enabled);
    bool IsKvmEnabled() const { return m_kvmEnabled; }
    void SetKvmMouseSpeedPct(uint32_t pct);
    uint32_t GetKvmMouseSpeedPct() const { return m_kvmMouseSpeedPct.load(std::memory_order_relaxed); }
    void SetKvmScrollSpeedPct(uint32_t pct);
    uint32_t GetKvmScrollSpeedPct() const { return m_kvmScrollSpeedPct.load(std::memory_order_relaxed); }
    void SetEdgeKvmMode(EdgeKvmMode mode) { m_edgeKvmMode.store(static_cast<uint8_t>(mode), std::memory_order_relaxed); }
    EdgeKvmMode GetEdgeKvmMode() const { return static_cast<EdgeKvmMode>(m_edgeKvmMode.load(std::memory_order_relaxed)); }
    void SetKvmKeyboardMode(KvmKeyboardMode mode) { m_kvmKeyboardMode.store(static_cast<uint8_t>(mode), std::memory_order_relaxed); }
    KvmKeyboardMode GetKvmKeyboardMode() const { return static_cast<KvmKeyboardMode>(m_kvmKeyboardMode.load(std::memory_order_relaxed)); }
    void ForcePanicRelease();

    // Must be called from the thread that will pump messages & Present() for this window.
    bool Create(uint32_t monitorIndex,
                const RECT& targetMonitorRect,
                uint32_t sourceWidth,
                uint32_t sourceHeight,
                bool startFullscreen = true);

    void Destroy();

    // Hide-on-close semantics: WM_CLOSE hides window instead of ending session
    bool IsClosedByUser() const { return false; }
    bool IsHiddenByUser() const { return m_hiddenByUser.load(); }
    void ShowFromHidden();

    // Thread-safe accessors for decoupled recv+decode worker thread
    std::mutex& GpuMutex() { return m_gpuMutex; }
    uint64_t DeviceGeneration() const { return m_deviceGen.load(std::memory_order_acquire); }
    ID3D11Device* Device() const { return m_device.Get(); }
    ID3D11DeviceContext* Context() const { return m_context.Get(); }
    ID3D11Texture2D* FrameTexture() const { return m_frameTex.Get(); }
    ID3D11Texture2D* BackNv12Texture() const {
        const uint32_t writeIdx = 1u - m_nv12ReadIdx.load(std::memory_order_acquire);
        return m_nv12Tex[writeIdx].Get();
    }
    ID3D11Texture2D* Nv12Texture() const { return BackNv12Texture(); }
    bool HasNv12Pipeline() const {
        return m_psNv12 != nullptr &&
               m_nv12Tex[0] != nullptr && m_nv12Tex[1] != nullptr &&
               m_nv12YSrv[0] != nullptr && m_nv12YSrv[1] != nullptr &&
               m_nv12UvSrv[0] != nullptr && m_nv12UvSrv[1] != nullptr;
    }
    bool IsNv1210Bit() const { return m_nv12Is10Bit; }
    bool EnsureFrameTexture(uint32_t width, uint32_t height, bool is10Bit = false);

    void QueueCpuFrame(const uint8_t* bgra,
                       uint32_t strideBytes,
                       uint32_t width,
                       uint32_t height,
                       uint32_t dirtyX = 0,
                       uint32_t dirtyY = 0,
                       uint32_t dirtyW = 0,
                       uint32_t dirtyH = 0);
    void QueueCursorUpdate(bool visible,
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
                           size_t shapeDataSize);
    void MarkGpuFrameUpdated(bool isNv12 = false);
    void SwapNv12BuffersAndMarkUpdated();

    // Legacy direct calls (Render-thread only)
    void UploadCpuBgra(const uint8_t* bgra,
                       uint32_t strideBytes,
                       uint32_t width,
                       uint32_t height,
                       uint32_t dirtyX = 0,
                       uint32_t dirtyY = 0,
                       uint32_t dirtyW = 0,
                       uint32_t dirtyH = 0);
    void UpdateCursor(bool visible,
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
                      size_t shapeDataSize);

    static bool QueryMonitorHdrInfo(HMONITOR hMon, MonitorHdrInfo& out);

    void SetColorConfig(const MonitorColorConfig& cfg);
    MonitorColorConfig GetColorConfig() const { return m_colorConfig; }
    bool IsHdrSwapChain() const { return m_hdrSwapChain; }
    bool IsMonitorHdr() const { return m_monitorIsHdr; }
    float OsSdrWhiteScale() const { return m_osSdrWhiteScale; }

    void SetSmoothVSync(bool enabled);
    bool IsSmoothVSync() const { return m_smoothVSync.load(std::memory_order_relaxed); }

    void SetHudStats(double fps, double mbps, double latencyMs, const std::wstring& codecLabel);
    void SetHudVisible(bool visible);
    bool IsHudVisible() const { return m_hudVisible.load(std::memory_order_relaxed); }
    void SetHudAutoHide(bool autoHide);
    bool IsHudAutoHide() const { return m_hudAutoHide.load(std::memory_order_relaxed); }
    void SetHudAudioMuted(bool muted) { m_hudAudioMuted.store(muted, std::memory_order_relaxed); m_needRepaint.store(true); SignalWake(); }
    void SetHudAudioVolumePct(uint32_t pct);
    uint32_t GetHudAudioVolumePct() const { return m_hudAudioVolumePct.load(std::memory_order_relaxed); }
    void SetHudNetworkQuality(uint8_t quality);
    void SetHudProfileLabel(const std::wstring& profileLabel);
    void SetHudEncrypted(bool encrypted);
    void SetHotkeys(const ReceiverHotkeys& hk);
    void SetTransferToast(bool active, const std::wstring& fileName, int pct, double speedMBps);
    void NotifyOleDragState(bool active);
    void NotifyOleDropFiles(const std::vector<std::wstring>& files);

    void ToggleFullscreen();
    void SetFullscreen(bool fullscreen);
    void PumpMessages();
    void Present();
    bool ConsumeDeviceLost();
    bool RecreateDeviceAndResources();

    bool NeedsRepaint() const { return m_needRepaint.load(); }
    void ClearRepaint() { m_needRepaint = false; }
    bool ConsumePendingWork() { return m_hasPendingWork.exchange(false); }
    void SignalWake();
    HANDLE WakeHandle() const { return m_wakeEvent; }

    uint32_t MonitorIndex() const { return m_monitorIndex; }
    uint32_t SourceWidth() const { return m_srcWidth; }
    uint32_t SourceHeight() const { return m_srcHeight; }
    uint32_t WindowWidth() const { return m_winWidth; }
    uint32_t WindowHeight() const { return m_winHeight; }
    HWND Hwnd() const { return m_hwnd; }

    // Callback-friendly handle for WndProc
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

private:
    struct PendingCpuFrame {
        bool dirty = false;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t stride = 0;
        uint32_t dirtyX = 0;
        uint32_t dirtyY = 0;
        uint32_t dirtyW = 0;
        uint32_t dirtyH = 0;
        std::vector<uint8_t> bgra;
    };

    struct PendingCursorUpdate {
        bool posDirty = false;
        bool visible = false;
        int32_t x = 0;
        int32_t y = 0;
        bool shapeDirty = false;
        uint8_t shapeType = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t pitch = 0;
        uint32_t hotX = 0;
        uint32_t hotY = 0;
        std::vector<uint8_t> shapeData;
    };

    bool CreateDeviceAndShaders();
    void CreateDefaultCursorTexture();
    bool CreateSwapChain(uint32_t w, uint32_t h);
    void RebuildSwapChainIfNeeded();
    void ResizeSwapChain(uint32_t w, uint32_t h);
    void UpdateTitle();
    void SetKvmCapture(bool captured);
    void ReleaseRemoteModifiers(bool force = false);
    void ExecutePanicReleaseOnWindowThread();
    void UpdateCursorClip();
    void FlushRelativeMouseMove();
    void WarpSurfaceCursorToClientPoint(int32_t clientX, int32_t clientY);
    void EmitMouseEvent(uint8_t action, int32_t clientX, int32_t clientY, int32_t wheelDelta = 0);
    void UpdateCursorTexture(uint8_t shapeType,
                             uint32_t width,
                             uint32_t height,
                             uint32_t pitch,
                             const uint8_t* data,
                             size_t dataSize);
    void UpdateHudTextureIfNeeded();
    void UpdateDragOverlayTextureIfNeeded();
    void UpdateToastTextureIfNeeded();
    uint32_t HudVolumeFromX(int mx) const;

    uint32_t m_monitorIndex = 0;
    RECT m_targetRect{};
    uint32_t m_srcWidth = 0;
    uint32_t m_srcHeight = 0;
    uint32_t m_winWidth = 1280;
    uint32_t m_winHeight = 720;
    bool m_fullscreen = true;
    std::atomic<bool> m_hiddenByUser{false};
    std::atomic<bool> m_needRepaint{false};
    std::atomic<bool> m_hasPendingWork{false};
    std::atomic<bool> m_deviceLost{false};
    std::atomic<bool> m_frameIsNv12{false};
    bool m_kvmEnabled = true;
    bool m_kvmCaptured = false;
    bool m_escReleasedCapture = false;
    bool m_suppressEscUp = false;
    uint8_t m_suppressKeyUpMask = 0;
    uint32_t m_suppressKeyUpVk = 0;
    std::atomic<uint32_t> m_kvmMouseSpeedPct{150};
    std::atomic<uint32_t> m_kvmScrollSpeedPct{200};
    std::atomic<uint8_t> m_edgeKvmMode{0};
    std::atomic<uint8_t> m_kvmKeyboardMode{static_cast<uint8_t>(KvmKeyboardMode::ScancodeLaptop)};
    std::unordered_map<uint32_t, uint16_t> m_unicodeDownMap;
    int32_t m_edgeOvershootPx = 0;
    uint64_t m_edgePushStartTick = 0;
    uint64_t m_edgeReleaseTick = 0;
    int32_t m_pendingRelDx = 0;
    int32_t m_pendingRelDy = 0;
    double m_relAccumX = 0.0;
    double m_relAccumY = 0.0;
    double m_wheelAccumV = 0.0;
    double m_wheelAccumH = 0.0;
    uint64_t m_lastMouseFlushQpc = 0;
    bool m_hasLastAbsRaw = false;
    LONG m_lastAbsRawX = 0;
    LONG m_lastAbsRawY = 0;

    HMONITOR m_currentMonitor = nullptr;
    bool m_monitorIsHdr = false;
    float m_osSdrWhiteScale = 1.0f;
    bool m_hdrSwapChain = false;
    bool m_needSwapChainRebuild = false;
    bool m_allowTearing = false;
    bool m_useTearingOnPresent = true;
    std::atomic<bool> m_smoothVSync{false};
    UINT m_swapChainFlags = 0;
    HANDLE m_frameLatencyWaitable = nullptr;
    HANDLE m_wakeEvent = nullptr;
    MonitorColorConfig m_colorConfig{};
    bool m_colorCbDirty = true;

    HWND m_hwnd = nullptr;

    mutable std::mutex m_gpuMutex;
    std::atomic<uint64_t> m_deviceGen{0};

    std::mutex m_cpuFrameMutex;
    PendingCpuFrame m_pendingCpuFrame;
    std::vector<uint8_t> m_cpuUploadScratch;

    std::mutex m_cursorMutex;
    PendingCursorUpdate m_pendingCursor;

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_rtv;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_ps;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_psNv12;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_sampler;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_alphaBlend;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_quadCb;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_colorCb;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_colorCbOverlay;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_frameTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_frameSrv;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_nv12Tex[2];
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_nv12YSrv[2];
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_nv12UvSrv[2];
    std::atomic<uint32_t> m_nv12ReadIdx{0};
    bool m_nv12Is10Bit = false;

    // Cursor overlay
    bool m_cursorVisible = false;
    int32_t m_cursorX = 0;
    int32_t m_cursorY = 0;
    uint32_t m_cursorW = 0;
    uint32_t m_cursorH = 0;
    uint32_t m_cursorHotX = 0;
    uint32_t m_cursorHotY = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_cursorTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_cursorSrv;

    // In-Stream Quick-HUD overlay (always-visible FPS/Latency/Bitrate + hover actions)
    static constexpr int kHudBtnCount = 10;
    static constexpr int kHudVolBarIdx = 5;
    struct HudStats {
        double fps = 0.0;
        double mbps = 0.0;
        double latencyMs = 0.0;
        std::wstring codecLabel;
    };
    std::mutex m_hudMutex;
    HudStats m_hudStats;
    std::atomic<bool> m_hudVisible{true};
    std::atomic<bool> m_hudAutoHide{false};
    std::atomic<bool> m_hudAudioMuted{false};
    std::atomic<uint32_t> m_hudAudioVolumePct{100};
    std::atomic<uint8_t> m_hudNetQuality{0};
    std::atomic<bool> m_hudEncrypted{false};
    std::wstring m_hudProfileLabel{L"Custom"};
    bool m_hudHovered = false;
    bool m_hudTopHover = false;
    bool m_hudDraggingVol = false;
    int m_hudHoverBtn = -1;
    RECT m_hudRect{};
    RECT m_hudBtnRects[kHudBtnCount]{};
    std::wstring m_hudLastKey;
    uint32_t m_hudTexW = 0;
    uint32_t m_hudTexH = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_hudTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_hudSrv;

    // OLE Drag & Drop + frosted drop overlay + bottom-right transfer toast
    IDropTarget* m_dropTarget = nullptr;
    std::atomic<bool> m_dragHoverActive{false};
    uint32_t m_dragOverlayW = 0;
    uint32_t m_dragOverlayH = 0;
    uint32_t m_dragOverlayDpi = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_dragOverlayTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_dragOverlaySrv;

    struct ToastState {
        bool active = false;
        std::wstring fileName;
        int pct = 0;
        double speedMBps = 0.0;
        uint64_t completedTick = 0;
    };
    std::mutex m_toastMutex;
    ToastState m_toast;
    std::wstring m_toastLastKey;
    uint32_t m_toastTexW = 0;
    uint32_t m_toastTexH = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_toastTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_toastSrv;

    mutable std::mutex m_hotkeysMutex;
    ReceiverHotkeys m_hotkeys;

    FileDropCallback m_fileDropCb;
    KvmMouseCallback m_kvmMouseCb;
    KvmKeyCallback m_kvmKeyCb;
    KvmToggleCallback m_kvmToggleCb;
    HudActionCallback m_hudActionCb;
};

} // namespace s2p
