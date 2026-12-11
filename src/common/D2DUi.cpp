#include "D2DUi.h"
#include "UiTheme.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace s2p::d2d {

namespace {

inline D2D1_COLOR_F Rgba(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) {
    return D2D1::ColorF(static_cast<float>(r) / 255.0f,
                        static_cast<float>(g) / 255.0f,
                        static_cast<float>(b) / 255.0f,
                        a);
}

inline D2D1_RECT_F PadRect(const D2D1_RECT_F& r, float dx, float dy) {
    return D2D1::RectF(r.left + dx, r.top + dy, r.right - dx, r.bottom - dy);
}

inline bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

inline float RectW(const D2D1_RECT_F& r) { return std::max(0.0f, r.right - r.left); }
inline float RectH(const D2D1_RECT_F& r) { return std::max(0.0f, r.bottom - r.top); }

bool ReadClipboardTextW(std::wstring& out) {
    out.clear();
    if (!OpenClipboard(nullptr)) return false;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(h));
        if (ptr) {
            out.assign(ptr);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return !out.empty();
}

void WriteClipboardTextW(const std::wstring& text) {
    if (text.empty()) return;
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        void* dst = GlobalLock(hMem);
        if (dst) {
            std::memcpy(dst, text.c_str(), bytes);
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}

} // namespace

// ============================================================================
// D2DPalette
// ============================================================================

D2DPalette D2DPalette::Create(bool useDark, bool mica) {
    D2DPalette p{};
    p.dark = useDark;
    p.micaActive = mica;

    if (useDark) {
        p.bgClear       = mica ? Rgba(20, 22, 28, 0.36f) : Rgba(23, 25, 31, 1.0f);
        p.bgSidebar     = mica ? Rgba(24, 27, 34, 0.62f) : Rgba(27, 30, 38, 1.0f);
        p.bgCard        = mica ? Rgba(36, 40, 50, 0.78f) : Rgba(35, 39, 49, 1.0f);
        p.bgCardHover   = mica ? Rgba(48, 53, 66, 0.88f) : Rgba(46, 51, 64, 1.0f);
        p.bgInput       = mica ? Rgba(22, 25, 32, 0.86f) : Rgba(24, 27, 35, 1.0f);
        p.bgPill        = Rgba(255, 255, 255, 0.08f);
        p.bgPopup       = Rgba(32, 36, 46, 0.98f);

        p.border        = Rgba(255, 255, 255, 0.09f);
        p.borderStrong  = Rgba(255, 255, 255, 0.18f);

        p.textPrimary   = Rgba(243, 244, 246, 1.0f);
        p.textSecondary = Rgba(156, 163, 175, 1.0f);
        p.textOnAccent  = Rgba(255, 255, 255, 1.0f);

        p.accent        = Rgba(59, 130, 246, 1.0f);
        p.accentSoft    = Rgba(59, 130, 246, 0.22f);
        p.accentHover   = Rgba(79, 148, 252, 1.0f);
        p.danger        = Rgba(225, 55, 70, 1.0f);
        p.dangerHover   = Rgba(239, 68, 68, 1.0f);
        p.success       = Rgba(34, 197, 94, 1.0f);
        p.warning       = Rgba(245, 158, 11, 1.0f);
        p.neutralDot    = Rgba(148, 163, 184, 1.0f);
        p.sliderTrack   = Rgba(255, 255, 255, 0.16f);
    } else {
        p.bgClear       = mica ? Rgba(242, 245, 251, 0.38f) : Rgba(238, 242, 247, 1.0f);
        p.bgSidebar     = mica ? Rgba(244, 247, 252, 0.66f) : Rgba(233, 238, 246, 1.0f);
        p.bgCard        = mica ? Rgba(255, 255, 255, 0.84f) : Rgba(255, 255, 255, 1.0f);
        p.bgCardHover   = mica ? Rgba(255, 255, 255, 0.96f) : Rgba(246, 248, 252, 1.0f);
        p.bgInput       = Rgba(248, 250, 253, 0.96f);
        p.bgPill        = Rgba(15, 23, 42, 0.06f);
        p.bgPopup       = Rgba(255, 255, 255, 0.99f);

        p.border        = Rgba(15, 23, 42, 0.10f);
        p.borderStrong  = Rgba(15, 23, 42, 0.20f);

        p.textPrimary   = Rgba(17, 24, 39, 1.0f);
        p.textSecondary = Rgba(75, 85, 99, 1.0f);
        p.textOnAccent  = Rgba(255, 255, 255, 1.0f);

        p.accent        = Rgba(37, 99, 235, 1.0f);
        p.accentSoft    = Rgba(37, 99, 235, 0.13f);
        p.accentHover   = Rgba(59, 130, 246, 1.0f);
        p.danger        = Rgba(220, 38, 38, 1.0f);
        p.dangerHover   = Rgba(239, 68, 68, 1.0f);
        p.success       = Rgba(22, 163, 74, 1.0f);
        p.warning       = Rgba(217, 119, 6, 1.0f);
        p.neutralDot    = Rgba(100, 116, 139, 1.0f);
        p.sliderTrack   = Rgba(15, 23, 42, 0.16f);
    }

    return p;
}

// ============================================================================
// D2DWindowSurface
// ============================================================================

D2DWindowSurface::~D2DWindowSurface() {
    Shutdown();
}

bool D2DWindowSurface::EnsureFactoriesAndFonts() {
    if (!m_d2dFactory) {
        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
        if (FAILED(hr) || !m_d2dFactory) return false;
    }
    if (!m_dwFactory) {
        HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                         __uuidof(IDWriteFactory),
                                         reinterpret_cast<IUnknown**>(m_dwFactory.GetAddressOf()));
        if (FAILED(hr) || !m_dwFactory) return false;
    }

    auto makeFmt = [&](const wchar_t* family, float sizeDip, DWRITE_FONT_WEIGHT weight,
                       Microsoft::WRL::ComPtr<IDWriteTextFormat>& out) -> bool {
        if (out) return true;
        HRESULT hr = m_dwFactory->CreateTextFormat(family, nullptr, weight,
                                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                   sizeDip, L"", out.GetAddressOf());
        if (FAILED(hr) || !out) return false;
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(m_dwFactory->CreateEllipsisTrimmingSign(out.Get(), &ellipsis)) && ellipsis) {
            DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            out->SetTrimming(&trim, ellipsis.Get());
        }
        return true;
    };

    if (!makeFmt(L"Segoe UI", 16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtTitle)) return false;
    if (!makeFmt(L"Segoe UI", 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtHeading)) return false;
    if (!makeFmt(L"Segoe UI", 12.5f, DWRITE_FONT_WEIGHT_NORMAL, m_fmtBody)) return false;
    if (!m_fmtBodyWrap) {
        HRESULT hr = m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                   12.5f, L"", m_fmtBodyWrap.GetAddressOf());
        if (FAILED(hr) || !m_fmtBodyWrap) return false;
        m_fmtBodyWrap->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        m_fmtBodyWrap->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    }
    if (!makeFmt(L"Segoe UI", 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtBodyBold)) return false;
    if (!makeFmt(L"Segoe UI", 11.5f, DWRITE_FONT_WEIGHT_NORMAL, m_fmtCaption)) return false;
    if (!makeFmt(L"Segoe UI", 20.0f, DWRITE_FONT_WEIGHT_BOLD, m_fmtKpi)) return false;
    if (!makeFmt(L"Consolas", 12.0f, DWRITE_FONT_WEIGHT_NORMAL, m_fmtMono)) return false;

    if (!m_rt) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);
        HRESULT hr = m_d2dFactory->CreateDCRenderTarget(&props, m_rt.GetAddressOf());
        if (FAILED(hr) || !m_rt) return false;
        m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }

    if (!m_brush && m_rt) {
        HRESULT hr = m_rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), m_brush.GetAddressOf());
        if (FAILED(hr)) return false;
    }

    return true;
}

void D2DWindowSurface::ReleaseDib() {
    if (m_memDc) {
        if (m_oldBmp) {
            SelectObject(m_memDc, m_oldBmp);
            m_oldBmp = nullptr;
        }
        DeleteDC(m_memDc);
        m_memDc = nullptr;
    }
    if (m_dib) {
        DeleteObject(m_dib);
        m_dib = nullptr;
    }
    m_dibBits = nullptr;
    m_pxW = 0;
    m_pxH = 0;
}

