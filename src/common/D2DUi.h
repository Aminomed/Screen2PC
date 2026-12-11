#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

namespace s2p::d2d {

enum class ButtonKind : uint8_t {
    Primary = 0,
    Danger = 1,
    Secondary = 2,
    AccentSoft = 3,
    WarningSoft = 4,
    Ghost = 5
};

enum class IconKind : uint8_t {
    None = 0,
    Dashboard,
    Monitors,
    Transfer,
    Settings,
    Diagnostics,
    Volume,
    Mute,
    Bolt,
    Upload,
    Download,
    Folder,
    Shield,
    Keyboard,
    Moon,
    Film,
    Briefcase,
    AppLogo
};

struct D2DPalette {
    bool dark = true;
    bool micaActive = false;

    D2D1_COLOR_F bgClear{};
    D2D1_COLOR_F bgSidebar{};
    D2D1_COLOR_F bgCard{};
    D2D1_COLOR_F bgCardHover{};
    D2D1_COLOR_F bgInput{};
    D2D1_COLOR_F bgPill{};
    D2D1_COLOR_F bgPopup{};

    D2D1_COLOR_F border{};
    D2D1_COLOR_F borderStrong{};

    D2D1_COLOR_F textPrimary{};
    D2D1_COLOR_F textSecondary{};
    D2D1_COLOR_F textOnAccent{};

    D2D1_COLOR_F accent{};
    D2D1_COLOR_F accentSoft{};
    D2D1_COLOR_F accentHover{};
    D2D1_COLOR_F danger{};
    D2D1_COLOR_F dangerHover{};
    D2D1_COLOR_F success{};
    D2D1_COLOR_F warning{};
    D2D1_COLOR_F neutralDot{};
    D2D1_COLOR_F sliderTrack{};

    static D2DPalette Create(bool useDark, bool mica);
};

enum class HitKind : uint8_t {
    None = 0,
    Button,
    Toggle,
    Segmented,
    Slider,
    Dropdown,
    DropdownItem,
    TextInput,
    TabItem,
    MonitorCard,
    HotkeyPill,
    DropZone,
    ModalBackdrop
};

struct HitRegion {
    int id = 0;
    int subIndex = 0;
    HitKind kind = HitKind::None;
    D2D1_RECT_F rc{};
    float minVal = 0.0f;
    float maxVal = 100.0f;
    bool enabled = true;
};

struct UiInteractionResult {
    bool handled = false;
    bool needRepaint = false;
    int clickedId = 0;
    int clickedSubIndex = 0;
    int sliderId = 0;
    float sliderValue = 0.0f;
    int dropdownId = 0;
    int dropdownIndex = -1;
    int textChangedId = 0;
    int textSubmittedId = 0;
};

class D2DWindowSurface {
public:
    D2DWindowSurface() = default;
    ~D2DWindowSurface();

    D2DWindowSurface(const D2DWindowSurface&) = delete;
    D2DWindowSurface& operator=(const D2DWindowSurface&) = delete;

    bool Init(HWND hwnd, bool useDark);
    void Shutdown();
    void ApplyTheme(HWND hwnd, bool useDark);

    bool BeginPaint(HWND hwnd, UINT dpi);
    void EndPaint(HDC targetDc);

    bool IsMicaActive() const { return m_micaActive; }
    bool IsDark() const { return m_dark; }
    UINT CurrentDpi() const { return m_dpi; }
    float ViewportWidthDip() const { return m_dipW; }
    float ViewportHeightDip() const { return m_dipH; }
    const D2DPalette& Palette() const { return m_pal; }

    ID2D1Factory* Factory() const { return m_d2dFactory.Get(); }
    IDWriteFactory* DWriteFactory() const { return m_dwFactory.Get(); }
    ID2D1DCRenderTarget* RenderTarget() const { return m_rt.Get(); }
    ID2D1SolidColorBrush* Brush(const D2D1_COLOR_F& c);

