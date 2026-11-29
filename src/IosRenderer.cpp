// IosRenderer.cpp - FrostDock (GlassStudio)
// Copyright (c) 2026 Mustafa Al-Aqrawi (spoonix-dev) - MIT License
#include "IosRenderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <utility>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dcomp.lib")

namespace frostdock::ui {
namespace {

constexpr float kPi = 3.14159265358979f;
constexpr wchar_t kFontDisplay[] = L"Segoe UI Variable Display";
constexpr wchar_t kFontText[]    = L"Segoe UI Variable Text";

// Control ids (index into ctrl_)
enum CtrlId : int {
    kIsland     = 0,
    kClose      = 1,
    kSwitch     = 2,
    kSlider0    = 3,    // 3, 4, 5
    kOrb0       = 6,    // 6..10
    kBtnMac     = 11,
    kBtnRestore = 12,
    kFooter     = 13,
};

const wchar_t* const kSliderNames[3] = {L"Glass Opacity & Tint", L"Frosted Blur Depth", L"Icon Wave Zoom"};

// ---------------------------------------------------------------------------------
// Colour helpers
// ---------------------------------------------------------------------------------
D2D1_COLOR_F Rgb(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFFu) / 255.0f, ((rgb >> 8) & 0xFFu) / 255.0f, (rgb & 0xFFu) / 255.0f, a);
}
D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) { c.a = a; return c; }
float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
float Lerp(float a, float b, float t) { return a + (b - a) * t; }
D2D1_COLOR_F Mix(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    return D2D1::ColorF(Lerp(a.r, b.r, t), Lerp(a.g, b.g, t), Lerp(a.b, b.b, t), Lerp(a.a, b.a, t));
}

uint32_t HsvToRgb(float h, float s, float v) {
    h = std::fmod(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h < 60.0f)       { r = c; g = x; }
    else if (h < 120.0f) { r = x; g = c; }
    else if (h < 180.0f) { g = c; b = x; }
    else if (h < 240.0f) { g = x; b = c; }
    else if (h < 300.0f) { r = x; b = c; }
    else                 { r = c; b = x; }
    auto to8 = [m](float f) { return static_cast<uint32_t>(std::lround((f + m) * 255.0f)); };
    return (to8(r) << 16) | (to8(g) << 8) | to8(b);
}

std::wstring HexText(uint32_t rgb) {
    wchar_t buf[16] = {};
    swprintf_s(buf, L"#%06X", rgb & 0xFFFFFFu);
    return buf;
}

// ---------------------------------------------------------------------------------
// Theme palette (dark / light adaptive)
// ---------------------------------------------------------------------------------
struct Palette {
    D2D1_COLOR_F text, textDim, textFaint;
    D2D1_COLOR_F cardFill, cardRimTop, cardRimBottom;
    D2D1_COLOR_F track, fill, fillInk, trackInk;
    D2D1_COLOR_F glassBtn, redBtn, redInk;
    D2D1_COLOR_F windowWash, windowRimTop, windowRimBottom, glowA, glowB;
    D2D1_COLOR_F switchOff, green, orbRim;
};

Palette MakePalette(bool dark) {
    Palette p{};
    p.green = Rgb(0x34C759);
    if (dark) {
        p.text = Rgb(0xFFFFFF, 0.96f);        p.textDim = Rgb(0xFFFFFF, 0.62f);     p.textFaint = Rgb(0xFFFFFF, 0.38f);
        p.cardFill = Rgb(0xFFFFFF, 0.085f);   p.cardRimTop = Rgb(0xFFFFFF, 0.28f);  p.cardRimBottom = Rgb(0xFFFFFF, 0.05f);
        p.track = Rgb(0xFFFFFF, 0.13f);       p.fill = Rgb(0xFFFFFF, 0.94f);
        p.fillInk = Rgb(0x2C2C2E, 0.88f);     p.trackInk = Rgb(0xFFFFFF, 0.86f);
        p.glassBtn = Rgb(0xFFFFFF, 0.14f);    p.redBtn = Rgb(0xFF453A, 0.24f);      p.redInk = Rgb(0xFF6A60);
        p.windowWash = Rgb(0x101216, 0.30f);  p.windowRimTop = Rgb(0xFFFFFF, 0.26f); p.windowRimBottom = Rgb(0xFFFFFF, 0.06f);
        p.glowA = Rgb(0x30D5C8, 0.17f);       p.glowB = Rgb(0x5E7CFF, 0.17f);
        p.switchOff = Rgb(0xFFFFFF, 0.20f);   p.orbRim = Rgb(0xFFFFFF, 0.38f);
    } else {
        p.text = Rgb(0x1C1C1E, 0.94f);        p.textDim = Rgb(0x3C3C43, 0.62f);     p.textFaint = Rgb(0x3C3C43, 0.36f);
        p.cardFill = Rgb(0xFFFFFF, 0.55f);    p.cardRimTop = Rgb(0xFFFFFF, 0.90f);  p.cardRimBottom = Rgb(0xFFFFFF, 0.25f);
        p.track = Rgb(0x000000, 0.09f);       p.fill = Rgb(0xFFFFFF, 0.98f);
        p.fillInk = Rgb(0x1C1C1E, 0.82f);     p.trackInk = Rgb(0x1C1C1E, 0.72f);
        p.glassBtn = Rgb(0xFFFFFF, 0.62f);    p.redBtn = Rgb(0xFF3B30, 0.14f);      p.redInk = Rgb(0xD70015);
        p.windowWash = Rgb(0xF4F6FA, 0.35f);  p.windowRimTop = Rgb(0xFFFFFF, 0.80f); p.windowRimBottom = Rgb(0xFFFFFF, 0.25f);
        p.glowA = Rgb(0x30D5C8, 0.22f);       p.glowB = Rgb(0x5E7CFF, 0.20f);
        p.switchOff = Rgb(0x787880, 0.32f);   p.orbRim = Rgb(0x000000, 0.14f);
    }
    return p;
}

Palette g_pal = MakePalette(true);

D2D1_RECT_F R(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }

float RectW(const D2D1_RECT_F& r) { return r.right - r.left; }
float RectH(const D2D1_RECT_F& r) { return r.bottom - r.top; }

bool Contains(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom; }

D2D1_RECT_F ScaledAboutCenter(const D2D1_RECT_F& r, float s) {
    const float cx = (r.left + r.right) * 0.5f, cy = (r.top + r.bottom) * 0.5f;
    const float hw = RectW(r) * 0.5f * s, hh = RectH(r) * 0.5f * s;
    return R(cx - hw, cy - hh, cx + hw, cy + hh);
}

// Resting geometry (DIPs)
constexpr float kIslandTop     = 12.0f;
constexpr float kIslandCenterX = IosRenderer::kWidthDip * 0.5f;
constexpr float kOrbY          = 482.0f;

}  // namespace

