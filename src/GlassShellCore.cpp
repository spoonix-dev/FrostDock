// GlassShellCore.cpp - FrostDock
// Copyright (c) 2026 Mustafa Al-Aqrawi (spoonix-dev) - MIT License
// https://github.com/spoonix-dev/FrostDock
//
// In-process COM "Shell Service Object" loaded by explorer.exe itself, so there is no
// standalone background .exe and no extra process RAM.
//
// What it does inside explorer.exe
//   * Shell_TrayWnd / Shell_SecondaryTrayWnd : acrylic (or clear) glass through
//     SetWindowCompositionAttribute, DWMWCP_ROUND + specular border colour through
//     DwmSetWindowAttribute.
//   * Floating pills: UI Automation (UIAutomationCore) measures the real taskbar
//     buttons; the tray window is clipped (SetWindowRgn) to centred rounded pills, and a
//     click-through layered window draws a 1 px anti-aliased specular rim around them.
//   * Hover wave: a spring-physics fisheye (SpringPhysics.hpp) drives DWM thumbnails of
//     each taskbar button, drawn magnified on a click-through glass overlay at 120 fps.
//     Pressing a magnified icon replays the click to the real taskbar button.
//   * IPC: Global\SpoonixGlassDock_UpdateEvent  -> reload HKCU config, re-apply live
//          Global\SpoonixGlassDock_UnloadEvent  -> restore stock taskbar, stop, unload
//
// Threading: everything runs on ONE worker thread we own (never on explorer's UI thread),
// and nothing in explorer ever waits on that thread.
#include "SharedConfig.hpp"
#include "SpringPhysics.hpp"

#include <objbase.h>
#include <ocidl.h>
#include <docobj.h>
#include <dwmapi.h>
#include <UIAutomationClient.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include <string.h>
#include <wchar.h>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uiautomationcore.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")

namespace frostdock {
namespace {

// ====================================================================================
// Constants
// ====================================================================================
constexpr GUID kCgidShellServiceObject =
    {0x000214D2, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
constexpr GUID kClsidCUIAutomation =
    {0xff48dba4, 0x60ef, 0x4201, {0xaa, 0x87, 0x54, 0x10, 0x3e, 0xef, 0x59, 0x4e}};

constexpr DWORD kSsoOpen  = 2;   // OLECMDID_NEW  : explorer starts the service object
constexpr DWORD kSsoClose = 3;   // OLECMDID_SAVE : explorer shuts it down

constexpr HRESULT kSelfRegEClass = static_cast<HRESULT>(0x80040201L);   // SELFREG_E_CLASS

// DWM attributes (numeric so older SDKs still compile).
constexpr DWORD kDwmaWindowCornerPreference = 33;   // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD kDwmaBorderColor            = 34;   // DWMWA_BORDER_COLOR
constexpr DWORD kDwmaSystemBackdropType     = 38;   // DWMWA_SYSTEMBACKDROP_TYPE
constexpr DWORD kCornerDefault              = 0;    // DWMWCP_DEFAULT
constexpr DWORD kCornerDoNotRound           = 1;    // DWMWCP_DONOTROUND
constexpr DWORD kCornerRound                = 2;    // DWMWCP_ROUND
constexpr DWORD kBackdropNone               = 1;    // DWMSBT_NONE
constexpr DWORD kColorDefault               = 0xFFFFFFFFu;   // DWMWA_COLOR_DEFAULT

// SetWindowCompositionAttribute
struct AccentPolicy {
    int      accentState;
    int      accentFlags;
    uint32_t gradientColor;   // 0xAABBGGRR
    int      animationId;
};
struct WinCompAttrData {
    int    attribute;
    void*  data;
    SIZE_T size;
};
constexpr int kWcaAccentPolicy           = 19;
constexpr int kAccentDisabled            = 0;
constexpr int kAccentTransparentGradient = 2;
constexpr int kAccentAcrylicBlurBehind   = 4;
using SetWindowCompositionAttributeFn = BOOL(WINAPI*)(HWND, WinCompAttrData*);

constexpr DWORD kTimerHighResolution = 0x00000002;   // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION

constexpr wchar_t kOverlayClass[] = L"FrostDockWaveHost";
constexpr wchar_t kRimClass[]     = L"FrostDockRimHost";

constexpr ULONGLONG kStyleIntervalMs  = 250;      // re-assert glass (Start menu etc. reset it)
constexpr ULONGLONG kLayoutIntervalMs = 1000;     // UI Automation re-scan
constexpr ULONGLONG kGiveUpMs         = 90000;    // never saw Shell_TrayWnd in this process
constexpr LONGLONG  kIdleTickUs       = 50000;    // 20 Hz pointer poll while idle
constexpr LONGLONG  kFrameTickUs      = 8333;     // 120 fps while the wave is alive
constexpr float     kCornerFraction   = 0.36f;    // pill corner radius / pill height

constexpr size_t kNoSlot = static_cast<size_t>(-1);

// ====================================================================================
// Small helpers
// ====================================================================================
template <class T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&)            = delete;
    ComPtr& operator=(const ComPtr&) = delete;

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

private:
    T* p_ = nullptr;
};

bool SameRect(const RECT& a, const RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

bool SameRects(const std::vector<RECT>& a, const std::vector<RECT>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (!SameRect(a[i], b[i])) return false;
    }
    return true;
}

int CornerRadius(int pillHeight) {
    return std::max(4, static_cast<int>(static_cast<float>(pillHeight) * kCornerFraction));
}

float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

bool IsExplorerProcess() {
    wchar_t path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;
    const wchar_t* base = wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    return _wcsicmp(base, L"explorer.exe") == 0;
}

// Light 1 px specular colour derived from the tint (used for DWM's border colour).
COLORREF SpecularColorRef(const Config& c) {
    const uint32_t r = (c.tintRgb >> 16) & 0xFFu;
    const uint32_t g = (c.tintRgb >> 8) & 0xFFu;
    const uint32_t b = c.tintRgb & 0xFFu;
    return RGB((r * 35u + 255u * 65u) / 100u, (g * 35u + 255u * 65u) / 100u, (b * 35u + 255u * 65u) / 100u);
}

bool TintIsLight(const Config& c) {
    const float r = static_cast<float>((c.tintRgb >> 16) & 0xFFu);
    const float g = static_cast<float>((c.tintRgb >> 8) & 0xFFu);
    const float b = static_cast<float>(c.tintRgb & 0xFFu);
    const float lum = (0.2126f * r + 0.7152f * g + 0.0722f * b) / 255.0f;
    return lum > 0.6f && c.glassOpacity > 15;
}

// ====================================================================================
// Process-wide state shared by the COM front end and the worker thread
// ====================================================================================
HMODULE            g_module = nullptr;
std::atomic<long>  g_liveObjects{0};          // COM objects alive
std::atomic<long>  g_serverLocks{0};          // IClassFactory::LockServer
std::atomic<bool>  g_workerRunning{false};
SRWLOCK            g_lock = SRWLOCK_INIT;     // guards the three handles below
HANDLE             g_stopEvent   = nullptr;   // internal: explorer is shutting down
HANDLE             g_updateEvent = nullptr;   // Global\SpoonixGlassDock_UpdateEvent
HANDLE             g_unloadEvent = nullptr;   // Global\SpoonixGlassDock_UnloadEvent

LRESULT CALLBACK OverlayProc(HWND, UINT, WPARAM, LPARAM);

// ====================================================================================
// Engine: owns the taskbar styling, the layout scan, the wave and the rim.
// Lives entirely on the worker thread.
// ====================================================================================
class Engine {
public:
    Engine() : clock_(0.05) {}
    ~Engine() { Teardown(); }
    Engine(const Engine&)            = delete;
    Engine& operator=(const Engine&) = delete;