    IDWriteTextFormat* FontTitle() const { return m_fmtTitle.Get(); }
    IDWriteTextFormat* FontHeading() const { return m_fmtHeading.Get(); }
    IDWriteTextFormat* FontBody() const { return m_fmtBody.Get(); }
    IDWriteTextFormat* FontBodyWrap() const { return m_fmtBodyWrap.Get(); }
    IDWriteTextFormat* FontBodyBold() const { return m_fmtBodyBold.Get(); }
    IDWriteTextFormat* FontCaption() const { return m_fmtCaption.Get(); }
    IDWriteTextFormat* FontKpi() const { return m_fmtKpi.Get(); }
    IDWriteTextFormat* FontMono() const { return m_fmtMono.Get(); }

private:
    bool EnsureFactoriesAndFonts();
    bool EnsureTargetAndDib(int pxW, int pxH, UINT dpi);
    void ReleaseDib();

    HWND m_hwnd = nullptr;
    bool m_dark = true;
    bool m_micaActive = false;
    UINT m_dpi = 96;
    int m_pxW = 0;
    int m_pxH = 0;
    float m_dipW = 900.0f;
    float m_dipH = 620.0f;
    D2DPalette m_pal{};

    HDC m_memDc = nullptr;
    HBITMAP m_dib = nullptr;
    HGDIOBJ m_oldBmp = nullptr;
    void* m_dibBits = nullptr;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_rt;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtHeading;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtBody;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtBodyWrap;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtBodyBold;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtCaption;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtKpi;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtMono;
};

class D2DUiContext {
public:
    void BeginFrame();
    void EndFrame(float contentHeightDip, float viewportHeightDip);

    void AddHit(const HitRegion& hr) { m_hits.push_back(hr); }
    const std::vector<HitRegion>& Hits() const { return m_hits; }

    int HotId() const { return m_hotId; }
    int HotSub() const { return m_hotSub; }
    int ActiveId() const { return m_activeId; }
    int ActiveSub() const { return m_activeSub; }

    void SetFocusedInput(int id, std::wstring* boundString);
    int FocusedInputId() const { return m_focusedInputId; }
    bool IsInputFocused(int id) const { return m_focusedInputId == id; }

    void OpenDropdown(int id, const D2D1_RECT_F& anchorRc, const std::vector<std::wstring>& items, int selectedIdx);
    void CloseDropdown();
    int OpenDropdownId() const { return m_openDropdownId; }

    float ScrollY() const { return m_scrollY; }
    void SetScrollY(float y);
    float MaxScrollY() const { return m_maxScrollY; }

    // Set by active text input widget each frame so WM_CHAR edits the active string directly
    void RegisterEditableBuffer(int id, std::wstring* buf, size_t maxLen = 128);

    // Input processing (physical client coords converted via dpi)
    UiInteractionResult HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT dpi);

    // Helpers to draw core Win11 Mica / Direct2D widgets
    void DrawTextBox(D2DWindowSurface& s,
                  const std::wstring& text,
                  const D2D1_RECT_F& rc,
                  IDWriteTextFormat* fmt,
                  const D2D1_COLOR_F& col,
                  DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                  bool ellipsis = true);

    void DrawIcon(D2DWindowSurface& s, IconKind kind, const D2D1_RECT_F& rc, const D2D1_COLOR_F& col);

    void DrawCard(D2DWindowSurface& s,
                  const D2D1_RECT_F& rc,
                  bool dashed = false,
                  bool hovered = false,
                  bool accentRing = false,
                  float radius = 8.0f);

    void DrawSidebarNavItem(D2DWindowSurface& s,
                            int id,
                            const D2D1_RECT_F& rc,
                            IconKind ic,
                            const std::wstring& label,
                            bool active);

    void DrawStatusDot(D2DWindowSurface& s, float cx, float cy, float radius, const D2D1_COLOR_F& col);

    void DrawPillBadge(D2DWindowSurface& s,
                       const D2D1_RECT_F& rc,
                       const std::wstring& text,
                       const D2D1_COLOR_F& fg,
                       const D2D1_COLOR_F& bg,
                       bool withDot = false);

    void DrawButton(D2DWindowSurface& s,
                    int id,
                    const D2D1_RECT_F& rc,
                    const std::wstring& label,
                    ButtonKind kind,
                    bool enabled = true,
                    IconKind ic = IconKind::None,
                    int subIndex = 0);