bool D2DWindowSurface::EnsureTargetAndDib(int pxW, int pxH, UINT dpi) {
    if (!EnsureFactoriesAndFonts()) return false;
    if (pxW < 1) pxW = 1;
    if (pxH < 1) pxH = 1;

    if (m_memDc && m_dib && m_pxW == pxW && m_pxH == pxH) {
        return true;
    }

    ReleaseDib();

    HDC screenDc = GetDC(nullptr);
    m_memDc = CreateCompatibleDC(screenDc);
    if (!m_memDc) {
        if (screenDc) ReleaseDC(nullptr, screenDc);
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pxW;
    bmi.bmiHeader.biHeight = -pxH; // top-down DIB for D2D
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    m_dib = CreateDIBSection(m_memDc, &bmi, DIB_RGB_COLORS, &m_dibBits, nullptr, 0);
    if (screenDc) ReleaseDC(nullptr, screenDc);
    if (!m_dib || !m_dibBits) {
        ReleaseDib();
        return false;
    }

    m_oldBmp = SelectObject(m_memDc, m_dib);
    m_pxW = pxW;
    m_pxH = pxH;
    m_dpi = dpi ? dpi : 96;
    return true;
}

bool D2DWindowSurface::Init(HWND hwnd, bool useDark) {
    m_hwnd = hwnd;
    if (!EnsureFactoriesAndFonts()) return false;
    ApplyTheme(hwnd, useDark);
    return true;
}

void D2DWindowSurface::ApplyTheme(HWND hwnd, bool useDark) {
    m_hwnd = hwnd;
    m_dark = useDark;
    m_micaActive = s2p::ui::EnableMicaBackdrop(hwnd, useDark);
    m_pal = D2DPalette::Create(useDark, m_micaActive);
}

void D2DWindowSurface::Shutdown() {
    m_brush.Reset();
    m_rt.Reset();
    m_fmtTitle.Reset();
    m_fmtHeading.Reset();
    m_fmtBody.Reset();
    m_fmtBodyWrap.Reset();
    m_fmtBodyBold.Reset();
    m_fmtCaption.Reset();
    m_fmtKpi.Reset();
    m_fmtMono.Reset();
    m_dwFactory.Reset();
    m_d2dFactory.Reset();
    ReleaseDib();
    m_hwnd = nullptr;
}

bool D2DWindowSurface::BeginPaint(HWND hwnd, UINT dpi) {
    m_hwnd = hwnd;
    if (dpi < 72) dpi = 96;
    m_dpi = dpi;

    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = std::max<int>(1, rc.right - rc.left);
    int h = std::max<int>(1, rc.bottom - rc.top);

    if (!EnsureTargetAndDib(w, h, dpi)) return false;

    m_dipW = static_cast<float>(w) * 96.0f / static_cast<float>(dpi);
    m_dipH = static_cast<float>(h) * 96.0f / static_cast<float>(dpi);

    RECT bindRc{ 0, 0, w, h };
    if (FAILED(m_rt->BindDC(m_memDc, &bindRc))) {
        m_rt.Reset();
        m_brush.Reset();
        return false;
    }

    m_rt->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
    m_rt->BeginDraw();
    m_rt->Clear(m_pal.bgClear);
    return true;
}

void D2DWindowSurface::EndPaint(HDC targetDc) {
    if (!m_rt) return;
    HRESULT hr = m_rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        m_brush.Reset();
        m_rt.Reset();
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (targetDc && m_memDc && m_pxW > 0 && m_pxH > 0) {
        BitBlt(targetDc, 0, 0, m_pxW, m_pxH, m_memDc, 0, 0, SRCCOPY);
    }
}

ID2D1SolidColorBrush* D2DWindowSurface::Brush(const D2D1_COLOR_F& c) {
    if (!m_brush && m_rt) {
        m_rt->CreateSolidColorBrush(c, m_brush.GetAddressOf());
    }
    if (m_brush) {
        m_brush->SetColor(c);
    }
    return m_brush.Get();
}

// ============================================================================
// D2DUiContext
// ============================================================================

void D2DUiContext::BeginFrame() {
    m_hits.clear();
    m_focusedBuffer = nullptr;
}

void D2DUiContext::EndFrame(float contentHeightDip, float viewportHeightDip) {
    m_maxScrollY = std::max(0.0f, contentHeightDip - viewportHeightDip);
    if (m_scrollY > m_maxScrollY) m_scrollY = m_maxScrollY;
    if (m_scrollY < 0.0f) m_scrollY = 0.0f;
}

void D2DUiContext::SetFocusedInput(int id, std::wstring* boundString) {
    m_focusedInputId = id;
    m_focusedBuffer = boundString;
}

void D2DUiContext::RegisterEditableBuffer(int id, std::wstring* buf, size_t maxLen) {
    if (m_focusedInputId == id) {
        m_focusedBuffer = buf;
        m_focusedMaxLen = maxLen;
    }
}

void D2DUiContext::OpenDropdown(int id,
                                const D2D1_RECT_F& anchorRc,
                                const std::vector<std::wstring>& items,
                                int selectedIdx) {
    if (m_openDropdownId == id) {
        CloseDropdown();
        return;
    }
    m_openDropdownId = id;
    m_openDropdownAnchor = anchorRc;
    m_openDropdownItems = items;
    m_openDropdownSelected = selectedIdx;
}

void D2DUiContext::CloseDropdown() {
    m_openDropdownId = 0;
    m_openDropdownItems.clear();
    m_openDropdownSelected = -1;
}

void D2DUiContext::SetScrollY(float y) {
    m_scrollY = std::clamp(y, 0.0f, std::max(0.0f, m_maxScrollY));
}

const HitRegion* D2DUiContext::FindTopHit(float dipX, float dipY) const {
    for (auto it = m_hits.rbegin(); it != m_hits.rend(); ++it) {
        if (it->enabled && PtInRectF(it->rc, dipX, dipY)) {
            return &(*it);
        }
    }
    return nullptr;
}

float D2DUiContext::SliderValueFromX(const HitRegion& hr, float dipX) const {
    float w = std::max(1.0f, hr.rc.right - hr.rc.left);
    float frac = std::clamp((dipX - hr.rc.left) / w, 0.0f, 1.0f);
    return hr.minVal + frac * (hr.maxVal - hr.minVal);
}

UiInteractionResult D2DUiContext::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT dpi) {
    UiInteractionResult res{};
    if (dpi < 72) dpi = 96;
    const float scale = 96.0f / static_cast<float>(dpi);

    auto toDipX = [&](LPARAM l) -> float {
        return static_cast<float>(static_cast<int16_t>(LOWORD(l))) * scale;
    };
    auto toDipY = [&](LPARAM l) -> float {
        return static_cast<float>(static_cast<int16_t>(HIWORD(l))) * scale;
    };

    switch (msg) {
    case WM_MOUSEMOVE: {
        float x = toDipX(lp);
        float y = toDipY(lp);
        if (m_activeId != 0) {
            for (const auto& hr : m_hits) {
                if (hr.id == m_activeId && hr.kind == HitKind::Slider) {
                    res.handled = true;
                    res.needRepaint = true;
                    res.sliderId = hr.id;
                    res.sliderValue = SliderValueFromX(hr, x);
                    return res;
                }
            }
        }
        const HitRegion* hit = FindTopHit(x, y);
        int nextHot = hit ? hit->id : 0;
        int nextSub = hit ? hit->subIndex : 0;
        if (nextHot != m_hotId || nextSub != m_hotSub) {
            m_hotId = nextHot;
            m_hotSub = nextSub;
            res.needRepaint = true;
        }
        return res;
    }
    case WM_LBUTTONDOWN: {
        float x = toDipX(lp);
        float y = toDipY(lp);
        const HitRegion* hit = FindTopHit(x, y);

        if (m_openDropdownId != 0) {
            if (hit && hit->kind == HitKind::DropdownItem) {
                res.handled = true;
                res.needRepaint = true;
                res.dropdownId = m_openDropdownId;
                res.dropdownIndex = hit->subIndex;
                CloseDropdown();
                return res;
            }
            bool clickedSameAnchor = (hit && hit->kind == HitKind::Dropdown && hit->id == m_openDropdownId);
            CloseDropdown();
            res.handled = true;
            res.needRepaint = true;
            if (clickedSameAnchor) {
                return res;
            }
        }

        if (hit && hit->kind == HitKind::TextInput) {
            m_focusedInputId = hit->id;
            res.handled = true;
            res.needRepaint = true;
            SetFocus(hwnd);
            return res;
        }

        if (m_focusedInputId != 0 && (!hit || hit->id != m_focusedInputId)) {
            m_focusedInputId = 0;
            m_focusedBuffer = nullptr;
            res.needRepaint = true;
        }

        if (hit) {
            m_activeId = hit->id;
            m_activeSub = hit->subIndex;
            SetCapture(hwnd);
            res.handled = true;
            res.needRepaint = true;
            if (hit->kind == HitKind::Slider) {
                res.sliderId = hit->id;
                res.sliderValue = SliderValueFromX(*hit, x);
            }
        }
        return res;
    }
    case WM_LBUTTONUP: {
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        if (m_activeId != 0) {
            float x = toDipX(lp);
            float y = toDipY(lp);
            const HitRegion* hit = FindTopHit(x, y);
            bool wasSlider = false;
            for (const auto& hr : m_hits) {
                if (hr.id == m_activeId && hr.kind == HitKind::Slider) {
                    wasSlider = true;
                    break;
                }
            }
            if (!wasSlider && hit && hit->id == m_activeId && hit->subIndex == m_activeSub) {
                res.clickedId = m_activeId;
                res.clickedSubIndex = m_activeSub;
            }
            m_activeId = 0;
            m_activeSub = 0;
            res.handled = true;
            res.needRepaint = true;
        }
        return res;
    }
    case WM_MOUSEWHEEL: {
        if (m_openDropdownId != 0) {
            CloseDropdown();
        }
        if (m_maxScrollY > 0.0f) {
            short delta = static_cast<short>(HIWORD(wp));
            float step = -(static_cast<float>(delta) / 120.0f) * 38.0f;
            float prev = m_scrollY;
            SetScrollY(m_scrollY + step);
            if (std::abs(m_scrollY - prev) > 0.1f) {
                res.handled = true;
                res.needRepaint = true;
            }
        }
        return res;
    }
    case WM_KEYDOWN: {
        if (m_focusedInputId != 0 && m_focusedBuffer) {
            if (wp == VK_RETURN) {
                res.handled = true;
                res.needRepaint = true;
                res.textSubmittedId = m_focusedInputId;
                m_focusedInputId = 0;
                return res;
            }
            if (wp == VK_ESCAPE) {
                m_focusedInputId = 0;
                m_focusedBuffer = nullptr;
                res.handled = true;
                res.needRepaint = true;
                return res;
            }
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (ctrl && wp == 'V') {
                std::wstring clip;
                if (ReadClipboardTextW(clip)) {
                    for (wchar_t ch : clip) {
                        if (ch >= 32 && m_focusedBuffer->size() < m_focusedMaxLen) {
                            m_focusedBuffer->push_back(ch);
                        }
                    }
                    res.handled = true;
                    res.needRepaint = true;
                    res.textChangedId = m_focusedInputId;
                }
                return res;
            }
            if (ctrl && wp == 'C') {
                WriteClipboardTextW(*m_focusedBuffer);
                res.handled = true;
                return res;
            }
        }
        break;
    }
    case WM_CHAR: {
        if (m_focusedInputId != 0 && m_focusedBuffer) {
            wchar_t ch = static_cast<wchar_t>(wp);
            if (ch == L'\b') {
                if (!m_focusedBuffer->empty()) {
                    m_focusedBuffer->pop_back();
                    res.textChangedId = m_focusedInputId;
                }
                res.handled = true;
                res.needRepaint = true;
                return res;
            }
            if (ch >= 32 && ch != 127) {
                if (m_focusedBuffer->size() < m_focusedMaxLen) {
                    m_focusedBuffer->push_back(ch);
                    res.textChangedId = m_focusedInputId;
                }
                res.handled = true;
                res.needRepaint = true;
                return res;
            }
        }
        break;
    }
    default:
        break;
    }

    return res;
}