    void Run();                          // blocks until stop / unload / nothing to do
    void ForwardPress(UINT message);     // called by the overlay window procedure

private:
    struct Layout {
        RECT              tray{};
        std::vector<RECT> pills;         // screen coordinates, merged, left to right
        RECT              dock{};        // bounds of the icon cluster
        std::vector<RECT> slots;         // magnifiable taskbar buttons (screen coordinates)
        float             pitch = 48.0f;
        bool              hasDock = false;
    };

    // lifecycle
    bool Init();
    void Teardown();
    void PumpMessages();

    // events
    void OnUpdate();
    bool OnTimer();                      // false -> give up and unload

    // timer
    void ArmTimerUs(LONGLONG microseconds);
    void CancelTimer();

    // taskbar discovery + styling
    bool AcquireTray();
    void CollectSecondaries();
    void ApplyAccent(HWND h, int state, uint32_t abgr);
    void ApplyDwmAttributes(HWND h);
    void ApplyStyleAll();
    void RestoreStock();

    // layout
    bool CollectButtons(std::vector<RECT>& out);
    bool ScanLayout(Layout& out);
    void RefreshLayout();
    void ApplyRegion();

    // rim
    void RenderRim();
    void RaiseRim();

    // wave
    bool   PointerNearDock(const POINT& pt) const;
    size_t SlotAt(const POINT& pt) const;
    void   UpdateWave(double dt);
    void   BeginWave();
    void   EndWave();
    void   RenderWave();

    // state
    Config cfg_{};
    FrameClock clock_;
    DockWave   wave_;
    Layout     layout_;
    bool       haveLayout_   = false;
    bool       layoutDirty_  = true;
    bool       everHadTray_  = false;
    ULONGLONG  startTick_    = 0;
    ULONGLONG  lastStyleTick_  = 0;
    ULONGLONG  lastLayoutTick_ = 0;

    HWND tray_   = nullptr;
    HWND notify_ = nullptr;
    std::vector<HWND> secondaries_;

    HWND overlay_ = nullptr;             // glass host for the DWM thumbnails
    HWND rim_     = nullptr;             // layered, click-through specular rim
    bool classesRegistered_ = false;

    HANDLE hTimer_ = nullptr;
    SetWindowCompositionAttributeFn setWca_ = nullptr;

    bool comInit_ = false;
    ComPtr<IUIAutomation>          uia_;
    ComPtr<IUIAutomationCondition> buttonCond_;