// =====================================================================================
// Construction / lifetime
// =====================================================================================
IosRenderer::IosRenderer() : clock_(0.05) {
    for (Control& c : ctrl_) {
        c.hover = Spring(0.0f, SpringParams{700.0f, 48.0f, 1.0f});
        c.press = Spring(0.0f, SpringParams{900.0f, 56.0f, 1.0f});
    }
    for (Spring& s : sliderVal_) s = Spring(0.0f, SpringPresets::Slider);
    for (Spring& o : orbScale_)  o = Spring(1.0f, SpringPresets::Orb);
    switchPos_     = Spring(0.0f, SpringPresets::Switch);
    switchStretch_ = Spring(0.0f, SpringPresets::Switch);
    selectorX_     = Spring(0.0f, SpringPresets::Switch);
    statusGlow_    = Spring(0.0f, SpringParams{300.0f, 30.0f, 1.0f});
    island_        = SpringVec2(126.0f, 32.0f, SpringPresets::Island);
    for (Spring& a : islandAlpha_) a = Spring(0.0f, SpringParams{900.0f, 60.0f, 1.0f});
    islandAlpha_[0].SnapTo(1.0f);
}

IosRenderer::~IosRenderer() { Shutdown(); }

bool IosRenderer::Initialize(HWND hwnd, UINT dpi, const Config& cfg, SystemState state, bool darkTheme,
                             UiCallbacks callbacks) {
    hwnd_ = hwnd;
    cb_   = std::move(callbacks);
    cfg_  = cfg;
    Sanitize(cfg_);
    sys_      = state;
    switchOn_ = (state == SystemState::Active);
    cfg_.enabled = switchOn_ ? 1u : 0u;
    dark_ = darkTheme;
    g_pal = MakePalette(dark_);

    scale_ = static_cast<float>(dpi) / 96.0f;
    pxW_   = static_cast<UINT>(std::lround(kWidthDip * scale_));
    pxH_   = static_cast<UINT>(std::lround(kHeightDip * scale_));

    statusText_ = switchOn_ ? L"Active in Explorer" : L"Stock Windows 11";

    if (!CreateFactories()) return false;
    CreateTextFormats();
    BuildLayout();

    sliderVal_[0].SnapTo(static_cast<float>(cfg_.glassOpacity) / 100.0f);
    sliderVal_[1].SnapTo(static_cast<float>(cfg_.blurDepth) / 100.0f);
    sliderVal_[2].SnapTo(static_cast<float>(cfg_.waveZoom) / 100.0f);
    switchPos_.SnapTo(switchOn_ ? 1.0f : 0.0f);
    statusGlow_.SnapTo(switchOn_ ? 1.0f : 0.0f);
    selectorX_.SnapTo(OrbCenterX(SelectedOrb()));
    if (cfg_.preset == static_cast<uint32_t>(Preset::Custom)) customRgb_ = cfg_.tintRgb;

    if (!CreateDeviceResources()) return false;
    dirty_   = true;
    wasIdle_ = true;
    return true;
}

void IosRenderer::Shutdown() {
    ReleaseDeviceResources();
    roundStroke_.Reset();
    fTitle_.Reset(); fSub_.Reset(); fCardTitle_.Reset(); fCardSub_.Reset(); fCaption_.Reset(); fSlider_.Reset();
    fSliderVal_.Reset(); fIslandC_.Reset(); fIslandL_.Reset(); fIslandR_.Reset(); fButton_.Reset(); fFooter_.Reset();
    fMini_.Reset();
    dwrite_.Reset();
    d2dFactory_.Reset();
}

// =====================================================================================
// Resources
// =====================================================================================
bool IosRenderer::CreateFactories() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr,
                                 reinterpret_cast<void**>(d2dFactory_.Put())))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.Put())))) {
        return false;
    }
    const D2D1_STROKE_STYLE_PROPERTIES sp =
        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    ID2D1Factory* baseFactory = d2dFactory_.Get();     // base-interface overload (not the ..Style1 one)
    baseFactory->CreateStrokeStyle(&sp, nullptr, 0, roundStroke_.Put());
    return true;
}

void IosRenderer::CreateTextFormats() {
    auto make = [this](ComPtr<IDWriteTextFormat>& out, const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight,
                       DWRITE_TEXT_ALIGNMENT h, DWRITE_PARAGRAPH_ALIGNMENT v, bool wrap) {
        if (FAILED(dwrite_->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             size, L"en-us", out.Put()))) {
            return;
        }
        out->SetTextAlignment(h);
        out->SetParagraphAlignment(v);
        out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    };
    const DWRITE_TEXT_ALIGNMENT      hLead   = DWRITE_TEXT_ALIGNMENT_LEADING;
    const DWRITE_TEXT_ALIGNMENT      hCenter = DWRITE_TEXT_ALIGNMENT_CENTER;
    const DWRITE_TEXT_ALIGNMENT      hTrail  = DWRITE_TEXT_ALIGNMENT_TRAILING;
    const DWRITE_PARAGRAPH_ALIGNMENT vTop    = DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
    const DWRITE_PARAGRAPH_ALIGNMENT vMid    = DWRITE_PARAGRAPH_ALIGNMENT_CENTER;

    make(fTitle_,     kFontDisplay, 28.0f, DWRITE_FONT_WEIGHT_BOLD,     hLead, vTop, false);
    make(fSub_,       kFontText,    13.0f, DWRITE_FONT_WEIGHT_REGULAR,  hLead, vTop, false);
    make(fCardTitle_, kFontText,    15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, hLead, vTop, true);
    make(fCardSub_,   kFontText,    12.0f, DWRITE_FONT_WEIGHT_REGULAR,  hLead, vTop, false);
    make(fCaption_,   kFontText,    12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, hLead, vTop, false);
    make(fSlider_,    kFontText,    14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, hLead, vMid, false);
    make(fSliderVal_, kFontText,    14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, hTrail, vMid, false);
    make(fIslandC_,   kFontText,    12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, hCenter, vMid, false);
    make(fIslandL_,   kFontText,    12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, hLead, vMid, false);
    make(fIslandR_,   kFontText,    12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, hTrail, vMid, false);
    make(fButton_,    kFontText,    15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, hCenter, vMid, false);
    make(fFooter_,    kFontText,    12.0f, DWRITE_FONT_WEIGHT_REGULAR,  hCenter, vMid, false);
    make(fMini_,      kFontText,    11.0f, DWRITE_FONT_WEIGHT_REGULAR,  hCenter, vTop, false);
}

bool IosRenderer::CreateDeviceResources() {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels),
                                   D3D11_SDK_VERSION, d3d_.Put(), nullptr, nullptr);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, ARRAYSIZE(levels),
                               D3D11_SDK_VERSION, d3d_.Put(), nullptr, nullptr);
    }
    if (FAILED(hr)) return false;

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(d3d_.As(dxgiDevice))) return false;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(adapter.Put()))) return false;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(factory.Put())))) return false;

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width            = pxW_;
    desc.Height           = pxH_;
    desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage      = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount      = 2;
    desc.Scaling          = DXGI_SCALING_STRETCH;
    desc.SwapEffect       = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode        = DXGI_ALPHA_MODE_PREMULTIPLIED;
    if (FAILED(factory->CreateSwapChainForComposition(dxgiDevice.Get(), &desc, nullptr, swap_.Put()))) return false;

    if (FAILED(d2dFactory_->CreateDevice(dxgiDevice.Get(), d2dDevice_.Put()))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, ctx_.Put()))) return false;
    ctx_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);   // ClearType cannot render onto alpha

    if (!CreateTarget()) return false;
    if (FAILED(ctx_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), brush_.Put()))) return false;

    // DirectComposition: the swap chain is the window's visual.
    if (FAILED(DCompositionCreateDevice(dxgiDevice.Get(), __uuidof(IDCompositionDevice),
                                        reinterpret_cast<void**>(dcomp_.Put())))) {
        return false;
    }
    if (FAILED(dcomp_->CreateTargetForHwnd(hwnd_, TRUE, dcompTarget_.Put()))) return false;
    if (FAILED(dcomp_->CreateVisual(visual_.Put()))) return false;
    if (FAILED(visual_->SetContent(swap_.Get()))) return false;
    if (FAILED(dcompTarget_->SetRoot(visual_.Get()))) return false;
    return SUCCEEDED(dcomp_->Commit());
}

