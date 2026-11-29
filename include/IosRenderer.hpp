// IosRenderer.hpp - FrostDock (GlassStudio)
// Copyright (c) 2026 Mustafa Al-Aqrawi (spoonix-dev) - MIT License
// https://github.com/spoonix-dev/FrostDock
//
// iPhone-inspired control surface rendered with pure Direct2D / DirectWrite and shown
// through DirectComposition (no Win32 controls, no title bar, no GDI).
//
//   * Interactive Dynamic Island  (126x32 at rest, 270x44 feedback, credits pill)
//   * Bento squircle glass cards  (22 px, 1 px inner rim light)
//   * Hero tactile pill switch    ("Transform Windows System")
//   * Thick 46 px Control-Center capsule sliders with embedded icon + label
//   * Glowing glass colour orbs   (4 presets + RGB tint cycler)
//   * Floating action dock        (macOS Default / Restore OS) + GitHub footer pill
//
// The renderer owns the GPU surface; the host window (main.cpp) owns the HWND, the message
// loop and everything that touches the system. Frames are produced only while something is
// animating, so an idle window costs 0% CPU.
#pragma once

#include "SharedConfig.hpp"
#include "SpringPhysics.hpp"

#include <d2d1_1.h>
#include <d2d1helper.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>

#include <functional>
#include <string>

namespace frostdock::ui {

// ------------------------------------------------------------------------------------
// Minimal COM smart pointer
// ------------------------------------------------------------------------------------
template <class T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&)            = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != &o) {
            Reset();
            p_ = o.p_;
            o.p_ = nullptr;
        }
        return *this;
    }

    T*   Get() const { return p_; }
    T**  Put() { Reset(); return &p_; }
    T*   operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    void Reset() {
        if (p_) {
            p_->Release();
            p_ = nullptr;
        }
    }
    template <class U>
    HRESULT As(ComPtr<U>& out) const {
        return p_ ? p_->QueryInterface(__uuidof(U), reinterpret_cast<void**>(out.Put())) : E_POINTER;
    }

private:
    T* p_ = nullptr;
};

// ------------------------------------------------------------------------------------
// Public types
// ------------------------------------------------------------------------------------
enum class SystemState {
    Stock,    // stock Windows 11 taskbar
    Active,   // GlassShellCore is styling the taskbar
    Busy,     // installing / restarting / restoring
};

// What the Dynamic Island shows while expanded.
struct IslandFeedback {
    std::wstring title;
    std::wstring value;
    bool         showOrb  = false;
    uint32_t     orbRgb   = 0xFFFFFF;
    float        progress = -1.0f;      // 0..1 draws a capsule meter, <0 hides it
};

// Actions the UI asks the host to perform.
struct UiCallbacks {
    std::function<void(const Config&, bool final)> configChanged;   // live (final=false) / released (true)
    std::function<void(bool enable)>               masterToggled;   // hero switch
    std::function<void()>                          restoreRequested;
    std::function<void()>                          githubRequested;
    std::function<void()>                          closeRequested;
};

class IosRenderer {
public:
    // Logical size in DIPs; the swap chain is kWidthDip*scale by kHeightDip*scale pixels.
    static constexpr float kWidthDip  = 380.0f;
    static constexpr float kHeightDip = 660.0f;
    static constexpr float kCornerDip = 38.0f;

    IosRenderer();
    ~IosRenderer();
    IosRenderer(const IosRenderer&)            = delete;
    IosRenderer& operator=(const IosRenderer&) = delete;

    // `hwnd` must be a WS_EX_NOREDIRECTIONBITMAP window sized to PixelWidth() x PixelHeight().
    bool Initialize(HWND hwnd, UINT dpi, const Config& cfg, SystemState state, bool darkTheme,
                    UiCallbacks callbacks);
    void Shutdown();

    // --- state pushed by the host ---------------------------------------------------
    void SetDpi(UINT dpi);                                    // resizes the surface
    void SetDarkTheme(bool dark);
    void SetSystemState(SystemState state, const wchar_t* subtitle = nullptr);
    void ShowIsland(const IslandFeedback& feedback, unsigned holdMs = 1400);

    const Config& GetConfig() const { return cfg_; }
    int  PixelWidth() const  { return static_cast<int>(pxW_); }
    int  PixelHeight() const { return static_cast<int>(pxH_); }

    // --- input, client-area pixels --------------------------------------------------
    bool HitTestCaption(int x, int y) const;     // true => not a control: window drags from here
    void OnMouseMove(int x, int y);
    bool OnMouseDown(int x, int y);              // true => host should SetCapture
    void OnMouseUp(int x, int y);
    void OnMouseLeave();

    // --- frame pump -----------------------------------------------------------------
    void Invalidate() { dirty_ = true; }
    bool NeedsFrames() const;
    void Frame();                                // step springs + draw + present

private:
    // ----- control model ----------------------------------------------------------
    struct Control {
        D2D1_RECT_F rect{};
        Spring      hover;
        Spring      press;
    };

    enum class IslandMode { Rest, Credits, Feedback };

