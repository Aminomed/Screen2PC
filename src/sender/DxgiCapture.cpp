#include "DxgiCapture.h"
#include "../common/DisplayTopology.h"
#include "../common/Logger.h"
#include <algorithm>
#include <cstring>
#include <unordered_map>

#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")

namespace s2p {

using Microsoft::WRL::ComPtr;

namespace {

struct OutputFlags {
    bool isVirtual = false;
    bool isInternal = false;
};

std::unordered_map<std::wstring, OutputFlags> ClassifyActiveOutputs() {
    std::unordered_map<std::wstring, OutputFlags> flags;

    for (DWORD i = 0; ; ++i) {
        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesW(nullptr, i, &dd, 0)) break;
        if ((dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) == 0) continue;

        auto& entry = flags[dd.DeviceName];
        if (IsScreen2PCVirtualIdentifier(dd.DeviceString) ||
            IsScreen2PCVirtualIdentifier(dd.DeviceID)) {
            entry.isVirtual = true;
        }

        DISPLAY_DEVICEW mon{};
        mon.cb = sizeof(mon);
        if (EnumDisplayDevicesW(dd.DeviceName, 0, &mon, 0)) {
            if (IsScreen2PCVirtualIdentifier(mon.DeviceString) ||
                IsScreen2PCVirtualIdentifier(mon.DeviceID)) {
                entry.isVirtual = true;
            }
        }
    }

    UINT32 numPaths = 0;
    UINT32 numModes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &numPaths, &numModes) == ERROR_SUCCESS && numPaths > 0) {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(numPaths);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(numModes);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &numPaths, paths.data(), &numModes, modes.data(), nullptr) == ERROR_SUCCESS) {
            for (UINT32 i = 0; i < numPaths; ++i) {
                const auto& p = paths[i];
                DISPLAYCONFIG_SOURCE_DEVICE_NAME srcName{};
                srcName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
                srcName.header.size = sizeof(srcName);
                srcName.header.adapterId = p.sourceInfo.adapterId;
                srcName.header.id = p.sourceInfo.id;
                if (DisplayConfigGetDeviceInfo(&srcName.header) != ERROR_SUCCESS || !srcName.viewGdiDeviceName[0]) {
                    continue;
                }

                auto& entry = flags[srcName.viewGdiDeviceName];
                if (IsInternalOutputTechnology(static_cast<uint32_t>(p.targetInfo.outputTechnology))) {
                    entry.isInternal = true;
                }

                DISPLAYCONFIG_ADAPTER_NAME adapterName{};
                adapterName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
                adapterName.header.size = sizeof(adapterName);
                adapterName.header.adapterId = p.targetInfo.adapterId;
                if (DisplayConfigGetDeviceInfo(&adapterName.header) == ERROR_SUCCESS) {
                    if (IsScreen2PCVirtualIdentifier(adapterName.adapterDevicePath)) {
                        entry.isVirtual = true;
                    }
                }

                DISPLAYCONFIG_TARGET_DEVICE_NAME targetName{};
                targetName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
                targetName.header.size = sizeof(targetName);
                targetName.header.adapterId = p.targetInfo.adapterId;
                targetName.header.id = p.targetInfo.id;
                if (DisplayConfigGetDeviceInfo(&targetName.header) == ERROR_SUCCESS) {
                    if (IsScreen2PCVirtualIdentifier(targetName.monitorFriendlyDeviceName) ||
                        IsScreen2PCVirtualIdentifier(targetName.monitorDevicePath)) {
                        entry.isVirtual = true;
                    }
                }
            }
        }
    }

    return flags;
}

} // namespace