bool IosRenderer::CreateTarget() {
    ComPtr<IDXGISurface> surface;
    if (FAILED(swap_->GetBuffer(0, __uuidof(IDXGISurface), reinterpret_cast<void**>(surface.Put())))) return false;
    const float dpi = 96.0f * scale_;     // DIP coordinates map to pixels through the bitmap DPI
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    if (FAILED(ctx_->CreateBitmapFromDxgiSurface(surface.Get(), &props, targetBmp_.Put()))) return false;
    ctx_->SetTarget(targetBmp_.Get());
    return true;
}

void IosRenderer::ResizeSurface() {
    if (!swap_ || !ctx_) return;
    ctx_->SetTarget(nullptr);
    targetBmp_.Reset();
    if (FAILED(swap_->ResizeBuffers(0, pxW_, pxH_, DXGI_FORMAT_UNKNOWN, 0)) || !CreateTarget()) {
        deviceLost_ = true;
    }
}

void IosRenderer::ReleaseDeviceResources() {
    if (ctx_) ctx_->SetTarget(nullptr);
    targetBmp_.Reset();
    brush_.Reset();
    visual_.Reset();
    dcompTarget_.Reset();
    dcomp_.Reset();
    ctx_.Reset();
    d2dDevice_.Reset();
    swap_.Reset();
    d3d_.Reset();
}

void IosRenderer::RecreateDevice() {
    ReleaseDeviceResources();
    if (CreateDeviceResources()) deviceLost_ = false;
    dirty_   = true;
    wasIdle_ = true;
}

// =====================================================================================
// Host-facing state
// =====================================================================================
void IosRenderer::SetDpi(UINT dpi) {
    scale_ = static_cast<float>(dpi) / 96.0f;
    pxW_   = static_cast<UINT>(std::lround(kWidthDip * scale_));
    pxH_   = static_cast<UINT>(std::lround(kHeightDip * scale_));
    ResizeSurface();
    dirty_ = true;
}

void IosRenderer::SetDarkTheme(bool dark) {
    dark_  = dark;
    g_pal  = MakePalette(dark);
    dirty_ = true;
}

void IosRenderer::SetSystemState(SystemState state, const wchar_t* subtitle) {
    sys_ = state;
    if (state == SystemState::Active) {
        switchOn_ = true;
        cfg_.enabled = 1;
        statusText_ = L"Active in Explorer";
    } else if (state == SystemState::Stock) {
        switchOn_ = false;
        cfg_.enabled = 0;
        statusText_ = L"Stock Windows 11";
    } else {
        statusText_ = L"Working\u2026";
    }
    if (subtitle && *subtitle) statusText_ = subtitle;
    dirty_ = true;
}

void IosRenderer::ShowIsland(const IslandFeedback& feedback, unsigned holdMs) {
    fb_      = feedback;
    fbUntil_ = GetTickCount64() + holdMs;
    dirty_   = true;
}

// =====================================================================================
// Model
// =====================================================================================
void IosRenderer::BuildLayout() {
    ctrl_[kIsland].rect  = R(127.0f, kIslandTop, 253.0f, kIslandTop + 32.0f);
    ctrl_[kClose].rect   = R(336.0f, 16.0f, 360.0f, 40.0f);
    ctrl_[kSwitch].rect  = R(270.0f, 149.0f, 348.0f, 195.0f);
    for (int i = 0; i < 3; ++i) {
        const float top = 246.0f + 56.0f * static_cast<float>(i);
        ctrl_[kSlider0 + i].rect = R(30.0f, top, 350.0f, top + 46.0f);
    }
    for (int i = 0; i < 5; ++i) {
        const float cx = OrbCenterX(i);
        ctrl_[kOrb0 + i].rect = R(cx - 26.0f, kOrbY - 26.0f, cx + 26.0f, kOrbY + 26.0f);
    }
    ctrl_[kBtnMac].rect     = R(16.0f, 546.0f, 184.0f, 596.0f);
    ctrl_[kBtnRestore].rect = R(196.0f, 546.0f, 364.0f, 596.0f);
    ctrl_[kFooter].rect     = R(40.0f, 606.0f, 340.0f, 636.0f);
}

D2D1_RECT_F IosRenderer::IslandRect() const {
    const float w = island_.X(), h = island_.Y();
    return R(kIslandCenterX - w * 0.5f, kIslandTop, kIslandCenterX + w * 0.5f, kIslandTop + h);
}

IosRenderer::IslandMode IosRenderer::CurrentIslandMode() const {
    if (GetTickCount64() < fbUntil_) return IslandMode::Feedback;
    return creditsOn_ ? IslandMode::Credits : IslandMode::Rest;
}

float IosRenderer::OrbCenterX(int orb) const { return 52.0f + 69.0f * static_cast<float>(orb); }

int IosRenderer::SelectedOrb() const {
    switch (cfg_.preset) {
        case 0:
        case 1: return 0;
        case 2: return 1;
        case 3: return 2;
        case 4: return 3;
        default: return 4;
    }
}

uint32_t IosRenderer::OrbRgb(int orb) const {
    switch (orb) {
        case 0:  return 0xF5F5F7;
        case 1:  return 0x2B2B30;
        case 2:  return 0xBFE6FF;
        case 3:  return 0x1E3F9E;
        default: return customRgb_;
    }
}

std::wstring IosRenderer::PresetDisplayName() const {
    if (cfg_.preset < kPresetLookCount) return kPresetLooks[cfg_.preset].name;
    return L"Custom Tint  " + HexText(cfg_.tintRgb);
}

void IosRenderer::StepModel(float dt) {
    for (int i = 0; i < kControlCount; ++i) {
        ctrl_[i].hover.SetTarget(hover_ == i ? 1.0f : 0.0f);
        ctrl_[i].hover.Step(dt);
        ctrl_[i].press.SetTarget((pressed_ == i && pressDown_) ? 1.0f : 0.0f);
        ctrl_[i].press.Step(dt);
    }

    const uint32_t values[3] = {cfg_.glassOpacity, cfg_.blurDepth, cfg_.waveZoom};
    for (int i = 0; i < 3; ++i) {
        const float target = (dragSlider_ == i) ? dragValue_ : static_cast<float>(values[i]) / 100.0f;
        sliderVal_[i].SetTarget(target);
        sliderVal_[i].Step(dt);
    }

    for (int o = 0; o < 5; ++o) {
        float target = 1.0f;
        if (pressed_ == kOrb0 + o && pressDown_) target = 0.90f;
        else if (hover_ == kOrb0 + o) target = 1.07f;
        orbScale_[o].SetTarget(target);
        orbScale_[o].Step(dt);
    }

    switchPos_.SetTarget(switchOn_ ? 1.0f : 0.0f);
    switchPos_.Step(dt);
    switchStretch_.SetTarget((pressed_ == kSwitch && pressDown_) ? 1.0f : 0.0f);
    switchStretch_.Step(dt);
    selectorX_.SetTarget(OrbCenterX(SelectedOrb()));
    selectorX_.Step(dt);
    statusGlow_.SetTarget(sys_ == SystemState::Active ? 1.0f : 0.0f);
    statusGlow_.Step(dt);

    const IslandMode mode = CurrentIslandMode();
    float tw = 126.0f, th = 32.0f;
    if (mode == IslandMode::Feedback) { tw = 270.0f; th = 44.0f; }
    else if (mode == IslandMode::Credits) { tw = 252.0f; th = 36.0f; }
    island_.SetTarget(tw, th);
    island_.Step(dt);
    islandAlpha_[0].SetTarget(mode == IslandMode::Rest ? 1.0f : 0.0f);
    islandAlpha_[1].SetTarget(mode == IslandMode::Credits ? 1.0f : 0.0f);
    islandAlpha_[2].SetTarget(mode == IslandMode::Feedback ? 1.0f : 0.0f);
    for (Spring& a : islandAlpha_) a.Step(dt);
}