    // wave runtime
    bool                  waveOn_      = false;
    bool                  passthrough_ = false;   // a press is being replayed to the taskbar
    bool                  prevLeftDown_ = false;
    std::vector<HTHUMBNAIL> thumbs_;
    std::vector<char>       slotVisible_;
};

// ------------------------------------------------------------------------------------
// Overlay window procedure
// ------------------------------------------------------------------------------------
LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCREATE: {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            break;
        }
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND: {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(reinterpret_cast<HDC>(wp), &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            return 1;                       // black on a glass sheet == fully transparent
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN: {
            auto* engine = reinterpret_cast<Engine*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (engine) engine->ForwardPress(msg);
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ------------------------------------------------------------------------------------
// Lifecycle
// ------------------------------------------------------------------------------------
bool Engine::Init() {
    cfg_ = LoadConfig();
    wave_.SetMaxScale(MaxWaveScale(cfg_));

    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        setWca_ = reinterpret_cast<SetWindowCompositionAttributeFn>(
            GetProcAddress(user32, "SetWindowCompositionAttribute"));
    }

    // UI Automation needs COM on this thread. Failure is not fatal: without it we fall back
    // to full-width glass (no pills, no wave).
    comInit_ = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    if (comInit_) {
        const HRESULT hr = CoCreateInstance(kClsidCUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                            __uuidof(IUIAutomation),
                                            reinterpret_cast<void**>(uia_.Put()));
        if (SUCCEEDED(hr) && uia_) {
            VARIANT v;
            VariantInit(&v);
            v.vt   = VT_I4;
            v.lVal = UIA_ButtonControlTypeId;
            uia_->CreatePropertyCondition(UIA_ControlTypePropertyId, v, buttonCond_.Put());
        }
    }

    hTimer_ = CreateWaitableTimerExW(nullptr, nullptr, kTimerHighResolution, TIMER_ALL_ACCESS);
    if (!hTimer_) hTimer_ = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    if (!hTimer_) return false;

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = OverlayProc;
    wc.hInstance     = g_module;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kOverlayClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    WNDCLASSEXW rc{};
    rc.cbSize        = sizeof(rc);
    rc.lpfnWndProc   = DefWindowProcW;
    rc.hInstance     = g_module;
    rc.lpszClassName = kRimClass;
    if (!RegisterClassExW(&rc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    classesRegistered_ = true;

    overlay_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kOverlayClass,
                               L"FrostDock Wave", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_module, this);
    rim_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                           kRimClass, L"FrostDock Rim", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_module, nullptr);
    if (!overlay_ || !rim_) return false;

    // Glass sheet: GDI black becomes transparent, DWM thumbnails keep their own alpha.
    const MARGINS sheet = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(overlay_, &sheet);
    DWORD v = kCornerDoNotRound;
    DwmSetWindowAttribute(overlay_, kDwmaWindowCornerPreference, &v, sizeof(v));
    v = kBackdropNone;
    DwmSetWindowAttribute(overlay_, kDwmaSystemBackdropType, &v, sizeof(v));
    return true;
}

void Engine::Teardown() {
    EndWave();
    if (overlay_) {
        DestroyWindow(overlay_);
        overlay_ = nullptr;
    }
    if (rim_) {
        DestroyWindow(rim_);
        rim_ = nullptr;
    }
    if (classesRegistered_) {
        UnregisterClassW(kOverlayClass, g_module);
        UnregisterClassW(kRimClass, g_module);
        classesRegistered_ = false;
    }
    buttonCond_.Reset();
    uia_.Reset();
    if (hTimer_) {
        CancelWaitableTimer(hTimer_);
        CloseHandle(hTimer_);
        hTimer_ = nullptr;
    }
    if (comInit_) {
        CoUninitialize();
        comInit_ = false;
    }
}

void Engine::PumpMessages() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void Engine::Run() {
    if (!Init()) return;
    startTick_ = GetTickCount64();
    clock_.Reset();
    if (cfg_.enabled) ArmTimerUs(1000);

    for (;;) {
        // The event globals are created before this thread starts and closed by the thread
        // entry point only after Run() returns, so they stay valid for the whole loop.
        HANDLE handles[4] = {g_stopEvent, g_unloadEvent, g_updateEvent, hTimer_};
        const DWORD r = MsgWaitForMultipleObjectsEx(4, handles, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);

        if (r == WAIT_OBJECT_0) {            // explorer is shutting down: leave it alone
            return;
        }
        if (r == WAIT_OBJECT_0 + 1) {        // "Restore OS": revert everything, then unload
            RestoreStock();
            return;
        }
        if (r == WAIT_OBJECT_0 + 2) {
            OnUpdate();
        } else if (r == WAIT_OBJECT_0 + 3) {
            if (!OnTimer()) {
                RestoreStock();
                return;
            }
        } else if (r == WAIT_OBJECT_0 + 4) {
            PumpMessages();
        } else {
            return;                          // WAIT_FAILED / abandoned
        }
    }
}

// ------------------------------------------------------------------------------------
// Timer + events
// ------------------------------------------------------------------------------------
void Engine::ArmTimerUs(LONGLONG microseconds) {
    if (!hTimer_) return;
    LARGE_INTEGER due;
    due.QuadPart = -microseconds * 10;       // relative, 100 ns units
    SetWaitableTimer(hTimer_, &due, 0, nullptr, nullptr, FALSE);
}

void Engine::CancelTimer() {
    if (hTimer_) CancelWaitableTimer(hTimer_);
}

void Engine::OnUpdate() {
    cfg_ = LoadConfig();
    wave_.SetMaxScale(MaxWaveScale(cfg_));
    layoutDirty_ = true;
    if (!cfg_.enabled) {
        RestoreStock();                      // stay resident but dormant: zero CPU
        CancelTimer();
        return;
    }
    RenderRim();                             // colours may have changed
    ArmTimerUs(1000);
}

bool Engine::OnTimer() {
    const ULONGLONG now = GetTickCount64();
    const double dt = clock_.Tick();

    if (!cfg_.enabled) return true;

    if (!tray_ || !IsWindow(tray_)) {
        if (!AcquireTray()) {
            if (!everHadTray_ && now - startTick_ > kGiveUpMs) return false;   // not the shell process
            ArmTimerUs(250000);
            return true;
        }
    }

    if (now - lastStyleTick_ >= kStyleIntervalMs) {
        ApplyStyleAll();
        lastStyleTick_ = now;
    }
    if (layoutDirty_ || (!waveOn_ && now - lastLayoutTick_ >= kLayoutIntervalMs)) {
        RefreshLayout();
        lastLayoutTick_ = now;
    }

    UpdateWave(dt);
    ArmTimerUs(waveOn_ ? kFrameTickUs : kIdleTickUs);
    return true;
}

// ------------------------------------------------------------------------------------
// Taskbar discovery + glass
// ------------------------------------------------------------------------------------
bool Engine::AcquireTray() {
    HWND h = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!h) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) return false;      // another explorer.exe instance

    tray_   = h;
    notify_ = FindWindowExW(h, nullptr, L"TrayNotifyWnd", nullptr);
    everHadTray_ = true;
    haveLayout_  = false;
    layout_      = Layout{};
    layoutDirty_ = true;
    lastStyleTick_ = 0;
    return true;
}

BOOL CALLBACK EnumSecondaryProc(HWND h, LPARAM lp) {
    wchar_t cls[64] = {};
    if (GetClassNameW(h, cls, 64) > 0 && wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) reinterpret_cast<std::vector<HWND>*>(lp)->push_back(h);
    }
    return TRUE;
}