// ============================================================================
// Widget Drawing Primitives
// ============================================================================

void D2DUiContext::DrawTextBox(D2DWindowSurface& s,
                            const std::wstring& text,
                            const D2D1_RECT_F& rc,
                            IDWriteTextFormat* fmt,
                            const D2D1_COLOR_F& col,
                            DWRITE_TEXT_ALIGNMENT align,
                            DWRITE_PARAGRAPH_ALIGNMENT valign,
                            bool /*ellipsis*/) {
    auto* rt = s.RenderTarget();
    auto* br = s.Brush(col);
    if (!rt || !fmt || !br || text.empty()) return;
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(valign);
    rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, rc, br,
                 D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void D2DUiContext::DrawIcon(D2DWindowSurface& s, IconKind kind, const D2D1_RECT_F& rc, const D2D1_COLOR_F& col) {
    auto* rt = s.RenderTarget();
    auto* br = s.Brush(col);
    if (!rt || !br || kind == IconKind::None) return;

    const float x = rc.left;
    const float y = rc.top;
    const float w = RectW(rc);
    const float h = RectH(rc);
    auto pt = [&](float nx, float ny) -> D2D1_POINT_2F {
        return D2D1::Point2F(x + nx * w, y + ny * h);
    };
    auto rct = [&](float nx1, float ny1, float nx2, float ny2) -> D2D1_RECT_F {
        return D2D1::RectF(x + nx1 * w, y + ny1 * h, x + nx2 * w, y + ny2 * h);
    };
    const float sw = std::max(1.2f, w * 0.085f);

    switch (kind) {
    case IconKind::AppLogo: {
        s.Brush(Rgba(59, 130, 246, 0.35f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(rct(0.08f, 0.14f, 0.68f, 0.64f), 2.5f, 2.5f), br);
        s.Brush(Rgba(96, 165, 250, 0.95f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.08f, 0.14f, 0.68f, 0.64f), 2.5f, 2.5f), br, 1.4f);
        s.Brush(Rgba(59, 130, 246, 0.90f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(rct(0.32f, 0.36f, 0.92f, 0.86f), 2.5f, 2.5f), br);
        s.Brush(Rgba(147, 197, 253, 1.0f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.32f, 0.36f, 0.92f, 0.86f), 2.5f, 2.5f), br, 1.4f);
        break;
    }
    case IconKind::Dashboard: {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.12f, 0.12f, 0.45f, 0.45f), 1.5f, 1.5f), br, sw);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.55f, 0.12f, 0.88f, 0.36f), 1.5f, 1.5f), br, sw);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.55f, 0.46f, 0.88f, 0.88f), 1.5f, 1.5f), br, sw);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.12f, 0.55f, 0.45f, 0.88f), 1.5f, 1.5f), br, sw);
        break;
    }
    case IconKind::Monitors: {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.08f, 0.16f, 0.68f, 0.62f), 1.8f, 1.8f), br, sw);
        rt->DrawLine(pt(0.38f, 0.62f), pt(0.38f, 0.80f), br, sw);
        rt->DrawLine(pt(0.24f, 0.80f), pt(0.52f, 0.80f), br, sw);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.68f, 0.34f, 0.92f, 0.82f), 1.4f, 1.4f), br, sw);
        break;
    }
    case IconKind::Transfer: {
        rt->DrawLine(pt(0.30f, 0.20f), pt(0.30f, 0.72f), br, sw);
        rt->DrawLine(pt(0.18f, 0.34f), pt(0.30f, 0.20f), br, sw);
        rt->DrawLine(pt(0.42f, 0.34f), pt(0.30f, 0.20f), br, sw);
        rt->DrawLine(pt(0.70f, 0.28f), pt(0.70f, 0.80f), br, sw);
        rt->DrawLine(pt(0.58f, 0.66f), pt(0.70f, 0.80f), br, sw);
        rt->DrawLine(pt(0.82f, 0.66f), pt(0.70f, 0.80f), br, sw);
        break;
    }
    case IconKind::Settings: {
        rt->DrawEllipse(D2D1::Ellipse(pt(0.50f, 0.50f), w * 0.16f, h * 0.16f), br, sw);
        rt->DrawEllipse(D2D1::Ellipse(pt(0.50f, 0.50f), w * 0.34f, h * 0.34f), br, sw);
        rt->DrawLine(pt(0.50f, 0.08f), pt(0.50f, 0.18f), br, sw);
        rt->DrawLine(pt(0.50f, 0.82f), pt(0.50f, 0.92f), br, sw);
        rt->DrawLine(pt(0.08f, 0.50f), pt(0.18f, 0.50f), br, sw);
        rt->DrawLine(pt(0.82f, 0.50f), pt(0.92f, 0.50f), br, sw);
        break;
    }
    case IconKind::Diagnostics: {
        rt->DrawLine(pt(0.10f, 0.52f), pt(0.28f, 0.52f), br, sw);
        rt->DrawLine(pt(0.28f, 0.52f), pt(0.40f, 0.20f), br, sw);
        rt->DrawLine(pt(0.40f, 0.20f), pt(0.58f, 0.80f), br, sw);
        rt->DrawLine(pt(0.58f, 0.80f), pt(0.70f, 0.52f), br, sw);
        rt->DrawLine(pt(0.70f, 0.52f), pt(0.90f, 0.52f), br, sw);
        break;
    }
    case IconKind::Volume: {
        rt->DrawRectangle(rct(0.14f, 0.36f, 0.34f, 0.64f), br, sw);
        rt->DrawLine(pt(0.34f, 0.36f), pt(0.54f, 0.20f), br, sw);
        rt->DrawLine(pt(0.54f, 0.20f), pt(0.54f, 0.80f), br, sw);
        rt->DrawLine(pt(0.54f, 0.80f), pt(0.34f, 0.64f), br, sw);
        rt->DrawLine(pt(0.68f, 0.36f), pt(0.74f, 0.50f), br, sw);
        rt->DrawLine(pt(0.74f, 0.50f), pt(0.68f, 0.64f), br, sw);
        rt->DrawLine(pt(0.82f, 0.26f), pt(0.89f, 0.50f), br, sw);
        rt->DrawLine(pt(0.89f, 0.50f), pt(0.82f, 0.74f), br, sw);
        break;
    }
    case IconKind::Mute: {
        rt->DrawRectangle(rct(0.14f, 0.36f, 0.34f, 0.64f), br, sw);
        rt->DrawLine(pt(0.34f, 0.36f), pt(0.54f, 0.20f), br, sw);
        rt->DrawLine(pt(0.54f, 0.20f), pt(0.54f, 0.80f), br, sw);
        rt->DrawLine(pt(0.54f, 0.80f), pt(0.34f, 0.64f), br, sw);
        rt->DrawLine(pt(0.68f, 0.36f), pt(0.88f, 0.64f), br, sw);
        rt->DrawLine(pt(0.88f, 0.36f), pt(0.68f, 0.64f), br, sw);
        break;
    }
    case IconKind::Bolt: {
        rt->DrawLine(pt(0.56f, 0.10f), pt(0.26f, 0.54f), br, sw);
        rt->DrawLine(pt(0.26f, 0.54f), pt(0.52f, 0.54f), br, sw);
        rt->DrawLine(pt(0.52f, 0.54f), pt(0.44f, 0.90f), br, sw);
        rt->DrawLine(pt(0.44f, 0.90f), pt(0.74f, 0.46f), br, sw);
        rt->DrawLine(pt(0.74f, 0.46f), pt(0.48f, 0.46f), br, sw);
        rt->DrawLine(pt(0.48f, 0.46f), pt(0.56f, 0.10f), br, sw);
        break;
    }
    case IconKind::Upload: {
        rt->DrawLine(pt(0.50f, 0.16f), pt(0.50f, 0.64f), br, sw);
        rt->DrawLine(pt(0.30f, 0.36f), pt(0.50f, 0.16f), br, sw);
        rt->DrawLine(pt(0.70f, 0.36f), pt(0.50f, 0.16f), br, sw);
        rt->DrawLine(pt(0.18f, 0.66f), pt(0.18f, 0.84f), br, sw);
        rt->DrawLine(pt(0.18f, 0.84f), pt(0.82f, 0.84f), br, sw);
        rt->DrawLine(pt(0.82f, 0.84f), pt(0.82f, 0.66f), br, sw);
        break;
    }
    case IconKind::Download: {
        rt->DrawLine(pt(0.50f, 0.16f), pt(0.50f, 0.64f), br, sw);
        rt->DrawLine(pt(0.30f, 0.44f), pt(0.50f, 0.64f), br, sw);
        rt->DrawLine(pt(0.70f, 0.44f), pt(0.50f, 0.64f), br, sw);
        rt->DrawLine(pt(0.18f, 0.66f), pt(0.18f, 0.84f), br, sw);
        rt->DrawLine(pt(0.18f, 0.84f), pt(0.82f, 0.84f), br, sw);
        rt->DrawLine(pt(0.82f, 0.84f), pt(0.82f, 0.66f), br, sw);
        break;
    }
    case IconKind::Folder: {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.12f, 0.24f, 0.88f, 0.82f), 1.8f, 1.8f), br, sw);
        rt->DrawLine(pt(0.12f, 0.38f), pt(0.88f, 0.38f), br, sw);
        break;
    }
    case IconKind::Shield: {
        rt->DrawLine(pt(0.50f, 0.12f), pt(0.84f, 0.26f), br, sw);
        rt->DrawLine(pt(0.84f, 0.26f), pt(0.80f, 0.60f), br, sw);
        rt->DrawLine(pt(0.80f, 0.60f), pt(0.50f, 0.88f), br, sw);
        rt->DrawLine(pt(0.50f, 0.88f), pt(0.20f, 0.60f), br, sw);
        rt->DrawLine(pt(0.20f, 0.60f), pt(0.16f, 0.26f), br, sw);
        rt->DrawLine(pt(0.16f, 0.26f), pt(0.50f, 0.12f), br, sw);
        break;
    }
    case IconKind::Keyboard: {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.10f, 0.24f, 0.90f, 0.76f), 2.0f, 2.0f), br, sw);
        rt->DrawLine(pt(0.28f, 0.60f), pt(0.72f, 0.60f), br, sw);
        rt->DrawLine(pt(0.22f, 0.42f), pt(0.32f, 0.42f), br, sw);
        rt->DrawLine(pt(0.45f, 0.42f), pt(0.55f, 0.42f), br, sw);
        rt->DrawLine(pt(0.68f, 0.42f), pt(0.78f, 0.42f), br, sw);
        break;
    }
    case IconKind::Moon: {
        rt->DrawEllipse(D2D1::Ellipse(pt(0.50f, 0.50f), w * 0.32f, h * 0.32f), br, sw);
        rt->DrawEllipse(D2D1::Ellipse(pt(0.62f, 0.42f), w * 0.18f, h * 0.18f), br, sw);
        break;
    }
    case IconKind::Film: {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.12f, 0.16f, 0.88f, 0.84f), 2.0f, 2.0f), br, sw);
        rt->DrawLine(pt(0.30f, 0.16f), pt(0.30f, 0.84f), br, sw);
        rt->DrawLine(pt(0.70f, 0.16f), pt(0.70f, 0.84f), br, sw);
        rt->DrawLine(pt(0.12f, 0.50f), pt(0.88f, 0.50f), br, sw);
        break;
    }
    case IconKind::Briefcase: {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.12f, 0.32f, 0.88f, 0.84f), 2.0f, 2.0f), br, sw);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rct(0.36f, 0.16f, 0.64f, 0.32f), 1.5f, 1.5f), br, sw);
        break;
    }
    default:
        break;
    }
}