    // device-independent resources
    bool CreateFactories();
    void CreateTextFormats();
    // device-dependent resources
    bool CreateDeviceResources();
    void ReleaseDeviceResources();
    bool CreateTarget();
    void ResizeSurface();
    void RecreateDevice();

    // model
    void BuildLayout();
    void StepModel(float dt);
    int  HitControl(float x, float y) const;
    D2D1_RECT_F IslandRect() const;
    void Activate(int id);
    void UpdateSliderFromX(int index, float xDip);
    void SelectOrb(int orb);
    void ApplyMacDefault();
    void PushConfig(bool final);
    std::wstring PresetDisplayName() const;
    uint32_t OrbRgb(int orb) const;
    int  SelectedOrb() const;
    float OrbCenterX(int orb) const;
    IslandMode CurrentIslandMode() const;

    // drawing
    void Render();
    void DrawBackground();
    void DrawHeader();
    void DrawHero();
    void DrawSliders();
    void DrawOrbs();
    void DrawActions();
    void DrawFooter();
    void DrawIsland();
    void DrawClose();
    void DrawHomeIndicator();

    // drawing helpers
    void DrawCard(const D2D1_RECT_F& r);
    // (not named DrawText: windows.h #defines DrawText to DrawTextW)
    void Label(const std::wstring& s, IDWriteTextFormat* fmt, const D2D1_RECT_F& r,
               D2D1_COLOR_F color, float alphaMul = 1.0f);
    void DrawIcon(int kind, float cx, float cy, D2D1_COLOR_F color);
    void DrawOrb(int orb, float cx, float cy, float radius);
    void FillGeometryColor(ID2D1Geometry* g, D2D1_COLOR_F c);
    void FillCapsule(const D2D1_RECT_F& r, D2D1_COLOR_F c);
    void StrokeCapsuleRim(const D2D1_RECT_F& r, float topAlpha, float bottomAlpha);
    ComPtr<ID2D1PathGeometry> Squircle(const D2D1_RECT_F& r, float radius);
    ComPtr<ID2D1LinearGradientBrush> LinearBrush(D2D1_POINT_2F a, D2D1_POINT_2F b, D2D1_COLOR_F c0, D2D1_COLOR_F c1);
    ComPtr<ID2D1RadialGradientBrush> RadialBrush(D2D1_POINT_2F center, D2D1_POINT_2F originOffset, float rx, float ry,
                                                 const D2D1_GRADIENT_STOP* stops, UINT32 stopCount);

    // ----- host / config ----------------------------------------------------------
    HWND         hwnd_ = nullptr;
    UiCallbacks  cb_;
    Config       cfg_{};
    SystemState  sys_ = SystemState::Stock;
    bool         dark_ = true;
    bool         switchOn_ = false;
    std::wstring statusText_;

    // ----- geometry ---------------------------------------------------------------
    float scale_ = 1.0f;
    UINT  pxW_ = 380, pxH_ = 660;

    // ----- interaction ------------------------------------------------------------
    static constexpr int kControlCount = 14;
    Control ctrl_[kControlCount];
    int   hover_     = -1;
    int   pressed_   = -1;
    bool  pressDown_ = false;
    int   dragSlider_ = -1;
    float dragValue_  = 0.0f;
    bool  creditsOn_  = false;
    float customHue_  = 210.0f;
    uint32_t customRgb_ = 0x5E9BFF;

    // ----- springs ----------------------------------------------------------------
    Spring     sliderVal_[3];
    Spring     orbScale_[5];
    Spring     switchPos_;
    Spring     switchStretch_;
    Spring     selectorX_;
    Spring     statusGlow_;
    SpringVec2 island_;
    Spring     islandAlpha_[3];          // rest / credits / feedback content

    // ----- island feedback --------------------------------------------------------
    IslandFeedback fb_;
    ULONGLONG      fbUntil_  = 0;
    IslandMode     lastMode_ = IslandMode::Rest;

    // ----- frame clock ------------------------------------------------------------
    FrameClock clock_;
    bool       wasIdle_ = true;
    bool       dirty_   = true;
    bool       deviceLost_ = false;

    // ----- device-independent -----------------------------------------------------
    ComPtr<ID2D1Factory1>   d2dFactory_;
    ComPtr<IDWriteFactory>  dwrite_;
    ComPtr<ID2D1StrokeStyle> roundStroke_;
    ComPtr<IDWriteTextFormat> fTitle_, fSub_, fCardTitle_, fCardSub_, fCaption_, fSlider_, fSliderVal_,
        fIslandC_, fIslandL_, fIslandR_, fButton_, fFooter_, fMini_;

    // ----- device-dependent -------------------------------------------------------
    ComPtr<ID3D11Device>          d3d_;
    ComPtr<IDXGISwapChain1>       swap_;
    ComPtr<ID2D1Device>           d2dDevice_;
    ComPtr<ID2D1DeviceContext>    ctx_;
    ComPtr<ID2D1Bitmap1>          targetBmp_;
    ComPtr<ID2D1SolidColorBrush>  brush_;
    ComPtr<IDCompositionDevice>   dcomp_;
    ComPtr<IDCompositionTarget>   dcompTarget_;
    ComPtr<IDCompositionVisual>   visual_;
};

}  // namespace frostdock::ui