void Engine::CollectSecondaries() {
    secondaries_.clear();
    EnumWindows(EnumSecondaryProc, reinterpret_cast<LPARAM>(&secondaries_));
}

void Engine::ApplyAccent(HWND h, int state, uint32_t abgr) {
    if (!h || !setWca_) return;
    AccentPolicy policy{state, 2, abgr, 0};
    WinCompAttrData data{kWcaAccentPolicy, &policy, sizeof(policy)};
    setWca_(h, &data);
}

void Engine::ApplyDwmAttributes(HWND h) {
    DWORD corner = kCornerRound;
    DwmSetWindowAttribute(h, kDwmaWindowCornerPreference, &corner, sizeof(corner));
    const COLORREF border = SpecularColorRef(cfg_);
    DwmSetWindowAttribute(h, kDwmaBorderColor, &border, sizeof(border));
}

void Engine::ApplyStyleAll() {
    const int      state = UsesAcrylic(cfg_) ? kAccentAcrylicBlurBehind : kAccentTransparentGradient;
    const uint32_t abgr  = AccentAbgr(cfg_);

    ApplyAccent(tray_, state, abgr);
    ApplyDwmAttributes(tray_);

    CollectSecondaries();
    for (HWND h : secondaries_) {
        ApplyAccent(h, state, abgr);
        ApplyDwmAttributes(h);
    }
}

void Engine::RestoreStock() {
    EndWave();
    if (overlay_) ShowWindow(overlay_, SW_HIDE);
    if (rim_) ShowWindow(rim_, SW_HIDE);

    std::vector<HWND> all;
    if (tray_ && IsWindow(tray_)) all.push_back(tray_);
    CollectSecondaries();
    all.insert(all.end(), secondaries_.begin(), secondaries_.end());

    for (HWND h : all) {
        ApplyAccent(h, kAccentDisabled, 0);
        const DWORD corner = kCornerDefault;
        DwmSetWindowAttribute(h, kDwmaWindowCornerPreference, &corner, sizeof(corner));
        const DWORD border = kColorDefault;
        DwmSetWindowAttribute(h, kDwmaBorderColor, &border, sizeof(border));
        SetWindowRgn(h, nullptr, TRUE);
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_FRAME);
    }
    haveLayout_  = false;
    layout_      = Layout{};
    layoutDirty_ = true;
}

// ------------------------------------------------------------------------------------
// Layout: UI Automation -> clusters -> floating pills
// ------------------------------------------------------------------------------------
bool Engine::CollectButtons(std::vector<RECT>& out) {
    if (!uia_ || !buttonCond_ || !tray_) return false;

    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia_->ElementFromHandle(tray_, root.Put())) || !root) return false;

    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(root->FindAll(TreeScope_Descendants, buttonCond_.Get(), found.Put())) || !found) return false;

    int count = 0;
    if (FAILED(found->get_Length(&count))) return false;

    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(found->GetElement(i, el.Put())) || !el) continue;

        BOOL offscreen = FALSE;
        el->get_CurrentIsOffscreen(&offscreen);
        if (offscreen) continue;

        RECT r{};
        if (FAILED(el->get_CurrentBoundingRectangle(&r))) continue;
        if (r.right <= r.left || r.bottom <= r.top) continue;
        out.push_back(r);
    }
    return true;
}