void D2DUiContext::DrawCard(D2DWindowSurface& s,
                            const D2D1_RECT_F& rc,
                            bool dashed,
                            bool hovered,
                            bool accentRing,
                            float radius) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, radius, radius);
    rt->FillRoundedRectangle(rr, s.Brush(hovered ? pal.bgCardHover : pal.bgCard));

    if (dashed) {
        Microsoft::WRL::ComPtr<ID2D1StrokeStyle> dashStyle;
        D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
            D2D1_LINE_JOIN_MITER, 10.0f, D2D1_DASH_STYLE_DASH, 0.0f);
        if (SUCCEEDED(s.Factory()->CreateStrokeStyle(&sp, nullptr, 0, dashStyle.GetAddressOf())) && dashStyle) {
            rt->DrawRoundedRectangle(rr, s.Brush(accentRing ? pal.accent : pal.borderStrong), 1.5f, dashStyle.Get());
            return;
        }
    }

    rt->DrawRoundedRectangle(rr,
                             s.Brush(accentRing ? pal.accent : (hovered ? pal.borderStrong : pal.border)),
                             accentRing ? 1.8f : 1.0f);
}

void D2DUiContext::DrawSidebarNavItem(D2DWindowSurface& s,
                                      int id,
                                      const D2D1_RECT_F& rc,
                                      IconKind ic,
                                      const std::wstring& label,
                                      bool active) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    const bool hovered = (m_hotId == id);
    if (active || hovered) {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 6.0f, 6.0f);
        rt->FillRoundedRectangle(rr, s.Brush(active ? pal.accentSoft : pal.bgPill));
    }

    if (active) {
        D2D1_ROUNDED_RECT bar = D2D1::RoundedRect(
            D2D1::RectF(rc.left, rc.top + 8.0f, rc.left + 3.0f, rc.bottom - 8.0f), 1.5f, 1.5f);
        rt->FillRoundedRectangle(bar, s.Brush(pal.accent));
    }

    D2D1_RECT_F icRc = D2D1::RectF(rc.left + 12.0f, rc.top + 9.0f, rc.left + 28.0f, rc.top + 25.0f);
    DrawIcon(s, ic, icRc, active ? pal.accent : pal.textSecondary);

    D2D1_RECT_F txtRc = D2D1::RectF(rc.left + 36.0f, rc.top, rc.right - 8.0f, rc.bottom);
    DrawTextBox(s, label, txtRc, active ? s.FontBodyBold() : s.FontBody(),
             active ? pal.textPrimary : (hovered ? pal.textPrimary : pal.textSecondary));

    AddHit({ id, 0, HitKind::TabItem, rc, 0.0f, 0.0f, true });
}