std::vector<DisplayOutputInfo> DxgiCapture::EnumerateOutputs() {
    std::vector<DisplayOutputInfo> list;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return list;

    const auto classified = ClassifyActiveOutputs();

    for (UINT a = 0; ; ++a) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(a, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 ad{};
        adapter->GetDesc1(&ad);

        for (UINT o = 0; ; ++o) {
            ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(o, &output) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC od{};
            output->GetDesc(&od);
            if (!od.AttachedToDesktop) continue;

            if (od.DesktopCoordinates.right <= od.DesktopCoordinates.left ||
                od.DesktopCoordinates.bottom <= od.DesktopCoordinates.top) {
                continue;
            }

            DisplayOutputInfo info{};
            info.adapterIndex = a;
            info.outputIndex = o;
            info.deviceName = od.DeviceName;
            info.desktopRect = od.DesktopCoordinates;
            info.width = static_cast<uint32_t>(od.DesktopCoordinates.right - od.DesktopCoordinates.left);
            info.height = static_cast<uint32_t>(od.DesktopCoordinates.bottom - od.DesktopCoordinates.top);
            info.isPrimary = (od.DesktopCoordinates.left == 0 && od.DesktopCoordinates.top == 0);
            info.adapterLuid = ad.AdapterLuid;
            if (auto it = classified.find(info.deviceName); it != classified.end()) {
                info.isVirtualDisplay = it->second.isVirtual;
                info.isInternalPanel = it->second.isInternal;
            }
            if (IsScreen2PCVirtualIdentifier(ad.Description)) {
                info.isVirtualDisplay = true;
            }
            list.push_back(info);
        }
    }
    return list;
}

DxgiCapture::~DxgiCapture() {
    Shutdown();
}

void DxgiCapture::Shutdown() {
    m_dupl.Reset();
    m_output1.Reset();
    m_stagingTex.Reset();
    m_frameTex.Reset();
    m_context.Reset();
    m_device.Reset();
    m_metaBuf.clear();
    m_width = 0;
    m_height = 0;
    m_desktopRect = RECT{};
    m_initialized = false;
    m_lastWin32Cursor = nullptr;
    m_lastWin32CursorPt = POINT{ -99999, -99999 };
    m_lastWin32Visible = false;
    m_usedWin32ShapeOverride = false;
}

bool DxgiCapture::Init(uint32_t adapterIndex, uint32_t outputIndex) {
    Shutdown();
    m_adapterIndex = adapterIndex;
    m_outputIndex = outputIndex;

    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return false;

    ComPtr<IDXGIAdapter1> adapter;
    hr = factory->EnumAdapters1(adapterIndex, &adapter);
    if (FAILED(hr)) return false;

    ComPtr<IDXGIOutput> output;
    hr = adapter->EnumOutputs(outputIndex, &output);
    if (FAILED(hr)) return false;

    DXGI_OUTPUT_DESC od{};
    output->GetDesc(&od);
    if (od.DesktopCoordinates.right <= od.DesktopCoordinates.left ||
        od.DesktopCoordinates.bottom <= od.DesktopCoordinates.top) {
        return false;
    }
    m_desktopRect = od.DesktopCoordinates;
    m_width = static_cast<uint32_t>(od.DesktopCoordinates.right - od.DesktopCoordinates.left);
    m_height = static_cast<uint32_t>(od.DesktopCoordinates.bottom - od.DesktopCoordinates.top);
    if (m_width == 0 || m_height == 0) return false;

    hr = output.As(&m_output1);
    if (FAILED(hr)) return false;

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    D3D_FEATURE_LEVEL fl{};
    hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
                           nullptr, 0, D3D11_SDK_VERSION, &m_device, &fl, &m_context);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               nullptr, 0, D3D11_SDK_VERSION, &m_device, &fl, &m_context);
        if (FAILED(hr)) {
            Logger::Instance().Error("DXGI_D3D", L"D3D11CreateDevice failed: " + FormatHr(hr));
            return false;
        }
    }

    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(m_device.As(&mt)) && mt) {
        mt->SetMultithreadProtected(TRUE);
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = m_width;
    td.Height = m_height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_frameTex))) {
        Shutdown();
        return false;
    }

    D3D11_TEXTURE2D_DESC st = td;
    st.Usage = D3D11_USAGE_STAGING;
    st.BindFlags = 0;
    st.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(m_device->CreateTexture2D(&st, nullptr, &m_stagingTex))) {
        Shutdown();
        return false;
    }

    if (!RecreateDuplication()) {
        Shutdown();
        return false;
    }

    m_initialized = true;
    return true;
}