bool IosRenderer::NeedsFrames() const {
    if (!ctx_ && !deviceLost_) return false;
    if (dirty_ || deviceLost_) return true;
    if (sys_ == SystemState::Busy) return true;
    if (dragSlider_ >= 0 || pressDown_) return true;
    if (CurrentIslandMode() != lastMode_) return true;
    if (GetTickCount64() < fbUntil_) return true;

    for (const Control& c : ctrl_) {
        if (!c.hover.AtRest() || !c.press.AtRest()) return true;
    }
    for (const Spring& s : sliderVal_) if (!s.AtRest()) return true;
    for (const Spring& o : orbScale_)  if (!o.AtRest()) return true;
    for (const Spring& a : islandAlpha_) if (!a.AtRest()) return true;
    return !(switchPos_.AtRest() && switchStretch_.AtRest() && selectorX_.AtRest() && statusGlow_.AtRest() &&
             island_.AtRest());
}

void IosRenderer::Frame() {
    if (deviceLost_ || !ctx_) {
        RecreateDevice();
        if (!ctx_) return;
    }
    float dt;
    if (wasIdle_) {
        clock_.Reset();
        dt = static_cast<float>(kFrameSeconds);
        wasIdle_ = false;
    } else {
        dt = static_cast<float>(clock_.Tick());
    }
    lastMode_ = CurrentIslandMode();
    StepModel(dt);
    Render();
    dirty_ = false;
    if (!NeedsFrames()) wasIdle_ = true;
}

// =====================================================================================
// Input
// =====================================================================================
int IosRenderer::HitControl(float x, float y) const {
    D2D1_RECT_F ir = IslandRect();
    ir = R(ir.left - 3.0f, ir.top - 3.0f, ir.right + 3.0f, ir.bottom + 3.0f);
    if (Contains(ir, x, y)) return kIsland;

    {   // close button is a circle
        const D2D1_RECT_F& c = ctrl_[kClose].rect;
        const float cx = (c.left + c.right) * 0.5f, cy = (c.top + c.bottom) * 0.5f;
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 14.0f * 14.0f) return kClose;
    }
    {   // switch gets a generous target
        const D2D1_RECT_F& s = ctrl_[kSwitch].rect;
        if (Contains(R(s.left - 8.0f, s.top - 8.0f, s.right + 8.0f, s.bottom + 8.0f), x, y)) return kSwitch;
    }
    for (int i = 0; i < 3; ++i) {
        if (Contains(ctrl_[kSlider0 + i].rect, x, y)) return kSlider0 + i;
    }
    for (int o = 0; o < 5; ++o) {
        const float cx = OrbCenterX(o);
        if ((x - cx) * (x - cx) + (y - kOrbY) * (y - kOrbY) <= 27.0f * 27.0f) return kOrb0 + o;
    }
    if (Contains(ctrl_[kBtnMac].rect, x, y)) return kBtnMac;
    if (Contains(ctrl_[kBtnRestore].rect, x, y)) return kBtnRestore;
    if (Contains(ctrl_[kFooter].rect, x, y)) return kFooter;
    return -1;
}

bool IosRenderer::HitTestCaption(int x, int y) const {
    return HitControl(static_cast<float>(x) / scale_, static_cast<float>(y) / scale_) < 0;
}

void IosRenderer::OnMouseMove(int x, int y) {
    const float fx = static_cast<float>(x) / scale_;
    const float fy = static_cast<float>(y) / scale_;
    if (dragSlider_ >= 0) {
        UpdateSliderFromX(dragSlider_, fx);
        return;
    }
    const int h = HitControl(fx, fy);
    if (h != hover_) {
        hover_ = h;
        dirty_ = true;
    }
}

bool IosRenderer::OnMouseDown(int x, int y) {
    const float fx = static_cast<float>(x) / scale_;
    const float fy = static_cast<float>(y) / scale_;
    const int id = HitControl(fx, fy);
    if (id < 0) return false;
    pressed_   = id;
    pressDown_ = true;
    dirty_     = true;
    if (id >= kSlider0 && id < kSlider0 + 3) {
        dragSlider_ = id - kSlider0;
        UpdateSliderFromX(dragSlider_, fx);
    }
    return true;
}

void IosRenderer::OnMouseUp(int x, int y) {
    if (pressed_ < 0) return;
    const float fx = static_cast<float>(x) / scale_;
    const float fy = static_cast<float>(y) / scale_;
    const int was  = pressed_;
    const bool over = HitControl(fx, fy) == was;
    pressed_   = -1;
    pressDown_ = false;
    dirty_     = true;

    if (dragSlider_ >= 0) {
        dragSlider_ = -1;
        PushConfig(true);              // released: commit the final value
        return;
    }
    if (over) Activate(was);
}

void IosRenderer::OnMouseLeave() {
    if (hover_ != -1) {
        hover_ = -1;
        dirty_ = true;
    }
}

void IosRenderer::UpdateSliderFromX(int index, float xDip) {
    const D2D1_RECT_F& r = ctrl_[kSlider0 + index].rect;
    const float v = Clamp01((xDip - r.left) / RectW(r));
    dragValue_ = v;
    const uint32_t pct = static_cast<uint32_t>(std::lround(v * 100.0f));
    uint32_t* field = index == 0 ? &cfg_.glassOpacity : (index == 1 ? &cfg_.blurDepth : &cfg_.waveZoom);
    dirty_ = true;
    if (*field == pct) return;
    *field = pct;

    IslandFeedback fb;
    fb.title    = kSliderNames[index];
    fb.value    = std::to_wstring(pct) + L"%";
    fb.progress = v;
    ShowIsland(fb, 1200);
    PushConfig(false);                 // live preview on the real taskbar
}

void IosRenderer::SelectOrb(int orb) {
    static const Preset map[4] = {Preset::SequoiaLight, Preset::TahoeDark, Preset::CrystalClear, Preset::MidnightFrost};
    if (orb >= 0 && orb < 4) {
        cfg_ = ApplyPreset(cfg_, map[orb]);
    } else {
        customHue_ = std::fmod(customHue_ + 30.0f, 360.0f);
        customRgb_ = HsvToRgb(customHue_, 0.55f, 0.95f);
        cfg_.tintRgb = customRgb_;
        cfg_.preset  = static_cast<uint32_t>(Preset::Custom);
        Sanitize(cfg_);
        orb = 4;
    }
    orbScale_[orb].Impulse(-3.2f);     // squash, then spring back with a bounce

    IslandFeedback fb;
    fb.title   = PresetDisplayName();
    fb.value   = L"";
    fb.showOrb = true;
    fb.orbRgb  = OrbRgb(orb);
    ShowIsland(fb, 1500);
    PushConfig(true);
    dirty_ = true;
}