bool Engine::ScanLayout(Layout& out) {
    RECT tr{};
    if (!tray_ || !GetWindowRect(tray_, &tr)) return false;
    const int barH = static_cast<int>(tr.bottom - tr.top);
    const int barW = static_cast<int>(tr.right - tr.left);
    if (barH < 20 || barW < 200) return false;       // vertical / tiny taskbar: leave stock
    out.tray = tr;

    struct Item {
        RECT r;
        bool waveable;
    };
    std::vector<Item> items;

    std::vector<RECT> buttons;
    CollectButtons(buttons);
    for (const RECT& b : buttons) {
        RECT clipped{};
        if (!IntersectRect(&clipped, &b, &tr)) continue;
        const int w = static_cast<int>(b.right - b.left);
        const int h = static_cast<int>(b.bottom - b.top);
        if (w > barW / 2) continue;                  // containers, not buttons
        const bool iconSized = w >= barH * 55 / 100 && w <= barH * 3 / 2 && h >= barH * 50 / 100;
        items.push_back({clipped, iconSized});
    }
    if (notify_ && IsWindowVisible(notify_)) {
        RECT nr{};
        if (GetWindowRect(notify_, &nr) && nr.right > nr.left && (nr.right - nr.left) < barW / 2) {
            items.push_back({nr, false});
        }
    }
    if (items.empty()) return false;

    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.r.left < b.r.left; });

    // Cluster neighbouring buttons: a gap wider than ~0.6 bar heights starts a new pill.
    struct Cluster {
        RECT              bounds;
        std::vector<RECT> wave;
    };
    const int gap = std::max(14, barH * 60 / 100);
    std::vector<Cluster> clusters;
    for (const Item& it : items) {
        if (clusters.empty() || it.r.left - clusters.back().bounds.right > gap) {
            clusters.push_back(Cluster{it.r, {}});
        } else {
            RECT& b = clusters.back().bounds;
            b.left   = std::min(b.left, it.r.left);
            b.top    = std::min(b.top, it.r.top);
            b.right  = std::max(b.right, it.r.right);
            b.bottom = std::max(b.bottom, it.r.bottom);
        }
        if (it.waveable) clusters.back().wave.push_back(it.r);
    }

    // The dock is the cluster with the most icon-sized buttons (ties: closest to centre).
    const Cluster* dock = nullptr;
    const LONG trayMid = (tr.left + tr.right) / 2;
    for (const Cluster& c : clusters) {
        if (c.wave.empty()) continue;
        if (!dock || c.wave.size() > dock->wave.size() ||
            (c.wave.size() == dock->wave.size() &&
             std::labs((c.bounds.left + c.bounds.right) / 2 - trayMid) <
                 std::labs((dock->bounds.left + dock->bounds.right) / 2 - trayMid))) {
            dock = &c;
        }
    }

    // Pills: padded cluster bounds, inset top/bottom so the glass floats off the screen edge.
    const int padX  = std::max(8, barH * 22 / 100);
    const int inset = std::max(3, barH * 9 / 100);
    std::vector<RECT> merged;
    for (const Cluster& c : clusters) {
        RECT p{};
        p.left   = std::max<LONG>(tr.left, c.bounds.left - padX);
        p.right  = std::min<LONG>(tr.right, c.bounds.right + padX);
        p.top    = tr.top + inset;
        p.bottom = tr.bottom - inset;
        if (!merged.empty() && p.left <= merged.back().right + 2) {
            merged.back().right = std::max(merged.back().right, p.right);
        } else {
            merged.push_back(p);
        }
    }
    out.pills = std::move(merged);

    out.slots.clear();
    out.hasDock = false;
    if (dock) {
        out.hasDock = true;
        out.dock    = dock->bounds;
        out.slots   = dock->wave;
        if (out.slots.size() >= 2) {
            const float first = (out.slots.front().left + out.slots.front().right) * 0.5f;
            const float last  = (out.slots.back().left + out.slots.back().right) * 0.5f;
            out.pitch = (last - first) / static_cast<float>(out.slots.size() - 1);
        } else {
            out.pitch = static_cast<float>(out.slots.front().right - out.slots.front().left);
        }
        if (out.pitch < 8.0f) out.pitch = static_cast<float>(barH);
    }
    return true;
}

void Engine::RefreshLayout() {
    layoutDirty_ = false;

    Layout next;
    if (!ScanLayout(next)) {
        if (!haveLayout_) {
            SetWindowRgn(tray_, nullptr, TRUE);       // UIA not ready: plain full-width glass
        }
        return;                                       // keep the last good layout otherwise
    }

    const bool pillsChanged = !haveLayout_ || !SameRects(next.pills, layout_.pills) || !SameRect(next.tray, layout_.tray);
    const bool slotsChanged = !haveLayout_ || !SameRects(next.slots, layout_.slots);

    layout_     = std::move(next);
    haveLayout_ = true;

    if (slotsChanged) {
        EndWave();
        std::vector<float> centers;
        centers.reserve(layout_.slots.size());
        for (const RECT& s : layout_.slots) centers.push_back((s.left + s.right) * 0.5f);
        wave_.SetIcons(centers, layout_.pitch);
    }
    if (pillsChanged) {
        ApplyRegion();
        RenderRim();
    }
    RaiseRim();
}

void Engine::ApplyRegion() {
    if (!tray_) return;
    if (layout_.pills.empty()) {
        SetWindowRgn(tray_, nullptr, TRUE);
        return;
    }
    HRGN total = CreateRectRgn(0, 0, 0, 0);
    for (const RECT& p : layout_.pills) {
        const int h   = static_cast<int>(p.bottom - p.top);
        const int rad = CornerRadius(h);
        HRGN piece = CreateRoundRectRgn(static_cast<int>(p.left - layout_.tray.left),
                                        static_cast<int>(p.top - layout_.tray.top),
                                        static_cast<int>(p.right - layout_.tray.left) + 1,
                                        static_cast<int>(p.bottom - layout_.tray.top) + 1,
                                        rad * 2, rad * 2);
        CombineRgn(total, total, piece, RGN_OR);
        DeleteObject(piece);
    }
    if (!SetWindowRgn(tray_, total, TRUE)) {          // on success the system owns `total`
        DeleteObject(total);
    }
}