void D2DUiContext::DrawStatusDot(D2DWindowSurface& s, float cx, float cy, float radius, const D2D1_COLOR_F& col) {
    auto* rt = s.RenderTarget();
    if (!rt) return;
    D2D1_COLOR_F halo = col;
    halo.a = 0.25f;
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius + 3.0f, radius + 3.0f), s.Brush(halo));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), s.Brush(col));
}

void D2DUiContext::DrawPillBadge(D2DWindowSurface& s,
                                 const D2D1_RECT_F& rc,
                                 const std::wstring& text,
                                 const D2D1_COLOR_F& fg,
                                 const D2D1_COLOR_F& bg,
                                 bool withDot) {
    auto* rt = s.RenderTarget();
    if (!rt) return;
    float r = RectH(rc) * 0.5f;
    rt->FillRoundedRectangle(D2D1::RoundedRect(rc, r, r), s.Brush(bg));
    float leftPad = 8.0f;
    if (withDot) {
        float cy = (rc.top + rc.bottom) * 0.5f;
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rc.left + 10.0f, cy), 3.2f, 3.2f), s.Brush(fg));
        leftPad = 17.0f;
    }
    D2D1_RECT_F txtRc = D2D1::RectF(rc.left + leftPad, rc.top, rc.right - 8.0f, rc.bottom);
    DrawTextBox(s, text, txtRc, s.FontCaption(), fg,
             withDot ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_CENTER);
}

void D2DUiContext::DrawButton(D2DWindowSurface& s,
                              int id,
                              const D2D1_RECT_F& rc,
                              const std::wstring& label,
                              ButtonKind kind,
                              bool enabled,
                              IconKind ic,
                              int subIndex) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    const bool hovered = enabled && (m_hotId == id && m_hotSub == subIndex);
    const bool pressed = enabled && (m_activeId == id && m_activeSub == subIndex);

    D2D1_COLOR_F fill = pal.bgInput;
    D2D1_COLOR_F border = pal.borderStrong;
    D2D1_COLOR_F fg = pal.textPrimary;

    switch (kind) {
    case ButtonKind::Primary:
        fill = !enabled ? pal.bgPill : (pressed || hovered ? pal.accentHover : pal.accent);
        border = fill;
        fg = !enabled ? pal.textSecondary : pal.textOnAccent;
        break;
    case ButtonKind::Danger:
        fill = !enabled ? pal.bgPill : (pressed || hovered ? pal.dangerHover : pal.danger);
        border = fill;
        fg = !enabled ? pal.textSecondary : pal.textOnAccent;
        break;
    case ButtonKind::AccentSoft:
        fill = pal.accentSoft;
        border = pal.accent;
        fg = pal.accent;
        break;
    case ButtonKind::WarningSoft:
        fill = D2D1::ColorF(pal.warning.r, pal.warning.g, pal.warning.b, hovered ? 0.28f : 0.18f);
        border = pal.warning;
        fg = pal.warning;
        break;
    case ButtonKind::Ghost:
        fill = hovered ? pal.bgPill : D2D1::ColorF(0, 0, 0, 0);
        border = D2D1::ColorF(0, 0, 0, 0);
        fg = !enabled ? pal.textSecondary : pal.textPrimary;
        break;
    case ButtonKind::Secondary:
    default:
        fill = !enabled ? pal.bgPill : (hovered ? pal.bgCardHover : pal.bgInput);
        border = hovered ? pal.borderStrong : pal.border;
        fg = !enabled ? pal.textSecondary : pal.textPrimary;
        break;
    }

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 6.0f, 6.0f);
    if (fill.a > 0.0f) {
        rt->FillRoundedRectangle(rr, s.Brush(fill));
    }
    if (border.a > 0.0f) {
        rt->DrawRoundedRectangle(rr, s.Brush(border), 1.0f);
    }

    if (ic != IconKind::None) {
        float cy = (rc.top + rc.bottom) * 0.5f;
        D2D1_RECT_F icRc = D2D1::RectF(rc.left + 10.0f, cy - 7.0f, rc.left + 24.0f, cy + 7.0f);
        DrawIcon(s, ic, icRc, fg);
        D2D1_RECT_F txtRc = D2D1::RectF(rc.left + 28.0f, rc.top, rc.right - 8.0f, rc.bottom);
        DrawTextBox(s, label, txtRc, s.FontBodyBold(), fg, DWRITE_TEXT_ALIGNMENT_LEADING);
    } else {
        D2D1_RECT_F txtRc = PadRect(rc, 8.0f, 0.0f);
        DrawTextBox(s, label, txtRc, s.FontBodyBold(), fg, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    AddHit({ id, subIndex, HitKind::Button, rc, 0.0f, 0.0f, enabled });
}

void D2DUiContext::DrawToggleSwitch(D2DWindowSurface& s,
                                    int id,
                                    const D2D1_RECT_F& rc,
                                    const std::wstring& label,
                                    const std::wstring& sublabel,
                                    bool checked,
                                    bool enabled) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    const bool hovered = enabled && (m_hotId == id);
    if (hovered) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), s.Brush(pal.bgPill));
    }

    const float cy = (rc.top + rc.bottom) * 0.5f;
    const float trackW = 38.0f;
    const float trackH = 20.0f;
    D2D1_RECT_F trackRc = D2D1::RectF(rc.right - trackW - 4.0f, cy - trackH * 0.5f,
                                      rc.right - 4.0f, cy + trackH * 0.5f);

    D2D1_COLOR_F trackFill = !enabled ? pal.bgPill : (checked ? (hovered ? pal.accentHover : pal.accent) : pal.sliderTrack);
    rt->FillRoundedRectangle(D2D1::RoundedRect(trackRc, trackH * 0.5f, trackH * 0.5f), s.Brush(trackFill));
    if (!checked && enabled) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(trackRc, trackH * 0.5f, trackH * 0.5f), s.Brush(pal.borderStrong), 1.0f);
    }

    const float knobR = 6.5f;
    const float knobCx = checked ? (trackRc.right - 10.0f) : (trackRc.left + 10.0f);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCx, cy), knobR, knobR),
                    s.Brush(checked ? pal.textOnAccent : pal.textPrimary));

    D2D1_RECT_F textArea = D2D1::RectF(rc.left + 4.0f, rc.top, trackRc.left - 10.0f, rc.bottom);
    if (sublabel.empty()) {
        DrawTextBox(s, label, textArea, s.FontBody(), enabled ? pal.textPrimary : pal.textSecondary);
    } else {
        D2D1_RECT_F topRc{ textArea.left, textArea.top + 2.0f, textArea.right, cy + 1.0f };
        D2D1_RECT_F subRc{ textArea.left, cy + 1.0f, textArea.right, textArea.bottom - 2.0f };
        DrawTextBox(s, label, topRc, s.FontBodyBold(), enabled ? pal.textPrimary : pal.textSecondary,
                 DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        DrawTextBox(s, sublabel, subRc, s.FontCaption(), pal.textSecondary,
                 DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    AddHit({ id, 0, HitKind::Toggle, rc, 0.0f, 0.0f, enabled });
}

void D2DUiContext::DrawSegmentedSwitch(D2DWindowSurface& s,
                                       int id,
                                       const D2D1_RECT_F& rc,
                                       const std::wstring& leftLabel,
                                       const std::wstring& rightLabel,
                                       bool rightSelected,
                                       bool enabled) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 7.0f, 7.0f), s.Brush(pal.bgInput));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(rc, 7.0f, 7.0f), s.Brush(pal.borderStrong), 1.0f);

    const float midX = (rc.left + rc.right) * 0.5f;
    D2D1_RECT_F leftRc  = D2D1::RectF(rc.left + 2.0f, rc.top + 2.0f, midX - 1.0f, rc.bottom - 2.0f);
    D2D1_RECT_F rightRc = D2D1::RectF(midX + 1.0f, rc.top + 2.0f, rc.right - 2.0f, rc.bottom - 2.0f);

    D2D1_RECT_F activeRc = rightSelected ? rightRc : leftRc;
    rt->FillRoundedRectangle(D2D1::RoundedRect(activeRc, 5.0f, 5.0f),
                             s.Brush(enabled ? pal.accent : pal.borderStrong));

    DrawTextBox(s, leftLabel, leftRc, s.FontBodyBold(),
             !rightSelected ? pal.textOnAccent : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawTextBox(s, rightLabel, rightRc, s.FontBodyBold(),
             rightSelected ? pal.textOnAccent : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

    AddHit({ id, 0, HitKind::Segmented, leftRc, 0.0f, 0.0f, enabled });
    AddHit({ id, 1, HitKind::Segmented, rightRc, 0.0f, 0.0f, enabled });
}

void D2DUiContext::DrawSlider(D2DWindowSurface& s,
                              int id,
                              const D2D1_RECT_F& rc,
                              const std::wstring& label,
                              const std::wstring& valueText,
                              float value,
                              float minVal,
                              float maxVal,
                              bool enabled) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    const float cy = (rc.top + rc.bottom) * 0.5f;
    const float labelW = std::min(125.0f, RectW(rc) * 0.36f);
    const float valW = 52.0f;

    D2D1_RECT_F lblRc{ rc.left, rc.top, rc.left + labelW, rc.bottom };
    D2D1_RECT_F valRc{ rc.right - valW, rc.top, rc.right, rc.bottom };
    D2D1_RECT_F trackHitRc{ lblRc.right + 8.0f, rc.top, valRc.left - 8.0f, rc.bottom };

    DrawTextBox(s, label, lblRc, s.FontBody(), enabled ? pal.textPrimary : pal.textSecondary);
    DrawTextBox(s, valueText, valRc, s.FontMono(), pal.textSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);

    float span = std::max(0.0001f, maxVal - minVal);
    float frac = std::clamp((value - minVal) / span, 0.0f, 1.0f);

    D2D1_RECT_F trackBg{ trackHitRc.left, cy - 2.5f, trackHitRc.right, cy + 2.5f };
    float fillX = trackBg.left + frac * RectW(trackBg);
    D2D1_RECT_F trackFill{ trackBg.left, cy - 2.5f, fillX, cy + 2.5f };

    rt->FillRoundedRectangle(D2D1::RoundedRect(trackBg, 2.5f, 2.5f), s.Brush(pal.sliderTrack));
    if (RectW(trackFill) > 1.0f) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(trackFill, 2.5f, 2.5f),
                                 s.Brush(enabled ? pal.accent : pal.borderStrong));
    }

    const bool hovered = enabled && (m_hotId == id || m_activeId == id);
    float thumbR = hovered ? 7.5f : 6.5f;
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fillX, cy), thumbR, thumbR),
                    s.Brush(enabled ? pal.accent : pal.borderStrong));
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(fillX, cy), thumbR, thumbR),
                    s.Brush(pal.textOnAccent), 1.5f);

    AddHit({ id, 0, HitKind::Slider, trackHitRc, minVal, maxVal, enabled });
}