void IosRenderer::ApplyMacDefault() {
    cfg_ = ApplyPreset(cfg_, Preset::MacOSDefault);
    orbScale_[0].Impulse(-3.2f);
    IslandFeedback fb;
    fb.title   = L"macOS Default";
    fb.value   = L"Applied";
    fb.showOrb = true;
    fb.orbRgb  = OrbRgb(0);
    ShowIsland(fb, 1500);
    PushConfig(true);
    dirty_ = true;
}

void IosRenderer::PushConfig(bool final) {
    if (cb_.configChanged) cb_.configChanged(cfg_, final);
}

void IosRenderer::Activate(int id) {
    dirty_ = true;
    if (id == kIsland) {
        creditsOn_ = !creditsOn_;
    } else if (id == kClose) {
        if (cb_.closeRequested) cb_.closeRequested();
    } else if (id == kSwitch) {
        if (sys_ == SystemState::Busy) return;
        const bool on = !switchOn_;
        switchOn_    = on;                 // optimistic: the host confirms or reverts via SetSystemState
        cfg_.enabled = on ? 1u : 0u;
        sys_         = SystemState::Busy;
        statusText_  = on ? L"Applying\u2026" : L"Restoring\u2026";
        if (cb_.masterToggled) cb_.masterToggled(on);
    } else if (id >= kOrb0 && id < kOrb0 + 5) {
        SelectOrb(id - kOrb0);
    } else if (id == kBtnMac) {
        ApplyMacDefault();
    } else if (id == kBtnRestore) {
        if (sys_ == SystemState::Busy) return;
        sys_        = SystemState::Busy;
        statusText_ = L"Restoring\u2026";
        if (cb_.restoreRequested) cb_.restoreRequested();
    } else if (id == kFooter) {
        if (cb_.githubRequested) cb_.githubRequested();
    }
}

// =====================================================================================
// Drawing helpers
// =====================================================================================
ComPtr<ID2D1PathGeometry> IosRenderer::Squircle(const D2D1_RECT_F& r, float radius) {
    ComPtr<ID2D1PathGeometry> path;
    if (FAILED(d2dFactory_->CreatePathGeometry(path.Put()))) return path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(sink.Put()))) {
        path.Reset();
        return path;
    }
    // Continuous-corner rounded rectangle: the curve starts further along the edge than a
    // circular arc would, which gives the iOS "squircle" feel.
    const float l = r.left, t = r.top, rt = r.right, b = r.bottom;
    const float e = std::min(radius * 1.22f, std::min(RectW(r), RectH(r)) * 0.5f);
    const float d = e * 0.30f;     // control-point distance from the corner vertex
    auto bezier = [&sink](D2D1_POINT_2F c1, D2D1_POINT_2F c2, D2D1_POINT_2F end) {
        const D2D1_BEZIER_SEGMENT seg = D2D1::BezierSegment(c1, c2, end);
        sink->AddBezier(&seg);
    };
    sink->BeginFigure(D2D1::Point2F(l + e, t), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(rt - e, t));
    bezier(D2D1::Point2F(rt - d, t), D2D1::Point2F(rt, t + d), D2D1::Point2F(rt, t + e));
    sink->AddLine(D2D1::Point2F(rt, b - e));
    bezier(D2D1::Point2F(rt, b - d), D2D1::Point2F(rt - d, b), D2D1::Point2F(rt - e, b));
    sink->AddLine(D2D1::Point2F(l + e, b));
    bezier(D2D1::Point2F(l + d, b), D2D1::Point2F(l, b - d), D2D1::Point2F(l, b - e));
    sink->AddLine(D2D1::Point2F(l, t + e));
    bezier(D2D1::Point2F(l, t + d), D2D1::Point2F(l + d, t), D2D1::Point2F(l + e, t));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    return path;
}

ComPtr<ID2D1LinearGradientBrush> IosRenderer::LinearBrush(D2D1_POINT_2F a, D2D1_POINT_2F b, D2D1_COLOR_F c0, D2D1_COLOR_F c1) {
    ComPtr<ID2D1LinearGradientBrush> out;
    ID2D1RenderTarget* rt = ctx_.Get();
    const D2D1_GRADIENT_STOP stops[2] = {{0.0f, c0}, {1.0f, c1}};
    ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(rt->CreateGradientStopCollection(stops, 2, coll.Put()))) return out;
    rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(a, b), coll.Get(), out.Put());
    return out;
}

ComPtr<ID2D1RadialGradientBrush> IosRenderer::RadialBrush(D2D1_POINT_2F center, D2D1_POINT_2F originOffset, float rx, float ry,
                                                          const D2D1_GRADIENT_STOP* stops, UINT32 stopCount) {
    ComPtr<ID2D1RadialGradientBrush> out;
    ID2D1RenderTarget* rt = ctx_.Get();
    ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(rt->CreateGradientStopCollection(stops, stopCount, coll.Put()))) return out;
    rt->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(center, originOffset, rx, ry), coll.Get(), out.Put());
    return out;
}

void IosRenderer::FillGeometryColor(ID2D1Geometry* g, D2D1_COLOR_F c) {
    if (!g) return;
    brush_->SetColor(c);
    ctx_->FillGeometry(g, brush_.Get());
}

void IosRenderer::FillCapsule(const D2D1_RECT_F& r, D2D1_COLOR_F c) {
    brush_->SetColor(c);
    const float rad = RectH(r) * 0.5f;
    ctx_->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), brush_.Get());
}

void IosRenderer::StrokeCapsuleRim(const D2D1_RECT_F& r, float topAlpha, float bottomAlpha) {
    const D2D1_RECT_F in = R(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f);
    auto grad = LinearBrush(D2D1::Point2F(0.0f, in.top), D2D1::Point2F(0.0f, in.bottom), Rgb(0xFFFFFF, topAlpha),
                            Rgb(0xFFFFFF, bottomAlpha));
    if (!grad) return;
    const float rad = RectH(in) * 0.5f;
    ctx_->DrawRoundedRectangle(D2D1::RoundedRect(in, rad, rad), grad.Get(), 1.0f);
}

void IosRenderer::Label(const std::wstring& s, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, D2D1_COLOR_F color,
                        float alphaMul) {
    color.a *= alphaMul;
    if (!fmt || s.empty() || color.a <= 0.004f) return;
    brush_->SetColor(color);
    ctx_->DrawText(s.c_str(), static_cast<UINT32>(s.size()), fmt, r, brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP,
                   DWRITE_MEASURING_MODE_NATURAL);
}

void IosRenderer::DrawCard(const D2D1_RECT_F& r) {
    auto shape = Squircle(r, 22.0f);
    FillGeometryColor(shape.Get(), g_pal.cardFill);
    // 1 px inner rim light: bright at the top edge, fading to the bottom
    auto inner = Squircle(R(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), 21.5f);
    auto rim = LinearBrush(D2D1::Point2F(0.0f, r.top), D2D1::Point2F(0.0f, r.bottom), g_pal.cardRimTop, g_pal.cardRimBottom);
    if (inner && rim) ctx_->DrawGeometry(inner.Get(), rim.Get(), 1.0f);
}