bool DxgiCapture::RecreateDuplication() {
    m_dupl.Reset();
    if (!m_output1 || !m_device) return false;
    HRESULT hr = m_output1->DuplicateOutput(m_device.Get(), &m_dupl);
    if (FAILED(hr)) {
        Logger::Instance().Warn("DXGI_DUP", L"DuplicateOutput failed: " + FormatHr(hr));
        return false;
    }
    return true;
}

void DxgiCapture::PollWin32CursorFallback(CapturedCursor& outCursor) {
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci)) {
        return;
    }

    const bool insideOutput =
        (ci.ptScreenPos.x >= m_desktopRect.left && ci.ptScreenPos.x < m_desktopRect.right &&
         ci.ptScreenPos.y >= m_desktopRect.top  && ci.ptScreenPos.y < m_desktopRect.bottom);
    const bool winVisible = ((ci.flags & CURSOR_SHOWING) != 0) && (ci.hCursor != nullptr) && insideOutput;

    if (!winVisible) {
        if (m_lastWin32Visible) {
            m_lastWin32Visible = false;
            m_lastWin32Cursor = nullptr;
            outCursor.updated = true;
            outCursor.visible = false;
            outCursor.shapeChanged = false;
        }
        return;
    }

    const int32_t localX = ci.ptScreenPos.x - m_desktopRect.left;
    const int32_t localY = ci.ptScreenPos.y - m_desktopRect.top;
    const bool shapeNeedsExtract = (ci.hCursor != m_lastWin32Cursor) || !m_lastWin32Visible;
    const bool posChanged = (localX != m_lastWin32CursorPt.x || localY != m_lastWin32CursorPt.y);

    if (!shapeNeedsExtract && !posChanged) {
        return;
    }

    outCursor.updated = true;
    outCursor.visible = true;
    outCursor.x = localX;
    outCursor.y = localY;
    m_lastWin32CursorPt = POINT{ localX, localY };
    m_lastWin32Visible = true;

    if (!shapeNeedsExtract) {
        return;
    }

    ICONINFO ii{};
    uint32_t hotX = 0, hotY = 0;
    const uint32_t targetW = std::clamp<uint32_t>(m_lastDxgiCursorW, 16u, 64u);
    const uint32_t targetH = std::clamp<uint32_t>(m_lastDxgiCursorH, 16u, 64u);
    uint32_t rawW = targetW;
    uint32_t rawH = targetH;
    if (GetIconInfo(ci.hCursor, &ii)) {
        hotX = ii.xHotspot;
        hotY = ii.yHotspot;
        BITMAP bm{};
        if (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof(bm), &bm) == sizeof(bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
            rawW = static_cast<uint32_t>(std::clamp<LONG>(bm.bmWidth, 8, 256));
            rawH = static_cast<uint32_t>(std::clamp<LONG>(bm.bmHeight, 8, 256));
        } else if (ii.hbmMask && GetObjectW(ii.hbmMask, sizeof(bm), &bm) == sizeof(bm) && bm.bmWidth > 0 && bm.bmHeight >= 2) {
            rawW = static_cast<uint32_t>(std::clamp<LONG>(bm.bmWidth, 8, 256));
            rawH = static_cast<uint32_t>(std::clamp<LONG>(bm.bmHeight / 2, 8, 256));
        }
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
        if (ii.hbmMask)  DeleteObject(ii.hbmMask);
    }
    uint32_t curW = rawW;
    uint32_t curH = rawH;
    if (rawW > targetW && rawH > targetH) {
        hotX = (hotX * targetW) / rawW;
        hotY = (hotY * targetH) / rawH;
        curW = targetW;
        curH = targetH;
    }

    // Dual-pass DrawIconEx on Black (0,0,0) and White (255,255,255) DIBs:
    // extracts exact alpha AND converts XOR/inverted pixels (like Word/Editor I-Beam text cursors!)
    // into crisp dark strokes with a subtle white halo so they stay visible on dark AND light backgrounds!
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(curW);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(curH); // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC screenDc = GetDC(nullptr);
    HDC dcB = CreateCompatibleDC(screenDc);
    HDC dcW = CreateCompatibleDC(screenDc);
    void* bitsB = nullptr;
    void* bitsW = nullptr;
    HBITMAP dibB = CreateDIBSection(dcB, &bmi, DIB_RGB_COLORS, &bitsB, nullptr, 0);
    HBITMAP dibW = CreateDIBSection(dcW, &bmi, DIB_RGB_COLORS, &bitsW, nullptr, 0);

    if (dibB && dibW && bitsB && bitsW) {
        const size_t pxCount = static_cast<size_t>(curW) * curH;
        std::memset(bitsB, 0x00, pxCount * 4);
        std::memset(bitsW, 0xFF, pxCount * 4);

        HGDIOBJ obB = SelectObject(dcB, dibB);
        HGDIOBJ obW = SelectObject(dcW, dibW);
        DrawIconEx(dcB, 0, 0, ci.hCursor, static_cast<int>(curW), static_cast<int>(curH), 0, nullptr, DI_NORMAL);
        DrawIconEx(dcW, 0, 0, ci.hCursor, static_cast<int>(curW), static_cast<int>(curH), 0, nullptr, DI_NORMAL);
        GdiFlush();

        const auto* pB = static_cast<const uint8_t*>(bitsB);
        const auto* pW = static_cast<const uint8_t*>(bitsW);
        outCursor.shapeData.assign(pxCount * 4, 0);
        std::vector<uint8_t> xorMask(pxCount, 0);

        for (size_t i = 0; i < pxCount; ++i) {
            const int bB = pB[i * 4 + 0], gB = pB[i * 4 + 1], rB = pB[i * 4 + 2];
            const int bW = pW[i * 4 + 0], gW = pW[i * 4 + 1], rW = pW[i * 4 + 2];

            // Transparent pixel: black stays black AND white stays white
            if (rB == 0 && gB == 0 && bB == 0 && rW == 255 && gW == 255 && bW == 255) {
                continue;
            }
            // XOR / screen-inverted pixel (e.g. I-Beam text cursor!): black became white AND white became black
            if (rB >= 240 && gB >= 240 && bB >= 240 && rW <= 15 && gW <= 15 && bW <= 15) {
                xorMask[i] = 1;
                outCursor.shapeData[i * 4 + 0] = 20;
                outCursor.shapeData[i * 4 + 1] = 20;
                outCursor.shapeData[i * 4 + 2] = 20;
                outCursor.shapeData[i * 4 + 3] = 255;
                continue;
            }
            // Standard alpha-blended or opaque color pixel: alpha = 255 - (white - black)
            int diff = std::max({ rW - rB, gW - gB, bW - bB });
            int alpha = std::clamp(255 - diff, 1, 255);
            int r = std::clamp((rB * 255) / alpha, 0, 255);
            int g = std::clamp((gB * 255) / alpha, 0, 255);
            int b = std::clamp((bB * 255) / alpha, 0, 255);
            outCursor.shapeData[i * 4 + 0] = static_cast<uint8_t>(b);
            outCursor.shapeData[i * 4 + 1] = static_cast<uint8_t>(g);
            outCursor.shapeData[i * 4 + 2] = static_cast<uint8_t>(r);
            outCursor.shapeData[i * 4 + 3] = static_cast<uint8_t>(alpha);
        }

        // Add 1px high-contrast white halo around pure XOR pixels so I-beam is readable on dark editors too!
        for (uint32_t y = 0; y < curH; ++y) {
            for (uint32_t x = 0; x < curW; ++x) {
                const size_t idx = static_cast<size_t>(y) * curW + x;
                if (outCursor.shapeData[idx * 4 + 3] != 0) continue;
                bool touchesXor = false;
                for (int dy = -1; dy <= 1 && !touchesXor; ++dy) {
                    int ny = static_cast<int>(y) + dy;
                    if (ny < 0 || ny >= static_cast<int>(curH)) continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        int nx = static_cast<int>(x) + dx;
                        if (nx >= 0 && nx < static_cast<int>(curW) &&
                            xorMask[static_cast<size_t>(ny) * curW + nx]) {
                            touchesXor = true;
                            break;
                        }
                    }
                }
                if (touchesXor) {
                    outCursor.shapeData[idx * 4 + 0] = 255;
                    outCursor.shapeData[idx * 4 + 1] = 255;
                    outCursor.shapeData[idx * 4 + 2] = 255;
                    outCursor.shapeData[idx * 4 + 3] = 215;
                }
            }
        }

        outCursor.shapeChanged = true;
        outCursor.shapeType = 2; // DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR (straight BGRA32)
        outCursor.width = curW;
        outCursor.height = curH;
        outCursor.pitch = curW * 4;
        outCursor.hotX = std::min(hotX, curW - 1);
        outCursor.hotY = std::min(hotY, curH - 1);
        m_lastWin32Cursor = ci.hCursor;
        m_usedWin32ShapeOverride = true;

        SelectObject(dcB, obB);
        SelectObject(dcW, obW);
    }

    if (dibB) DeleteObject(dibB);
    if (dibW) DeleteObject(dibW);
    DeleteDC(dcB);
    DeleteDC(dcW);
    ReleaseDC(nullptr, screenDc);
}