void D2DUiContext::DrawDropdown(D2DWindowSurface& s,
                                int id,
                                const D2D1_RECT_F& rc,
                                const std::wstring& currentLabel,
                                bool enabled) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    const bool open = (m_openDropdownId == id);
    const bool hovered = enabled && (m_hotId == id);

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 6.0f, 6.0f);
    rt->FillRoundedRectangle(rr, s.Brush(hovered ? pal.bgCardHover : pal.bgInput));
    rt->DrawRoundedRectangle(rr, s.Brush(open ? pal.accent : pal.borderStrong), open ? 1.5f : 1.0f);

    D2D1_RECT_F txtRc{ rc.left + 10.0f, rc.top, rc.right - 24.0f, rc.bottom };
    DrawTextBox(s, currentLabel, txtRc, s.FontBody(), enabled ? pal.textPrimary : pal.textSecondary);

    float cx = rc.right - 14.0f;
    float cy = (rc.top + rc.bottom) * 0.5f;
    auto* br = s.Brush(pal.textSecondary);
    rt->DrawLine(D2D1::Point2F(cx - 4.0f, cy - 2.0f), D2D1::Point2F(cx, cy + 2.5f), br, 1.5f);
    rt->DrawLine(D2D1::Point2F(cx, cy + 2.5f), D2D1::Point2F(cx + 4.0f, cy - 2.0f), br, 1.5f);

    AddHit({ id, 0, HitKind::Dropdown, rc, 0.0f, 0.0f, enabled });
}

void D2DUiContext::DrawTextBoxInput(D2DWindowSurface& s,
                                 int id,
                                 const D2D1_RECT_F& rc,
                                 std::wstring& text,
                                 const std::wstring& placeholder,
                                 bool mono,
                                 size_t maxLen) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    RegisterEditableBuffer(id, &text, maxLen);
    const bool focused = (m_focusedInputId == id);
    const bool hovered = (m_hotId == id);

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 6.0f, 6.0f);
    rt->FillRoundedRectangle(rr, s.Brush(pal.bgInput));
    rt->DrawRoundedRectangle(rr, s.Brush(focused ? pal.accent : (hovered ? pal.borderStrong : pal.border)),
                             focused ? 1.6f : 1.0f);

    IDWriteTextFormat* fmt = mono ? s.FontMono() : s.FontBody();
    D2D1_RECT_F txtRc{ rc.left + 10.0f, rc.top, rc.right - 10.0f, rc.bottom };
    if (text.empty() && !focused) {
        DrawTextBox(s, placeholder, txtRc, fmt, pal.textSecondary);
    } else if (!text.empty()) {
        DrawTextBox(s, text, txtRc, fmt, pal.textPrimary);
    }

    if (focused) {
        float caretX = txtRc.left;
        if (!text.empty() && s.DWriteFactory()) {
            Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
            if (SUCCEEDED(s.DWriteFactory()->CreateTextLayout(
                    text.c_str(), static_cast<UINT32>(text.size()),
                    fmt, RectW(txtRc), RectH(txtRc), layout.GetAddressOf())) && layout) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(layout->GetMetrics(&tm))) {
                    caretX = std::min(txtRc.right - 2.0f, txtRc.left + tm.widthIncludingTrailingWhitespace + 1.0f);
                }
            }
        }
        rt->DrawLine(D2D1::Point2F(caretX, rc.top + 6.0f),
                     D2D1::Point2F(caretX, rc.bottom - 6.0f),
                     s.Brush(pal.accent), 1.6f);
    }

    AddHit({ id, 0, HitKind::TextInput, rc, 0.0f, 0.0f, true });
}

void D2DUiContext::DrawSparkline(D2DWindowSurface& s,
                                 const D2D1_RECT_F& rc,
                                 const std::vector<float>& samples,
                                 float minVal,
                                 float maxVal,
                                 const D2D1_COLOR_F& strokeCol) {
    auto* rt = s.RenderTarget();
    auto* fac = s.Factory();
    if (!rt || !fac || samples.size() < 2) return;

    const float w = RectW(rc);
    const float h = RectH(rc);
    if (w < 8.0f || h < 6.0f) return;

    const float span = std::max(0.001f, maxVal - minVal);
    const float stepX = w / static_cast<float>(samples.size() - 1);

    auto ptAt = [&](size_t i) -> D2D1_POINT_2F {
        float norm = std::clamp((samples[i] - minVal) / span, 0.04f, 0.96f);
        return D2D1::Point2F(rc.left + static_cast<float>(i) * stepX,
                             rc.bottom - norm * (h - 4.0f) - 2.0f);
    };

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> lineGeo;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> fillGeo;
    if (FAILED(fac->CreatePathGeometry(lineGeo.GetAddressOf())) ||
        FAILED(fac->CreatePathGeometry(fillGeo.GetAddressOf()))) {
        return;
    }

    {
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(lineGeo->Open(&sink)) && sink) {
            sink->BeginFigure(ptAt(0), D2D1_FIGURE_BEGIN_HOLLOW);
            for (size_t i = 1; i < samples.size(); ++i) {
                sink->AddLine(ptAt(i));
            }
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
        }
    }
    {
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(fillGeo->Open(&sink)) && sink) {
            sink->BeginFigure(D2D1::Point2F(rc.left, rc.bottom), D2D1_FIGURE_BEGIN_FILLED);
            for (size_t i = 0; i < samples.size(); ++i) {
                sink->AddLine(ptAt(i));
            }
            sink->AddLine(D2D1::Point2F(rc.right, rc.bottom));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
    }

    D2D1_COLOR_F fillCol = strokeCol;
    fillCol.a = 0.18f;
    rt->FillGeometry(fillGeo.Get(), s.Brush(fillCol));
    rt->DrawGeometry(lineGeo.Get(), s.Brush(strokeCol), 1.8f);
}

void D2DUiContext::DrawProgressBar(D2DWindowSurface& s,
                                   const D2D1_RECT_F& rc,
                                   float fraction,
                                   const D2D1_COLOR_F& fillCol) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    float r = RectH(rc) * 0.5f;
    rt->FillRoundedRectangle(D2D1::RoundedRect(rc, r, r), s.Brush(pal.sliderTrack));
    float frac = std::clamp(fraction, 0.0f, 1.0f);
    if (frac > 0.005f) {
        D2D1_RECT_F fillRc{ rc.left, rc.top, rc.left + std::max(r * 2.0f, RectW(rc) * frac), rc.bottom };
        fillRc.right = std::min(fillRc.right, rc.right);
        rt->FillRoundedRectangle(D2D1::RoundedRect(fillRc, r, r), s.Brush(fillCol));
    }
}