void IosRenderer::DrawIcon(int kind, float cx, float cy, D2D1_COLOR_F color) {
    brush_->SetColor(color);
    ID2D1Brush* b = brush_.Get();
    const float sw = 1.8f;
    if (kind == 0) {   // opacity / tint: half-filled disc
        ctx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 8.0f, 8.0f), b, sw, roundStroke_.Get());
        ComPtr<ID2D1PathGeometry> half;
        if (SUCCEEDED(d2dFactory_->CreatePathGeometry(half.Put()))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(half->Open(sink.Put()))) {
                sink->BeginFigure(D2D1::Point2F(cx, cy - 8.0f), D2D1_FIGURE_BEGIN_FILLED);
                const D2D1_ARC_SEGMENT arc = D2D1::ArcSegment(D2D1::Point2F(cx, cy + 8.0f), D2D1::SizeF(8.0f, 8.0f), 0.0f,
                                                              D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL);
                sink->AddArc(&arc);
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                ctx_->FillGeometry(half.Get(), b);
            }
        }
    } else if (kind == 1) {   // blur depth: concentric rings fading outward
        ctx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.2f, 2.2f), b, sw, roundStroke_.Get());
        brush_->SetColor(WithAlpha(color, color.a * 0.75f));
        ctx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 5.4f, 5.4f), b, sw, roundStroke_.Get());
        brush_->SetColor(WithAlpha(color, color.a * 0.5f));
        ctx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 8.6f, 8.6f), b, sw, roundStroke_.Get());
    } else {                  // wave zoom: magnifier with a plus
        ctx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 1.5f, cy - 1.5f), 6.2f, 6.2f), b, sw, roundStroke_.Get());
        ctx_->DrawLine(D2D1::Point2F(cx + 3.0f, cy + 3.0f), D2D1::Point2F(cx + 8.4f, cy + 8.4f), b, sw + 0.4f,
                       roundStroke_.Get());
        ctx_->DrawLine(D2D1::Point2F(cx - 4.0f, cy - 1.5f), D2D1::Point2F(cx + 1.0f, cy - 1.5f), b, 1.4f, roundStroke_.Get());
        ctx_->DrawLine(D2D1::Point2F(cx - 1.5f, cy - 4.0f), D2D1::Point2F(cx - 1.5f, cy + 1.0f), b, 1.4f, roundStroke_.Get());
    }
}

void IosRenderer::DrawOrb(int orb, float cx, float cy, float radius) {
    const uint32_t rgb = OrbRgb(orb);
    const bool glass = (orb == 2);
    const float a = glass ? 0.42f : 1.0f;
    const D2D1_COLOR_F base = Rgb(rgb, a);

    {   // soft coloured glow under the orb
        const D2D1_GRADIENT_STOP stops[2] = {{0.0f, Rgb(rgb, glass ? 0.20f : 0.34f)}, {1.0f, Rgb(rgb, 0.0f)}};
        auto g = RadialBrush(D2D1::Point2F(cx, cy), D2D1::Point2F(0.0f, 0.0f), radius * 1.6f, radius * 1.6f, stops, 2);
        if (g) ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius * 1.6f, radius * 1.6f), g.Get());
    }
    {   // body: lit from the upper left
        const D2D1_GRADIENT_STOP stops[3] = {{0.0f, Mix(base, Rgb(0xFFFFFF, a), 0.50f)},
                                             {0.62f, base},
                                             {1.0f, Mix(base, Rgb(0x000000, a), 0.32f)}};
        auto g = RadialBrush(D2D1::Point2F(cx, cy), D2D1::Point2F(-radius * 0.30f, -radius * 0.36f), radius * 1.25f,
                             radius * 1.25f, stops, 3);
        if (g) ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), g.Get());
    }
    brush_->SetColor(glass ? Rgb(0xFFFFFF, 0.70f) : g_pal.orbRim);
    ctx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius - 0.5f, radius - 0.5f), brush_.Get(), 1.0f);

    brush_->SetColor(Rgb(0xFFFFFF, glass ? 0.45f : 0.30f));      // specular highlight
    ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - radius * 0.18f, cy - radius * 0.52f), radius * 0.52f, radius * 0.22f),
                      brush_.Get());

    if (orb == 4) {   // RGB cycler: a ring of hues around the orb
        const float rr = radius + 4.5f;
        for (int k = 0; k < 12; ++k) {
            const float a0 = (static_cast<float>(k) * 30.0f + 4.0f) * kPi / 180.0f;
            const float a1 = (static_cast<float>(k + 1) * 30.0f - 4.0f) * kPi / 180.0f;
            ComPtr<ID2D1PathGeometry> seg;
            if (FAILED(d2dFactory_->CreatePathGeometry(seg.Put()))) continue;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(seg->Open(sink.Put()))) continue;
            sink->BeginFigure(D2D1::Point2F(cx + rr * std::cos(a0), cy + rr * std::sin(a0)), D2D1_FIGURE_BEGIN_HOLLOW);
            const D2D1_ARC_SEGMENT arc = D2D1::ArcSegment(D2D1::Point2F(cx + rr * std::cos(a1), cy + rr * std::sin(a1)),
                                                          D2D1::SizeF(rr, rr), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                                          D2D1_ARC_SIZE_SMALL);
            sink->AddArc(&arc);
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            brush_->SetColor(Rgb(HsvToRgb(static_cast<float>(k) * 30.0f, 0.65f, 0.98f), 0.95f));
            ctx_->DrawGeometry(seg.Get(), brush_.Get(), 3.0f, roundStroke_.Get());
        }
    }
}

// =====================================================================================
// Scene
// =====================================================================================
void IosRenderer::Render() {
    if (!ctx_ || !targetBmp_) return;
    ctx_->BeginDraw();
    ctx_->SetTransform(D2D1::Matrix3x2F::Identity());
    ctx_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    DrawBackground();
    DrawHeader();
    DrawHero();
    DrawSliders();
    DrawOrbs();
    DrawActions();
    DrawFooter();
    DrawHomeIndicator();
    DrawClose();
    DrawIsland();          // last: it overlaps everything while expanded

    const HRESULT hr = ctx_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        deviceLost_ = true;
        return;
    }
    const HRESULT pr = swap_->Present(1, 0);
    if (pr == DXGI_ERROR_DEVICE_REMOVED || pr == DXGI_ERROR_DEVICE_RESET) deviceLost_ = true;
}