// ------------------------------------------------------------------------------------
// Specular rim: 1 px anti-aliased highlight (inside) + hairline shadow (outside),
// brighter at the top edge, rendered with a signed-distance field.
// ------------------------------------------------------------------------------------
void Engine::RenderRim() {
    if (!rim_) return;
    if (!cfg_.enabled || layout_.pills.empty()) {
        ShowWindow(rim_, SW_HIDE);
        return;
    }

    RECT bb = layout_.pills.front();
    for (const RECT& p : layout_.pills) {
        bb.left   = std::min(bb.left, p.left);
        bb.top    = std::min(bb.top, p.top);
        bb.right  = std::max(bb.right, p.right);
        bb.bottom = std::max(bb.bottom, p.bottom);
    }
    const int w = static_cast<int>(bb.right - bb.left);
    const int h = static_cast<int>(bb.bottom - bb.top);
    if (w <= 0 || h <= 0 || w > 16384 || h > 4096) return;

    struct PillSdf {
        float cx, cy, hx, hy, r;
    };
    std::vector<PillSdf> pills;
    for (const RECT& p : layout_.pills) {
        const float pw = static_cast<float>(p.right - p.left);
        const float ph = static_cast<float>(p.bottom - p.top);
        PillSdf s{};
        s.hx = pw * 0.5f;
        s.hy = ph * 0.5f;
        s.cx = static_cast<float>(p.left - bb.left) + s.hx;
        s.cy = static_cast<float>(p.top - bb.top) + s.hy;
        s.r  = std::min(static_cast<float>(CornerRadius(static_cast<int>(ph))), std::min(s.hx, s.hy));
        pills.push_back(s);
    }

    const bool light = TintIsLight(cfg_);

    HDC screen = GetDC(nullptr);
    HDC mem    = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = w;
    bi.bmiHeader.biHeight      = -h;                  // top-down
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void*   bits = nullptr;
    HBITMAP dib  = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(mem, dib);
    auto* px = static_cast<uint32_t*>(bits);

    for (int y = 0; y < h; ++y) {
        const float fy = static_cast<float>(y) + 0.5f;
        const float t  = fy / static_cast<float>(h);                  // 0 top .. 1 bottom
        const float hi = light ? (0.60f - 0.30f * t) : (0.88f - 0.50f * t);
        const float shadowStrength = light ? 0.20f : 0.10f;
        for (int x = 0; x < w; ++x) {
            const float fx = static_cast<float>(x) + 0.5f;
            float d = 1.0e9f;
            for (const PillSdf& s : pills) {
                const float qx = std::fabs(fx - s.cx) - (s.hx - s.r);
                const float qy = std::fabs(fy - s.cy) - (s.hy - s.r);
                const float ox = std::max(qx, 0.0f);
                const float oy = std::max(qy, 0.0f);
                const float dd = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - s.r;
                d = std::min(d, dd);
            }
            const float stroke = Clamp01(1.0f - std::fabs(d + 0.5f));  // 1 px band just inside
            const float halo   = Clamp01(1.0f - std::fabs(d - 0.5f));  // 1 px band just outside
            const float a1 = stroke * hi;                               // white specular
            const float a2 = halo * shadowStrength;                     // black hairline
            const float alpha = a1 + a2 * (1.0f - a1);
            const uint32_t A = static_cast<uint32_t>(alpha * 255.0f + 0.5f);
            const uint32_t C = static_cast<uint32_t>(a1 * 255.0f + 0.5f);   // premultiplied white
            px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = (A << 24) | (C << 16) | (C << 8) | C;
        }
    }

    POINT dst{bb.left, bb.top};
    SIZE  size{w, h};
    POINT src{0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp             = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat         = AC_SRC_ALPHA;
    UpdateLayeredWindow(rim_, screen, &dst, &size, mem, &src, 0, &bf, ULW_ALPHA);

    SelectObject(mem, oldBmp);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);

    SetWindowPos(rim_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void Engine::RaiseRim() {
    if (rim_ && cfg_.enabled && !layout_.pills.empty()) {
        SetWindowPos(rim_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

// ------------------------------------------------------------------------------------
// Hover wave
// ------------------------------------------------------------------------------------
bool Engine::PointerNearDock(const POINT& pt) const {
    if (!layout_.hasDock || layout_.slots.empty()) return false;
    const int barH     = static_cast<int>(layout_.tray.bottom - layout_.tray.top);
    const int padX     = static_cast<int>(layout_.pitch * 0.6f);
    const int liftRoom = std::max(8, barH * 35 / 100);
    return pt.x >= layout_.dock.left - padX && pt.x <= layout_.dock.right + padX &&
           pt.y >= layout_.tray.top - liftRoom && pt.y <= layout_.tray.bottom;
}

size_t Engine::SlotAt(const POINT& pt) const {
    for (size_t i = 0; i < layout_.slots.size(); ++i) {
        if (PtInRect(&layout_.slots[i], pt)) return i;
    }
    return kNoSlot;
}

void Engine::UpdateWave(double dt) {
    const bool leftDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool anyDown  = leftDown || (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
                          (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
    const bool pressEdge = leftDown && !prevLeftDown_;
    prevLeftDown_ = leftDown;

    if (passthrough_ && !anyDown) passthrough_ = false;     // press finished: overlay may return

    if (cfg_.waveZoom == 0 || !haveLayout_ || !layout_.hasDock || !tray_ || !IsWindowVisible(tray_)) {
        if (waveOn_) EndWave();
        return;
    }

    POINT pt{};
    GetCursorPos(&pt);
    const bool nearDock = PointerNearDock(pt);

    if (nearDock && !waveOn_) BeginWave();
    if (!waveOn_) return;

    if (pressEdge) {
        const size_t i = SlotAt(pt);
        if (i != kNoSlot) wave_.Bounce(i, 1.0f);            // click bounce
    }

    wave_.SetPointer(static_cast<float>(pt.x), nearDock);
    wave_.Step(static_cast<float>(dt));

    if (!wave_.Active()) {
        EndWave();
        return;
    }
    RenderWave();
}

void Engine::BeginWave() {
    if (waveOn_ || !overlay_ || !tray_ || layout_.slots.empty()) return;

    const int barH     = static_cast<int>(layout_.tray.bottom - layout_.tray.top);
    const int pad      = static_cast<int>(layout_.pitch * MaxWaveScale(cfg_) * 1.2f) + 8;
    const int liftRoom = std::max(8, barH * 35 / 100);
    const int x = static_cast<int>(layout_.dock.left) - pad;
    const int y = static_cast<int>(layout_.tray.top) - liftRoom;
    const int w = static_cast<int>(layout_.dock.right - layout_.dock.left) + pad * 2;
    const int h = barH + liftRoom;

    thumbs_.assign(layout_.slots.size(), nullptr);
    slotVisible_.assign(layout_.slots.size(), 0);
    for (size_t i = 0; i < layout_.slots.size(); ++i) {
        HTHUMBNAIL t = nullptr;
        if (SUCCEEDED(DwmRegisterThumbnail(overlay_, tray_, &t))) thumbs_[i] = t;
    }

    HRGN none = CreateRectRgn(0, 0, 0, 0);                  // nothing hit-testable until magnified
    if (!SetWindowRgn(overlay_, none, FALSE)) DeleteObject(none);
    SetWindowPos(overlay_, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);

    waveOn_ = true;
    clock_.Reset();
}

void Engine::EndWave() {
    for (HTHUMBNAIL t : thumbs_) {
        if (t) DwmUnregisterThumbnail(t);
    }
    thumbs_.clear();
    slotVisible_.clear();
    if (overlay_) ShowWindow(overlay_, SW_HIDE);
    waveOn_      = false;
    passthrough_ = false;
}

void Engine::RenderWave() {
    if (!overlay_ || passthrough_) return;

    RECT ow{};
    GetWindowRect(overlay_, &ow);

    HRGN total = CreateRectRgn(0, 0, 0, 0);
    const size_t n = layout_.slots.size();
    for (size_t i = 0; i < n && i < thumbs_.size(); ++i) {
        const RECT& s   = layout_.slots[i];
        const float h   = static_cast<float>(s.bottom - s.top);
        const float sc  = wave_.Scale(i);
        const float lift = wave_.Lift(i) * h;
        const bool visible = sc > 1.012f || lift > 0.4f;
        HTHUMBNAIL th = thumbs_[i];

        if (visible) {
            const float cx = (s.left + s.right) * 0.5f;
            const float cy = (s.top + s.bottom) * 0.5f;
            const float dw = static_cast<float>(s.right - s.left) * sc;
            const float dh = h * sc;

            RECT d{};
            d.left   = std::lround(cx - dw * 0.5f) - ow.left;
            d.right  = std::lround(cx + dw * 0.5f) - ow.left;
            d.top    = std::lround(cy - dh * 0.5f - lift) - ow.top;
            d.bottom = std::lround(cy + dh * 0.5f - lift) - ow.top;

            if (th) {
                DWM_THUMBNAIL_PROPERTIES props{};
                props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE | DWM_TNP_OPACITY |
                                DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
                props.rcDestination = d;
                props.rcSource.left   = s.left - layout_.tray.left;
                props.rcSource.top    = s.top - layout_.tray.top;
                props.rcSource.right  = s.right - layout_.tray.left;
                props.rcSource.bottom = s.bottom - layout_.tray.top;
                props.opacity = 255;
                props.fVisible = TRUE;
                props.fSourceClientAreaOnly = FALSE;
                DwmUpdateThumbnailProperties(th, &props);
            }
            HRGN piece = CreateRectRgn(d.left, d.top, d.right, d.bottom);
            CombineRgn(total, total, piece, RGN_OR);
            DeleteObject(piece);
            slotVisible_[i] = 1;
        } else if (slotVisible_[i]) {
            if (th) {
                DWM_THUMBNAIL_PROPERTIES props{};
                props.dwFlags = DWM_TNP_VISIBLE;
                props.fVisible = FALSE;
                DwmUpdateThumbnailProperties(th, &props);
            }
            slotVisible_[i] = 0;
        }
    }
    if (!SetWindowRgn(overlay_, total, FALSE)) DeleteObject(total);
}

// A press landed on a magnified icon (the only part of the overlay that hit-tests).
// Remove the overlay from hit-testing and replay the press so the real taskbar button
// receives the click, drag or context menu; the matching button-up goes straight to it.
void Engine::ForwardPress(UINT message) {
    DWORD flag = MOUSEEVENTF_MIDDLEDOWN;
    if (message == WM_LBUTTONDOWN) flag = MOUSEEVENTF_LEFTDOWN;
    else if (message == WM_RBUTTONDOWN) flag = MOUSEEVENTF_RIGHTDOWN;

    passthrough_ = true;
    HRGN none = CreateRectRgn(0, 0, 0, 0);
    if (!SetWindowRgn(overlay_, none, FALSE)) DeleteObject(none);

    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flag;
    SendInput(1, &in, sizeof(in));
}

// ====================================================================================
// Worker thread entry point
// ====================================================================================
DWORD WINAPI WorkerMain(LPVOID param) {
    HMODULE pin = static_cast<HMODULE>(param);    // extra module reference taken by StartWorker
    try {
        Engine engine;
        engine.Run();
    } catch (...) {
        // Never let an exception escape into explorer.exe.
    }

    AcquireSRWLockExclusive(&g_lock);
    if (g_stopEvent)   { CloseHandle(g_stopEvent);   g_stopEvent = nullptr; }
    if (g_updateEvent) { CloseHandle(g_updateEvent); g_updateEvent = nullptr; }
    if (g_unloadEvent) { CloseHandle(g_unloadEvent); g_unloadEvent = nullptr; }
    ReleaseSRWLockExclusive(&g_lock);

    g_workerRunning.store(false);
    // Drop our pin. If explorer has already released the service object this unloads the
    // DLL; otherwise the ~120 KB image stays mapped but completely dormant (no thread,
    // no window, no hook) until explorer lets go of it.
    FreeLibraryAndExitThread(pin, 0);   // never returns (DECLSPEC_NORETURN)
}

void StartWorker() {
    if (!IsExplorerProcess()) return;              // only ever hook the real shell

    bool expected = false;
    if (!g_workerRunning.compare_exchange_strong(expected, true)) return;   // already running

    HMODULE pin = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&StartWorker), &pin);

    AcquireSRWLockExclusive(&g_lock);
    g_stopEvent   = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_updateEvent = CreateIpcEvent(kUpdateEventName);
    g_unloadEvent = CreateIpcEvent(kUnloadEventName);
    const bool ok = g_stopEvent && g_updateEvent && g_unloadEvent;
    ReleaseSRWLockExclusive(&g_lock);

    HANDLE thread = ok ? CreateThread(nullptr, 0, WorkerMain, pin, 0, nullptr) : nullptr;
    if (!thread) {
        AcquireSRWLockExclusive(&g_lock);
        if (g_stopEvent)   { CloseHandle(g_stopEvent);   g_stopEvent = nullptr; }
        if (g_updateEvent) { CloseHandle(g_updateEvent); g_updateEvent = nullptr; }
        if (g_unloadEvent) { CloseHandle(g_unloadEvent); g_unloadEvent = nullptr; }
        ReleaseSRWLockExclusive(&g_lock);
        g_workerRunning.store(false);
        if (pin) FreeLibrary(pin);
        return;
    }
    CloseHandle(thread);
}

// Explorer is closing the service object (shutdown / sign-out). Never wait for the worker:
// it may be inside a cross-thread call into explorer's UI thread.
void RequestShutdown() {
    AcquireSRWLockShared(&g_lock);
    if (g_stopEvent) SetEvent(g_stopEvent);
    ReleaseSRWLockShared(&g_lock);
}

// ====================================================================================
// COM front end: IOleCommandTarget service object + class factory
// ====================================================================================
class ShellServiceObject final : public IOleCommandTarget {
public:
    ShellServiceObject() { ++g_liveObjects; }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, __uuidof(IUnknown)) || IsEqualIID(riid, __uuidof(IOleCommandTarget))) {
            *ppv = static_cast<IOleCommandTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(++ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        const long r = --ref_;
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    STDMETHODIMP QueryStatus(const GUID*, ULONG, OLECMD*, OLECMDTEXT*) override {
        return OLECMDERR_E_UNKNOWNGROUP;
    }
    STDMETHODIMP Exec(const GUID* group, DWORD cmd, DWORD, VARIANT*, VARIANT*) override {
        if (!group || !IsEqualGUID(*group, kCgidShellServiceObject)) return OLECMDERR_E_UNKNOWNGROUP;
        if (cmd == kSsoOpen)  StartWorker();
        if (cmd == kSsoClose) RequestShutdown();
        return S_OK;
    }

private:
    ~ShellServiceObject() { --g_liveObjects; }
    std::atomic<long> ref_{1};
};

class ClassFactory final : public IClassFactory {
public:
    ClassFactory() { ++g_liveObjects; }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, __uuidof(IUnknown)) || IsEqualIID(riid, __uuidof(IClassFactory))) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(++ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        const long r = --ref_;
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto* obj = new (std::nothrow) ShellServiceObject();
        if (!obj) return E_OUTOFMEMORY;
        const HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        if (SUCCEEDED(hr)) StartWorker();      // belt and braces: do not depend on the Exec(OPEN) call
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock) override {
        if (lock) ++g_serverLocks;
        else --g_serverLocks;
        return S_OK;
    }

private:
    ~ClassFactory() { --g_liveObjects; }
    std::atomic<long> ref_{1};
};

}  // namespace
}  // namespace frostdock

// ========================================================================================
// DLL entry + COM exports
// ========================================================================================
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        frostdock::g_module = module;
        DisableThreadLibraryCalls(module);     // nothing else here: we are under the loader lock
    }
    return TRUE;
}