void D2DUiContext::DrawMonitorCard(D2DWindowSurface& s,
                                   int id,
                                   int subIndex,
                                   const D2D1_RECT_F& rc,
                                   const D2D1_RECT_F& screenPreviewRc,
                                   const std::wstring& tag,
                                   const std::wstring& resText,
                                   const std::wstring& title,
                                   const std::wstring& statusText,
                                   bool streamActive,
                                   bool selectedRing) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    const bool hovered = (m_hotId == id && m_hotSub == subIndex);
    D2D1_COLOR_F screenFill = streamActive
        ? D2D1::ColorF(pal.accent.r, pal.accent.g, pal.accent.b, hovered ? 0.28f : 0.20f)
        : D2D1::ColorF(pal.bgCard.r, pal.bgCard.g, pal.bgCard.b, 0.55f);
    D2D1_COLOR_F screenBorder = selectedRing ? pal.warning : (streamActive ? pal.accent : pal.borderStrong);

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(screenPreviewRc, 8.0f, 8.0f);
    rt->FillRoundedRectangle(rr, s.Brush(screenFill));
    rt->DrawRoundedRectangle(rr, s.Brush(screenBorder), (selectedRing || streamActive) ? 2.0f : 1.0f);

    D2D1_RECT_F topLeft{ screenPreviewRc.left + 8.0f, screenPreviewRc.top + 6.0f, screenPreviewRc.right - 22.0f, screenPreviewRc.top + 24.0f };
    DrawTextBox(s, tag, topLeft, s.FontBodyBold(), pal.textPrimary);
    DrawStatusDot(s, screenPreviewRc.right - 12.0f, screenPreviewRc.top + 15.0f, 3.5f,
                  streamActive ? pal.success : pal.neutralDot);

    D2D1_RECT_F midRes{ screenPreviewRc.left + 8.0f, screenPreviewRc.bottom - 24.0f, screenPreviewRc.right - 8.0f, screenPreviewRc.bottom - 6.0f };
    DrawTextBox(s, resText, midRes, s.FontMono(), pal.textSecondary);

    D2D1_RECT_F lblRc{ rc.left, screenPreviewRc.bottom + 6.0f, rc.right, screenPreviewRc.bottom + 24.0f };
    D2D1_RECT_F stRc{ rc.left, screenPreviewRc.bottom + 23.0f, rc.right, rc.bottom };
    DrawTextBox(s, title, lblRc, s.FontBodyBold(), pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawTextBox(s, statusText, stRc, s.FontCaption(), pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

    AddHit({ id, subIndex, HitKind::MonitorCard, rc, 0.0f, 0.0f, true });
}

void D2DUiContext::DrawHotkeyRow(D2DWindowSurface& s,
                                 int id,
                                 const D2D1_RECT_F& rc,
                                 const std::wstring& label,
                                 const std::wstring& keyText,
                                 bool isRecording,
                                 bool isConflict) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    const float pillW = 148.0f;
    D2D1_RECT_F pillRc{ rc.right - pillW, rc.top + 3.0f, rc.right, rc.bottom - 3.0f };
    D2D1_RECT_F lblRc{ rc.left, rc.top, pillRc.left - 12.0f, rc.bottom };
    DrawTextBox(s, label, lblRc, s.FontBody(), pal.textPrimary);

    const bool hovered = (m_hotId == id);
    D2D1_COLOR_F fill = isRecording ? pal.accent
        : (isConflict ? D2D1::ColorF(pal.danger.r, pal.danger.g, pal.danger.b, 0.22f)
                      : (hovered ? pal.bgCardHover : pal.bgInput));
    D2D1_COLOR_F border = isRecording ? pal.accentHover : (isConflict ? pal.danger : pal.borderStrong);
    D2D1_COLOR_F fg = isRecording ? pal.textOnAccent : (isConflict ? pal.danger : pal.textPrimary);

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(pillRc, 6.0f, 6.0f);
    rt->FillRoundedRectangle(rr, s.Brush(fill));
    rt->DrawRoundedRectangle(rr, s.Brush(border), 1.2f);
    DrawTextBox(s, keyText, pillRc, s.FontMono(), fg, DWRITE_TEXT_ALIGNMENT_CENTER);

    AddHit({ id, 0, HitKind::HotkeyPill, pillRc, 0.0f, 0.0f, true });
}

void D2DUiContext::DrawOpenDropdownPopup(D2DWindowSurface& s) {
    if (m_openDropdownId == 0 || m_openDropdownItems.empty()) return;
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    const float itemH = 28.0f;
    const float popH = static_cast<float>(m_openDropdownItems.size()) * itemH + 8.0f;
    float top = m_openDropdownAnchor.bottom + 4.0f;
    if (top + popH > s.ViewportHeightDip() - 8.0f && m_openDropdownAnchor.top - popH - 4.0f >= 8.0f) {
        top = m_openDropdownAnchor.top - popH - 4.0f;
    }

    D2D1_RECT_F popRc{ m_openDropdownAnchor.left, top, m_openDropdownAnchor.right, top + popH };
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(popRc, 8.0f, 8.0f);
    rt->FillRoundedRectangle(rr, s.Brush(pal.bgPopup));
    rt->DrawRoundedRectangle(rr, s.Brush(pal.borderStrong), 1.2f);

    for (size_t i = 0; i < m_openDropdownItems.size(); ++i) {
        int idx = static_cast<int>(i);
        D2D1_RECT_F rowRc{ popRc.left + 4.0f, popRc.top + 4.0f + idx * itemH,
                           popRc.right - 4.0f, popRc.top + 4.0f + (idx + 1) * itemH };
        const bool isHov = (m_hotId == m_openDropdownId && m_hotSub == idx);
        const bool isSel = (idx == m_openDropdownSelected);
        if (isHov || isSel) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rowRc, 5.0f, 5.0f),
                                     s.Brush(isSel ? pal.accentSoft : pal.bgPill));
        }
        D2D1_RECT_F txtRc{ rowRc.left + 10.0f, rowRc.top, rowRc.right - 10.0f, rowRc.bottom };
        DrawTextBox(s, m_openDropdownItems[i], txtRc, isSel ? s.FontBodyBold() : s.FontBody(),
                 isSel ? pal.accent : pal.textPrimary);
        AddHit({ m_openDropdownId, idx, HitKind::DropdownItem, rowRc, 0.0f, 0.0f, true });
    }
}

void D2DUiContext::DrawScrollBar(D2DWindowSurface& s, const D2D1_RECT_F& viewportRc, float contentHeightDip) {
    float vpH = RectH(viewportRc);
    if (contentHeightDip <= vpH + 1.0f || vpH < 24.0f) return;
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    float thumbH = std::max(28.0f, vpH * (vpH / contentHeightDip));
    float maxScroll = contentHeightDip - vpH;
    float frac = (maxScroll > 0.0f) ? std::clamp(m_scrollY / maxScroll, 0.0f, 1.0f) : 0.0f;
    float thumbY = viewportRc.top + frac * (vpH - thumbH);

    D2D1_RECT_F sbRc{ viewportRc.right - 5.0f, thumbY + 2.0f, viewportRc.right - 1.0f, thumbY + thumbH - 2.0f };
    rt->FillRoundedRectangle(D2D1::RoundedRect(sbRc, 2.0f, 2.0f), s.Brush(pal.borderStrong));
}

void D2DUiContext::DrawToast(D2DWindowSurface& s, const std::wstring& msg, const D2D1_COLOR_F& dotCol) {
    if (msg.empty()) return;
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    float w = std::min(360.0f, s.ViewportWidthDip() - 32.0f);
    float h = 36.0f;
    D2D1_RECT_F rc{ s.ViewportWidthDip() - w - 16.0f, s.ViewportHeightDip() - h - 14.0f,
                    s.ViewportWidthDip() - 16.0f, s.ViewportHeightDip() - 14.0f };
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 8.0f, 8.0f);
    rt->FillRoundedRectangle(rr, s.Brush(pal.bgPopup));
    rt->DrawRoundedRectangle(rr, s.Brush(pal.borderStrong), 1.2f);
    DrawStatusDot(s, rc.left + 14.0f, (rc.top + rc.bottom) * 0.5f, 4.0f, dotCol);
    D2D1_RECT_F txtRc{ rc.left + 26.0f, rc.top, rc.right - 10.0f, rc.bottom };
    DrawTextBox(s, msg, txtRc, s.FontBody(), pal.textPrimary);
}