bool DxgiCapture::AcquireFrame(uint32_t timeoutMs,
                               bool& outHasNewImage,
                               std::vector<DeltaRect>& outDirtyRects,
                               CapturedCursor& outCursor,
                               bool collectDirtyRects,
                               std::vector<DeltaMoveRect>* outMoveRects) {
    outHasNewImage = false;
    outDirtyRects.clear();
    if (outMoveRects) outMoveRects->clear();
    outCursor = CapturedCursor{};

    if (!m_initialized) return false;
    if (!m_dupl) {
        if (!RecreateDuplication()) {
            if (m_device && FAILED(m_device->GetDeviceRemovedReason())) {
                Logger::Instance().Warn("DXGI_DEV", L"D3D11 device lost during duplication recreate.");
                Shutdown();
                return false;
            }
            Sleep(50);
            return true; // transient
        }
    }

    DXGI_OUTDUPL_FRAME_INFO fi{};
    ComPtr<IDXGIResource> res;
    HRESULT hr = m_dupl->AcquireNextFrame(timeoutMs, &fi, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        if (!m_dxgiCursorVisible) {
            PollWin32CursorFallback(outCursor);
        }
        return true;
    }
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        Logger::Instance().Warn("DXGI_DEV", L"AcquireNextFrame device lost: " + FormatHr(hr));
        Shutdown();
        return false;
    }
    if (hr == DXGI_ERROR_ACCESS_LOST) {
        m_dupl.Reset();
        return true;
    }
    if (FAILED(hr)) {
        Logger::Instance().Warn("DXGI_ACQ", L"AcquireNextFrame failed: " + FormatHr(hr));
        if (m_device && FAILED(m_device->GetDeviceRemovedReason())) {
            Shutdown();
            return false;
        }
        m_dupl.Reset();
        return true;
    }

    if (fi.LastMouseUpdateTime.QuadPart != 0) {
        if (fi.PointerPosition.Visible != FALSE) {
            m_dxgiCursorVisible = true;
            outCursor.updated = true;
            outCursor.visible = true;
            outCursor.x = fi.PointerPosition.Position.x;
            outCursor.y = fi.PointerPosition.Position.y;
            m_lastWin32Visible = true;
            m_lastWin32CursorPt = POINT{ outCursor.x, outCursor.y };
            if (fi.PointerShapeBufferSize > 0 && fi.PointerShapeBufferSize <= 4 * 1024 * 1024) {
                outCursor.shapeData.resize(fi.PointerShapeBufferSize);
                UINT req = 0;
                DXGI_OUTDUPL_POINTER_SHAPE_INFO psi{};
                if (SUCCEEDED(m_dupl->GetFramePointerShape(fi.PointerShapeBufferSize, outCursor.shapeData.data(), &req, &psi)) &&
                    req <= outCursor.shapeData.size()) {
                    outCursor.shapeChanged = true;
                    outCursor.shapeType = psi.Type;
                    outCursor.width = psi.Width;
                    outCursor.height = psi.Height;
                    outCursor.pitch = psi.Pitch;
                    outCursor.hotX = psi.HotSpot.x;
                    outCursor.hotY = psi.HotSpot.y;
                    outCursor.shapeData.resize(req);
                    m_lastDxgiCursorW = std::clamp<uint32_t>(psi.Width, 16u, 128u);
                    const uint32_t visH = (psi.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME) ? (psi.Height / 2u) : psi.Height;
                    m_lastDxgiCursorH = std::clamp<uint32_t>(visH, 16u, 128u);
                    m_usedWin32ShapeOverride = false;
                    // Sync Win32 cursor handle so fallback doesn't redundantly re-send an identical shape
                    CURSORINFO ci{};
                    ci.cbSize = sizeof(ci);
                    if (GetCursorInfo(&ci)) m_lastWin32Cursor = ci.hCursor;
                } else {
                    outCursor.shapeData.clear();
                }
            } else if (m_usedWin32ShapeOverride) {
                // DXGI restored visibility without resending its cached arrow shape after a Win32 I-beam override:
                // extract the restored cursor shape once, then clear override and keep DXGI position authoritative.
                PollWin32CursorFallback(outCursor);
                outCursor.x = fi.PointerPosition.Position.x;
                outCursor.y = fi.PointerPosition.Position.y;
                m_usedWin32ShapeOverride = false;
            }
        } else {
            // DXGI explicitly says cursor is hidden (e.g. XOR I-beam on virtual display, or moved off monitor).
            m_dxgiCursorVisible = false;
            PollWin32CursorFallback(outCursor);
        }
    } else if (!m_dxgiCursorVisible) {
        // Only poll Win32 fallback on non-mouse frames when DXGI already had cursor hidden!
        PollWin32CursorFallback(outCursor);
    }

    if (fi.LastPresentTime.QuadPart != 0 && res) {
        ComPtr<ID3D11Texture2D> srcTex;
        if (SUCCEEDED(res.As(&srcTex))) {
            D3D11_TEXTURE2D_DESC sd{};
            srcTex->GetDesc(&sd);
            if (sd.Width != m_width || sd.Height != m_height || sd.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
                m_dupl->ReleaseFrame();
                Init(m_adapterIndex, m_outputIndex);
                return false;
            }
            m_context->CopyResource(m_frameTex.Get(), srcTex.Get());
            outHasNewImage = true;

            if (collectDirtyRects && fi.TotalMetadataBufferSize > 0) {
                if (m_metaBuf.size() < fi.TotalMetadataBufferSize) {
                    m_metaBuf.resize(fi.TotalMetadataBufferSize);
                }
                UINT moveBytes = 0;
                if (SUCCEEDED(m_dupl->GetFrameMoveRects(static_cast<UINT>(m_metaBuf.size()),
                                                        reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT*>(m_metaBuf.data()),
                                                        &moveBytes))) {
                    UINT moveCount = moveBytes / sizeof(DXGI_OUTDUPL_MOVE_RECT);
                    auto* moves = reinterpret_cast<const DXGI_OUTDUPL_MOVE_RECT*>(m_metaBuf.data());
                    for (UINT i = 0; i < moveCount; ++i) {
                        const RECT& d = moves[i].DestinationRect;
                        const POINT& sp = moves[i].SourcePoint;
                        LONG l = std::max<LONG>(0, d.left);
                        LONG t = std::max<LONG>(0, d.top);
                        LONG r = std::min<LONG>(static_cast<LONG>(m_width), d.right);
                        LONG b = std::min<LONG>(static_cast<LONG>(m_height), d.bottom);
                        if (r > l && b > t) {
                            uint32_t mw = static_cast<uint32_t>(r - l);
                            uint32_t mh = static_cast<uint32_t>(b - t);
                            LONG sx = sp.x + (l - d.left);
                            LONG sy = sp.y + (t - d.top);
                            if (outMoveRects &&
                                sx >= 0 && sy >= 0 &&
                                static_cast<uint32_t>(sx) + mw <= m_width &&
                                static_cast<uint32_t>(sy) + mh <= m_height) {
                                outMoveRects->push_back({
                                    static_cast<uint32_t>(sx),
                                    static_cast<uint32_t>(sy),
                                    static_cast<uint32_t>(l),
                                    static_cast<uint32_t>(t),
                                    mw,
                                    mh
                                });
                            } else {
                                outDirtyRects.push_back({
                                    static_cast<uint32_t>(l),
                                    static_cast<uint32_t>(t),
                                    mw,
                                    mh
                                });
                            }
                        }
                    }
                }
                UINT dirtyBytes = 0;
                if (SUCCEEDED(m_dupl->GetFrameDirtyRects(static_cast<UINT>(m_metaBuf.size()),
                                                         reinterpret_cast<RECT*>(m_metaBuf.data()),
                                                         &dirtyBytes))) {
                    UINT dirtyCount = dirtyBytes / sizeof(RECT);
                    auto* rects = reinterpret_cast<const RECT*>(m_metaBuf.data());
                    for (UINT i = 0; i < dirtyCount; ++i) {
                        const RECT& r = rects[i];
                        LONG l = std::max<LONG>(0, r.left);
                        LONG t = std::max<LONG>(0, r.top);
                        if (r.right > l && r.bottom > t) {
                            outDirtyRects.push_back({
                                static_cast<uint32_t>(l),
                                static_cast<uint32_t>(t),
                                static_cast<uint32_t>(r.right - l),
                                static_cast<uint32_t>(r.bottom - t)
                            });
                        }
                    }
                }
            }
        }
    }

    m_dupl->ReleaseFrame();
    return true;
}