// ----------------------------------------------------------------------------------------
// COM exports. These are declared by <combaseapi.h> with plain STDAPI linkage, so they are
// defined the same way here (no __declspec(dllexport) - that is a C2375 "different linkage")
// and exported by name through src/GlassShellCore.def.
// ----------------------------------------------------------------------------------------
STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) {
    if (!ppv) {
        return E_POINTER;
    }
    *ppv = nullptr;
    if (!IsEqualCLSID(rclsid, frostdock::kClsidShellCore)) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    auto* factory = new (std::nothrow) frostdock::ClassFactory();
    if (!factory) {
        return E_OUTOFMEMORY;
    }
    const HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow(void) {
    const bool idle = frostdock::g_liveObjects.load() == 0 && frostdock::g_serverLocks.load() == 0 &&
                      !frostdock::g_workerRunning.load();
    return idle ? S_OK : S_FALSE;
}

// regsvr32 GlassShellCore.dll
STDAPI DllRegisterServer(void) {
    wchar_t path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(frostdock::g_module, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return E_FAIL;
    }
    const frostdock::RegisterResult r = frostdock::RegisterShellKeys(path);
    return r.classOk ? S_OK : frostdock::kSelfRegEClass;
}

// regsvr32 /u GlassShellCore.dll  -> remove the keys and tell a running instance to revert.
STDAPI DllUnregisterServer(void) {
    frostdock::UnregisterShellKeys();
    frostdock::SignalIpcEvent(frostdock::kUnloadEventName);
    return S_OK;
}