void D2DUiContext::DrawUpdateModal(D2DWindowSurface& s,
                                   const UpdateModalIds& ids,
                                   const UpdateModalData& data) {
    auto* rt = s.RenderTarget();
    const auto& pal = s.Palette();
    if (!rt) return;

    const float vpW = s.ViewportWidthDip();
    const float vpH = s.ViewportHeightDip();
    const bool en = data.english;

    // 1. Dimmed backdrop (blocks clicks to underlying window)
    AddHit({ ids.backdropId, 0, HitKind::ModalBackdrop,
             D2D1::RectF(0.0f, 0.0f, vpW, vpH), 0.0f, 0.0f, !data.isInstalling });
    rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, vpW, vpH),
                      s.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.58f)));

    // 2. Centered Win11 popup card
    const float mw = std::min(520.0f, vpW - 44.0f);
    const float mh = std::min(336.0f, vpH - 44.0f);
    const D2D1_RECT_F mrc{
        (vpW - mw) * 0.5f, (vpH - mh) * 0.5f,
        (vpW + mw) * 0.5f, (vpH + mh) * 0.5f
    };
    const D2D1_ROUNDED_RECT mrr = D2D1::RoundedRect(mrc, 14.0f, 14.0f);
    rt->FillRoundedRectangle(mrr, s.Brush(pal.bgPopup));
    rt->DrawRoundedRectangle(mrr, s.Brush(pal.borderStrong), 1.4f);

    // Top accent strip
    const D2D1_RECT_F stripRc{ mrc.left + 16.0f, mrc.top + 1.0f, mrc.right - 16.0f, mrc.top + 4.5f };
    rt->FillRoundedRectangle(D2D1::RoundedRect(stripRc, 2.0f, 2.0f), s.Brush(pal.accent));

    // 3. Header (download icon tile + title + subtitle + close X)
    const D2D1_RECT_F iconBox{ mrc.left + 20.0f, mrc.top + 20.0f, mrc.left + 60.0f, mrc.top + 60.0f };
    rt->FillRoundedRectangle(D2D1::RoundedRect(iconBox, 10.0f, 10.0f), s.Brush(pal.accentSoft));
    DrawIcon(s, IconKind::Download,
             D2D1::RectF(iconBox.left + 9.0f, iconBox.top + 9.0f, iconBox.right - 9.0f, iconBox.bottom - 9.0f),
             pal.accent);

    DrawTextBox(s, en ? L"Update Available" : L"Update verfügbar",
                D2D1::RectF(iconBox.right + 12.0f, mrc.top + 18.0f, mrc.right - 56.0f, mrc.top + 40.0f),
                s.FontTitle(), pal.textPrimary);
    if (!data.subtitle.empty()) {
        DrawTextBox(s, data.subtitle,
                    D2D1::RectF(iconBox.right + 12.0f, mrc.top + 40.0f, mrc.right - 56.0f, mrc.top + 60.0f),
                    s.FontCaption(), pal.textSecondary);
    }

    DrawButton(s, ids.closeId,
               D2D1::RectF(mrc.right - 46.0f, mrc.top + 18.0f, mrc.right - 16.0f, mrc.top + 46.0f),
               L"\x00D7", ButtonKind::Ghost, !data.isInstalling);

    // 4. Version comparison box
    const D2D1_RECT_F verRc{ mrc.left + 20.0f, mrc.top + 74.0f, mrc.right - 20.0f, mrc.top + 132.0f };
    DrawCard(s, verRc, false, false, false, 8.0f);

    const float verMidX = (verRc.left + verRc.right) * 0.5f;
    DrawTextBox(s, en ? L"Installed" : L"Installiert",
                D2D1::RectF(verRc.left + 14.0f, verRc.top + 8.0f, verMidX - 24.0f, verRc.top + 24.0f),
                s.FontCaption(), pal.textSecondary);
    DrawTextBox(s, L"v" + data.currentVersion,
                D2D1::RectF(verRc.left + 14.0f, verRc.top + 26.0f, verMidX - 24.0f, verRc.bottom - 8.0f),
                s.FontMono(), pal.textSecondary);

    DrawTextBox(s, L"\x2192",
                D2D1::RectF(verMidX - 20.0f, verRc.top + 8.0f, verMidX + 20.0f, verRc.bottom - 8.0f),
                s.FontHeading(), pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);

    const float newLeft = verMidX + 22.0f;
    DrawTextBox(s, en ? L"New Version" : L"Neue Version",
                D2D1::RectF(newLeft, verRc.top + 8.0f, verRc.right - 12.0f, verRc.top + 24.0f),
                s.FontCaption(), pal.textSecondary);
    std::wstring badgeTxt = L"v" + data.newVersion;
    if (!data.sizeText.empty()) {
        badgeTxt += L" · " + data.sizeText;
    }
    const D2D1_COLOR_F badgeBg = D2D1::ColorF(pal.success.r, pal.success.g, pal.success.b, 0.16f);
    DrawPillBadge(s, D2D1::RectF(newLeft, verRc.top + 27.0f, verRc.right - 14.0f, verRc.bottom - 9.0f),
                  badgeTxt, pal.success, badgeBg, true);

    // 5. Body / Installing Progress / Inline Error
    const D2D1_RECT_F bodyRc{ mrc.left + 20.0f, mrc.top + 146.0f, mrc.right - 20.0f, mrc.bottom - 64.0f };
    IDWriteTextFormat* wrapFmt = s.FontBodyWrap() ? s.FontBodyWrap() : s.FontBody();
    if (data.isInstalling) {
        DrawTextBox(s,
                    en ? L"Downloading and preparing update package...\nScreen2PC will restart automatically."
                       : L"Update-Paket wird heruntergeladen und vorbereitet...\nScreen2PC startet gleich automatisch neu.",
                    D2D1::RectF(bodyRc.left, bodyRc.top, bodyRc.right, bodyRc.top + 44.0f),
                    wrapFmt, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

        const uint64_t phase = (GetTickCount64() / 22ULL) % 100ULL;
        const float frac = 0.12f + 0.88f * (static_cast<float>(phase) / 100.0f);
        DrawProgressBar(s, D2D1::RectF(bodyRc.left, bodyRc.top + 54.0f, bodyRc.right, bodyRc.top + 62.0f),
                        frac, pal.accent);
    } else if (!data.errorText.empty()) {
        const D2D1_COLOR_F errBg = D2D1::ColorF(pal.danger.r, pal.danger.g, pal.danger.b, 0.14f);
        rt->FillRoundedRectangle(D2D1::RoundedRect(bodyRc, 8.0f, 8.0f), s.Brush(errBg));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(bodyRc, 8.0f, 8.0f), s.Brush(pal.danger), 1.0f);
        DrawTextBox(s, data.errorText,
                    D2D1::RectF(bodyRc.left + 12.0f, bodyRc.top + 10.0f, bodyRc.right - 12.0f, bodyRc.bottom - 10.0f),
                    wrapFmt, pal.danger, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    } else if (!data.bodyText.empty()) {
        DrawTextBox(s, data.bodyText, bodyRc, wrapFmt, pal.textSecondary,
                    DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }

    // 6. Footer action buttons
    const float footTop = mrc.bottom - 52.0f;
    const float footBot = mrc.bottom - 18.0f;
    const float skipW = 104.0f;
    DrawButton(s, ids.skipId,
               D2D1::RectF(mrc.left + 16.0f, footTop, mrc.left + 16.0f + skipW, footBot),
               en ? L"Skip" : L"Überspringen", ButtonKind::Ghost, !data.isInstalling);
    if (ids.githubId != 0) {
        DrawButton(s, ids.githubId,
                   D2D1::RectF(mrc.left + 16.0f + skipW + 4.0f, footTop, mrc.left + 16.0f + skipW + 72.0f, footBot),
                   L"GitHub", ButtonKind::Ghost, true);
    }

    const float installW = 148.0f;
    const float laterW = 84.0f;
    const float installLeft = mrc.right - 20.0f - installW;
    const float laterLeft = installLeft - 8.0f - laterW;
    DrawButton(s, ids.laterId,
               D2D1::RectF(laterLeft, footTop, laterLeft + laterW, footBot),
               en ? L"Later" : L"Später", ButtonKind::Secondary, !data.isInstalling);
    const std::wstring installLbl = data.errorText.empty()
        ? (en ? L"Install Now" : L"Jetzt installieren")
        : (en ? L"Retry" : L"Erneut versuchen");
    DrawButton(s, ids.installId,
               D2D1::RectF(installLeft, footTop, mrc.right - 20.0f, footBot),
               installLbl, ButtonKind::Primary, !data.isInstalling, IconKind::Download);
}

} // namespace s2p::d2d