void IosRenderer::DrawBackground() {
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(R(0.5f, 0.5f, kWidthDip - 0.5f, kHeightDip - 0.5f), kCornerDip, kCornerDip);
    brush_->SetColor(g_pal.windowWash);
    ctx_->FillRoundedRectangle(rr, brush_.Get());

    // calm "aurora" glows
    ctx_->PushAxisAlignedClip(R(0.0f, 0.0f, kWidthDip, kHeightDip), D2D1_ANTIALIAS_MODE_ALIASED);
    const D2D1_GRADIENT_STOP a[2] = {{0.0f, g_pal.glowA}, {1.0f, WithAlpha(g_pal.glowA, 0.0f)}};
    if (auto g = RadialBrush(D2D1::Point2F(70.0f, 150.0f), D2D1::Point2F(0.0f, 0.0f), 230.0f, 230.0f, a, 2)) {
        ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(70.0f, 150.0f), 230.0f, 230.0f), g.Get());
    }
    const D2D1_GRADIENT_STOP b[2] = {{0.0f, g_pal.glowB}, {1.0f, WithAlpha(g_pal.glowB, 0.0f)}};
    if (auto g = RadialBrush(D2D1::Point2F(330.0f, 570.0f), D2D1::Point2F(0.0f, 0.0f), 250.0f, 250.0f, b, 2)) {
        ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(330.0f, 570.0f), 250.0f, 250.0f), g.Get());
    }
    ctx_->PopAxisAlignedClip();

    auto rim = LinearBrush(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, kHeightDip), g_pal.windowRimTop, g_pal.windowRimBottom);
    if (rim) ctx_->DrawRoundedRectangle(rr, rim.Get(), 1.0f);
}

void IosRenderer::DrawHeader() {
    Label(L"FrostDock", fTitle_.Get(), R(24.0f, 52.0f, 300.0f, 92.0f), g_pal.text);
    Label(L"Frosted glass for your taskbar", fSub_.Get(), R(24.0f, 92.0f, 356.0f, 112.0f), g_pal.textDim);
}

void IosRenderer::DrawHero() {
    const D2D1_RECT_F card = R(16.0f, 124.0f, 364.0f, 220.0f);
    DrawCard(card);

    // icon tile with a tiny dock glyph
    const D2D1_RECT_F tile = R(30.0f, 146.0f, 82.0f, 198.0f);
    auto tileShape = Squircle(tile, 13.0f);
    auto tileFill  = LinearBrush(D2D1::Point2F(tile.left, tile.top), D2D1::Point2F(tile.right, tile.bottom), Rgb(0x34D3C0),
                                 Rgb(0x3B82F6));
    if (tileShape && tileFill) ctx_->FillGeometry(tileShape.Get(), tileFill.Get());
    auto tileRim = Squircle(R(tile.left + 0.5f, tile.top + 0.5f, tile.right - 0.5f, tile.bottom - 0.5f), 12.5f);
    if (tileRim) {
        brush_->SetColor(Rgb(0xFFFFFF, 0.38f));
        ctx_->DrawGeometry(tileRim.Get(), brush_.Get(), 1.0f);
    }
    FillCapsule(R(38.0f, 170.0f, 74.0f, 186.0f), Rgb(0xFFFFFF, 0.92f));
    const uint32_t dots[3] = {0xFF6B6B, 0xFFD166, 0x4ADE80};
    for (int i = 0; i < 3; ++i) {
        brush_->SetColor(Rgb(dots[i]));
        ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(47.0f + 9.0f * static_cast<float>(i), 178.0f), 3.0f, 3.0f), brush_.Get());
    }

    Label(L"Transform Windows System", fCardTitle_.Get(), R(96.0f, 142.0f, 262.0f, 180.0f), g_pal.text);
    D2D1_COLOR_F sub = g_pal.textDim;
    if (sys_ == SystemState::Active) sub = Mix(g_pal.textDim, g_pal.green, 0.8f);
    Label(statusText_, fCardSub_.Get(), R(96.0f, 182.0f, 262.0f, 200.0f), sub);

    // hero pill switch
    const D2D1_RECT_F sw = ctrl_[kSwitch].rect;
    const float pos = switchPos_.Value();
    FillCapsule(sw, Mix(g_pal.switchOff, g_pal.green, Clamp01(pos)));
    const float inset = 4.0f;
    const float d = RectH(sw) - inset * 2.0f;                       // knob diameter
    const float knobW = d + 9.0f * Clamp01(switchStretch_.Value()); // the knob stretches while pressed
    const float kx = Lerp(sw.left + inset, sw.right - inset - knobW, pos);
    const D2D1_RECT_F knob = R(kx, sw.top + inset, kx + knobW, sw.bottom - inset);
    FillCapsule(R(knob.left - 1.0f, knob.top + 2.0f, knob.right + 1.0f, knob.bottom + 3.0f), Rgb(0x000000, 0.22f));
    FillCapsule(knob, Rgb(0xFFFFFF, 1.0f));
}

void IosRenderer::DrawSliders() {
    DrawCard(R(16.0f, 232.0f, 364.0f, 418.0f));
    const uint32_t pct[3] = {cfg_.glassOpacity, cfg_.blurDepth, cfg_.waveZoom};

    for (int i = 0; i < 3; ++i) {
        const Control& c = ctrl_[kSlider0 + i];
        const float press = c.press.Value();
        const float hov = c.hover.Value();
        const float grow = 2.5f * press;                           // iOS-style swell while held
        const D2D1_RECT_F r = R(c.rect.left - grow, c.rect.top - grow * 0.8f, c.rect.right + grow, c.rect.bottom + grow * 0.8f);
        const float w = RectW(r), h = RectH(r);

        FillCapsule(r, WithAlpha(g_pal.track, std::min(1.0f, g_pal.track.a + 0.05f * hov)));

        const float v = Clamp01(sliderVal_[i].Value());
        const float fillW = std::min(w, std::max(h, v * w));      // never narrower than a circle
        const D2D1_RECT_F fr = R(r.left, r.top, r.left + fillW, r.bottom);
        FillCapsule(fr, g_pal.fill);

        const float cy = (r.top + r.bottom) * 0.5f;
        const std::wstring value = std::to_wstring(pct[i]) + L"%";
        auto content = [&](D2D1_COLOR_F col) {
            DrawIcon(i, r.left + 28.0f, cy, col);
            Label(kSliderNames[i], fSlider_.Get(), R(r.left + 50.0f, r.top, r.right - 70.0f, r.bottom), col);
            Label(value, fSliderVal_.Get(), R(r.right - 74.0f, r.top, r.right - 16.0f, r.bottom), col);
        };
        // two-tone ink: dark on the bright fill, light on the empty track
        ctx_->PushAxisAlignedClip(fr, D2D1_ANTIALIAS_MODE_ALIASED);
        content(g_pal.fillInk);
        ctx_->PopAxisAlignedClip();
        ctx_->PushAxisAlignedClip(R(fr.right, r.top, r.right, r.bottom), D2D1_ANTIALIAS_MODE_ALIASED);
        content(g_pal.trackInk);
        ctx_->PopAxisAlignedClip();
    }
}

void IosRenderer::DrawOrbs() {
    DrawCard(R(16.0f, 430.0f, 364.0f, 534.0f));
    Label(L"Glass Style", fCaption_.Get(), R(30.0f, 440.0f, 250.0f, 458.0f), g_pal.textDim);

    for (int o = 0; o < 5; ++o) {
        DrawOrb(o, OrbCenterX(o), kOrbY, 22.0f * orbScale_[o].Value());
    }

    // selection ring glides between orbs on its own spring
    brush_->SetColor(WithAlpha(g_pal.text, 0.95f));
    ctx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(selectorX_.Value(), kOrbY), 31.0f, 31.0f), brush_.Get(), 2.2f);

    Label(PresetDisplayName(), fMini_.Get(), R(30.0f, 512.0f, 350.0f, 528.0f), g_pal.textDim);
}