    void DrawToggleSwitch(D2DWindowSurface& s,
                          int id,
                          const D2D1_RECT_F& rc,
                          const std::wstring& label,
                          const std::wstring& sublabel,
                          bool checked,
                          bool enabled = true);

    void DrawSegmentedSwitch(D2DWindowSurface& s,
                             int id,
                             const D2D1_RECT_F& rc,
                             const std::wstring& leftLabel,
                             const std::wstring& rightLabel,
                             bool rightSelected,
                             bool enabled = true);

    void DrawSlider(D2DWindowSurface& s,
                    int id,
                    const D2D1_RECT_F& rc,
                    const std::wstring& label,
                    const std::wstring& valueText,
                    float value,
                    float minVal,
                    float maxVal,
                    bool enabled = true);

    void DrawDropdown(D2DWindowSurface& s,
                      int id,
                      const D2D1_RECT_F& rc,
                      const std::wstring& currentLabel,
                      bool enabled = true);

    void DrawTextBoxInput(D2DWindowSurface& s,
                       int id,
                       const D2D1_RECT_F& rc,
                       std::wstring& text,
                       const std::wstring& placeholder,
                       bool mono = false,
                       size_t maxLen = 128);

    void DrawSparkline(D2DWindowSurface& s,
                       const D2D1_RECT_F& rc,
                       const std::vector<float>& samples,
                       float minVal,
                       float maxVal,
                       const D2D1_COLOR_F& strokeCol);

    void DrawProgressBar(D2DWindowSurface& s,
                         const D2D1_RECT_F& rc,
                         float fraction,
                         const D2D1_COLOR_F& fillCol);

    void DrawMonitorCard(D2DWindowSurface& s,
                         int id,
                         int subIndex,
                         const D2D1_RECT_F& rc,
                         const D2D1_RECT_F& screenPreviewRc,
                         const std::wstring& tag,
                         const std::wstring& resText,
                         const std::wstring& title,
                         const std::wstring& statusText,
                         bool streamActive,
                         bool selectedRing);

    void DrawHotkeyRow(D2DWindowSurface& s,
                       int id,
                       const D2D1_RECT_F& rc,
                       const std::wstring& label,
                       const std::wstring& keyText,
                       bool isRecording,
                       bool isConflict);

    void DrawOpenDropdownPopup(D2DWindowSurface& s);
    void DrawScrollBar(D2DWindowSurface& s, const D2D1_RECT_F& viewportRc, float contentHeightDip);
    void DrawToast(D2DWindowSurface& s, const std::wstring& msg, const D2D1_COLOR_F& dotCol);

    struct UpdateModalIds {
        int backdropId = 0;
        int closeId = 0;
        int installId = 0;
        int laterId = 0;
        int skipId = 0;
        int githubId = 0;
    };

    struct UpdateModalData {
        std::wstring currentVersion;
        std::wstring newVersion;
        std::wstring tagName;
        std::wstring subtitle;
        std::wstring bodyText;
        std::wstring sizeText;
        std::wstring errorText;
        bool isInstalling = false;
        bool english = false;
    };

    void DrawUpdateModal(D2DWindowSurface& s,
                         const UpdateModalIds& ids,
                         const UpdateModalData& data);

private:
    const HitRegion* FindTopHit(float dipX, float dipY) const;
    float SliderValueFromX(const HitRegion& hr, float dipX) const;

    std::vector<HitRegion> m_hits;
    int m_hotId = 0;
    int m_hotSub = 0;
    int m_activeId = 0;
    int m_activeSub = 0;
    int m_focusedInputId = 0;
    std::wstring* m_focusedBuffer = nullptr;
    size_t m_focusedMaxLen = 128;

    int m_openDropdownId = 0;
    D2D1_RECT_F m_openDropdownAnchor{};
    std::vector<std::wstring> m_openDropdownItems;
    int m_openDropdownSelected = -1;

    float m_scrollY = 0.0f;
    float m_maxScrollY = 0.0f;
};

} // namespace s2p::d2d