bool DxgiCapture::CopyFrameToCpu(std::vector<uint8_t>& outBgra,
                                 uint32_t& outStrideBytes,
                                 const DeltaRect* dirtyBounds) {
    if (!m_initialized || !m_frameTex || !m_stagingTex) return false;
    outStrideBytes = m_width * 4;
    const size_t totalBytes = static_cast<size_t>(outStrideBytes) * m_height;
    const bool bufferAlreadySized = (outBgra.size() == totalBytes);

    uint32_t yStart = 0;
    uint32_t yEnd = m_height;
    uint32_t xStart = 0;
    uint32_t xEnd = m_width;

    if (dirtyBounds && bufferAlreadySized && dirtyBounds->w > 0 && dirtyBounds->h > 0) {
        xStart = std::min(dirtyBounds->x, m_width);
        yStart = std::min(dirtyBounds->y, m_height);
        xEnd = std::min(m_width, xStart + dirtyBounds->w);
        yEnd = std::min(m_height, yStart + dirtyBounds->h);
    }

    if (xStart < xEnd && yStart < yEnd && (xStart > 0 || yStart > 0 || xEnd < m_width || yEnd < m_height)) {
        D3D11_BOX box{};
        box.left = xStart;
        box.top = yStart;
        box.front = 0;
        box.right = xEnd;
        box.bottom = yEnd;
        box.back = 1;
        m_context->CopySubresourceRegion(m_stagingTex.Get(), 0, xStart, yStart, 0, m_frameTex.Get(), 0, &box);
    } else {
        xStart = 0;
        yStart = 0;
        xEnd = m_width;
        yEnd = m_height;
        m_context->CopyResource(m_stagingTex.Get(), m_frameTex.Get());
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_context->Map(m_stagingTex.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }
    if (mapped.RowPitch < outStrideBytes) {
        m_context->Unmap(m_stagingTex.Get(), 0);
        return false;
    }
    if (!bufferAlreadySized) {
        outBgra.resize(totalBytes);
    }
    const size_t copyBytes = static_cast<size_t>(xEnd - xStart) * 4;
    const size_t xOffBytes = static_cast<size_t>(xStart) * 4;
    for (uint32_t y = yStart; y < yEnd; ++y) {
        std::memcpy(outBgra.data() + static_cast<size_t>(y) * outStrideBytes + xOffBytes,
                    static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch + xOffBytes,
                    copyBytes);
    }
    m_context->Unmap(m_stagingTex.Get(), 0);
    return true;
}

bool DxgiCapture::CopyFrameToCpuRegions(std::vector<uint8_t>& outBgra,
                                        uint32_t& outStrideBytes,
                                        const std::vector<DeltaRect>& regions) {
    if (!m_initialized || !m_frameTex || !m_stagingTex) return false;
    outStrideBytes = m_width * 4;
    const size_t totalBytes = static_cast<size_t>(outStrideBytes) * m_height;
    if (regions.empty() || outBgra.size() != totalBytes) {
        return CopyFrameToCpu(outBgra, outStrideBytes, nullptr);
    }

    uint32_t minX = m_width, minY = m_height, maxX = 0, maxY = 0;
    uint64_t sumArea = 0;
    std::vector<DeltaRect> clipped;
    clipped.reserve(regions.size());
    for (const auto& r : regions) {
        uint32_t x0 = std::min(r.x, m_width);
        uint32_t y0 = std::min(r.y, m_height);
        uint32_t x1 = static_cast<uint32_t>(std::min<uint64_t>(static_cast<uint64_t>(r.x) + r.w, m_width));
        uint32_t y1 = static_cast<uint32_t>(std::min<uint64_t>(static_cast<uint64_t>(r.y) + r.h, m_height));
        if (x1 <= x0 || y1 <= y0) continue;
        uint32_t cw = x1 - x0;
        uint32_t ch = y1 - y0;
        clipped.push_back({x0, y0, cw, ch});
        minX = std::min(minX, x0);
        minY = std::min(minY, y0);
        maxX = std::max(maxX, x1);
        maxY = std::max(maxY, y1);
        sumArea += static_cast<uint64_t>(cw) * ch;
    }
    if (clipped.empty() || maxX <= minX || maxY <= minY) {
        return CopyFrameToCpu(outBgra, outStrideBytes, nullptr);
    }

    const uint64_t boundArea = static_cast<uint64_t>(maxX - minX) * (maxY - minY);
    if (clipped.size() == 1 || clipped.size() > 16 || sumArea * 2 >= boundArea) {
        DeltaRect bounds{ minX, minY, maxX - minX, maxY - minY };
        return CopyFrameToCpu(outBgra, outStrideBytes, &bounds);
    }

    for (const auto& r : clipped) {
        D3D11_BOX box{};
        box.left = r.x;
        box.top = r.y;
        box.front = 0;
        box.right = r.x + r.w;
        box.bottom = r.y + r.h;
        box.back = 1;
        m_context->CopySubresourceRegion(m_stagingTex.Get(), 0, r.x, r.y, 0, m_frameTex.Get(), 0, &box);
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_context->Map(m_stagingTex.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }
    if (mapped.RowPitch < outStrideBytes) {
        m_context->Unmap(m_stagingTex.Get(), 0);
        return false;
    }
    for (const auto& r : clipped) {
        const size_t copyBytes = static_cast<size_t>(r.w) * 4;
        const size_t xOffBytes = static_cast<size_t>(r.x) * 4;
        for (uint32_t y = r.y; y < r.y + r.h; ++y) {
            std::memcpy(outBgra.data() + static_cast<size_t>(y) * outStrideBytes + xOffBytes,
                        static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch + xOffBytes,
                        copyBytes);
        }
    }
    m_context->Unmap(m_stagingTex.Get(), 0);
    return true;
}

} // namespace s2p