void IosRenderer::DrawActions() {
    struct Btn {
        int          id;
        const wchar_t* text;
    };
    const Btn buttons[2] = {{kBtnMac, L"macOS Default"}, {kBtnRestore, L"Restore OS"}};
    for (const Btn& b : buttons) {
        const Control& c = ctrl_[b.id];
        const float press = c.press.Value();
        const float hov = c.hover.Value();
        const D2D1_RECT_F r = ScaledAboutCenter(c.rect, 1.0f - 0.045f * press);

        const bool red = (b.id == kBtnRestore);
        D2D1_COLOR_F fill = red ? g_pal.redBtn : g_pal.glassBtn;
        fill.a = std::min(1.0f, fill.a + 0.08f * hov);
        FillCapsule(r, fill);
        StrokeCapsuleRim(r, red ? 0.20f : 0.32f, 0.06f);
        Label(b.text, fButton_.Get(), r, red ? g_pal.redInk : g_pal.text);
    }
}

void IosRenderer::DrawFooter() {
    const Control& c = ctrl_[kFooter];
    const float hov = c.hover.Value();
    const float press = c.press.Value();
    const D2D1_RECT_F r = ScaledAboutCenter(c.rect, 1.0f - 0.03f * press);
    D2D1_COLOR_F fill = g_pal.cardFill;
    fill.a = std::min(1.0f, fill.a + 0.07f * hov);
    FillCapsule(r, fill);
    StrokeCapsuleRim(r, 0.18f, 0.04f);

    std::wstring text = L"By ";
    text += kAuthorName;
    text += L" (";
    text += kAuthorHandle;
    text += L") \u00B7 GitHub";
    Label(text, fFooter_.Get(), r, Mix(g_pal.textDim, g_pal.text, hov));
}

void IosRenderer::DrawClose() {
    const Control& c = ctrl_[kClose];
    const float hov = c.hover.Value();
    const float cx = (c.rect.left + c.rect.right) * 0.5f, cy = (c.rect.top + c.rect.bottom) * 0.5f;
    brush_->SetColor(WithAlpha(g_pal.cardFill, std::min(1.0f, g_pal.cardFill.a + 0.10f + 0.10f * hov)));
    ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 12.0f, 12.0f), brush_.Get());
    brush_->SetColor(Mix(g_pal.textDim, g_pal.text, hov));
    ctx_->DrawLine(D2D1::Point2F(cx - 3.8f, cy - 3.8f), D2D1::Point2F(cx + 3.8f, cy + 3.8f), brush_.Get(), 1.8f, roundStroke_.Get());
    ctx_->DrawLine(D2D1::Point2F(cx - 3.8f, cy + 3.8f), D2D1::Point2F(cx + 3.8f, cy - 3.8f), brush_.Get(), 1.8f, roundStroke_.Get());
}

void IosRenderer::DrawHomeIndicator() {
    FillCapsule(R(123.0f, 648.0f, 257.0f, 653.0f), WithAlpha(g_pal.text, 0.32f));
}

void IosRenderer::DrawIsland() {
    const D2D1_RECT_F r = IslandRect();
    const float w = RectW(r), h = RectH(r);
    const float rad = h * 0.5f;

    brush_->SetColor(Rgb(0x000000, 0.97f));
    ctx_->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), brush_.Get());
    brush_->SetColor(Rgb(0xFFFFFF, dark_ ? 0.10f : 0.06f));
    ctx_->DrawRoundedRectangle(D2D1::RoundedRect(R(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), rad, rad),
                               brush_.Get(), 1.0f);

    ctx_->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float cy = (r.top + r.bottom) * 0.5f;
    const float white = 1.0f;

    // ---- rest: glowing status dot + label ------------------------------------------------
    const float aRest = Clamp01(islandAlpha_[0].Value());
    if (aRest > 0.01f) {
        D2D1_COLOR_F dot = Mix(Rgb(0x8E8E93), g_pal.green, Clamp01(statusGlow_.Value()));
        const wchar_t* label = (sys_ == SystemState::Active) ? L"System Active" : L"Stock OS";
        if (sys_ == SystemState::Busy) {
            const float pulse = 0.55f + 0.45f * std::sin(static_cast<float>(GetTickCount64() % 1200ULL) / 1200.0f * 2.0f * kPi);
            dot = Mix(Rgb(0xFF9F0A, 0.45f), Rgb(0xFF9F0A, 1.0f), pulse);
            label = L"Working\u2026";
        }
        const float dx = r.left + 20.0f;
        const D2D1_GRADIENT_STOP glow[2] = {{0.0f, WithAlpha(dot, 0.55f * aRest)}, {1.0f, WithAlpha(dot, 0.0f)}};
        if (auto g = RadialBrush(D2D1::Point2F(dx, cy), D2D1::Point2F(0.0f, 0.0f), 11.0f, 11.0f, glow, 2)) {
            ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, cy), 11.0f, 11.0f), g.Get());
        }
        brush_->SetColor(WithAlpha(dot, dot.a * aRest));
        ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, cy), 4.0f, 4.0f), brush_.Get());
        Label(label, fIslandL_.Get(), R(r.left + 33.0f, r.top, r.right - 8.0f, r.bottom), Rgb(0xFFFFFF, 0.92f), aRest);
    }

    // ---- credits pill ----------------------------------------------------------------------
    const float aCredits = Clamp01(islandAlpha_[1].Value());
    if (aCredits > 0.01f) {
        std::wstring text = L"by ";
        text += kAuthorName;
        text += L" (@";
        text += kAuthorHandle;
        text += L")";
        Label(text, fIslandC_.Get(), r, Rgb(0xFFFFFF, 0.94f), aCredits);
    }

    // ---- live feedback ---------------------------------------------------------------------
    const float aFb = Clamp01(islandAlpha_[2].Value());
    if (aFb > 0.01f) {
        float x = r.left + 18.0f;
        if (fb_.showOrb) {
            brush_->SetColor(Rgb(fb_.orbRgb, aFb));
            ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + 9.0f, cy), 9.0f, 9.0f), brush_.Get());
            brush_->SetColor(Rgb(0xFFFFFF, 0.40f * aFb));
            ctx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x + 9.0f, cy), 8.5f, 8.5f), brush_.Get(), 1.0f);
            x += 28.0f;
        }
        const bool meter = fb_.progress >= 0.0f;
        const float bottom = meter ? r.bottom - 5.0f : r.bottom;
        Label(fb_.title, fIslandL_.Get(), R(x, r.top, r.right - 78.0f, bottom), Rgb(0xFFFFFF, white), aFb);
        Label(fb_.value, fIslandR_.Get(), R(r.right - 82.0f, r.top, r.right - 18.0f, bottom), Rgb(0xFFFFFF, 0.70f), aFb);
        if (meter) {
            const D2D1_RECT_F bar = R(r.left + 18.0f, r.bottom - 9.0f, r.right - 18.0f, r.bottom - 6.0f);
            FillCapsule(bar, Rgb(0xFFFFFF, 0.18f * aFb));
            const float fw = std::max(3.0f, RectW(bar) * Clamp01(fb_.progress));
            FillCapsule(R(bar.left, bar.top, bar.left + fw, bar.bottom), Rgb(0xFFFFFF, 0.92f * aFb));
        }
    }
    ctx_->PopAxisAlignedClip();
    (void)w;
}

}  // namespace frostdock::ui
