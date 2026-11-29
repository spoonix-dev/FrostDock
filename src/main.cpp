// main.cpp - FrostDock GlassStudio.exe
// Copyright (c) 2026 Mustafa Al-Aqrawi (spoonix-dev) - MIT License
// https://github.com/spoonix-dev/FrostDock
//
// "Patch the system and exit": this process exists only while its window is open. It
//   * hosts the frameless 380x660 DirectComposition window (rounded 38 px, acrylic backdrop),
//   * writes HKCU\Software\spoonix-dev\FrostDock and pings the named events so
//     GlassShellCore.dll (inside explorer.exe) re-applies live,
//   * registers / unregisters the COM shell extension, and
//   * terminates completely when the window closes. The glass keeps running inside Explorer.
//
// Command line (used internally for the one-time elevation):
//   GlassStudio.exe --machine-on     write the ShellServiceObjectDelayLoad entry (HKLM)
//   GlassStudio.exe --machine-off    remove it
#include "IosRenderer.hpp"
#include "SharedConfig.hpp"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <wchar.h>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "dcomp.lib")

namespace {

using namespace frostdock;

constexpr wchar_t kWindowClass[]   = L"FrostDockGlassStudioWindow";
constexpr wchar_t kSingleInstance[] = L"Local\\FrostDock.GlassStudio.SingleInstance";
constexpr UINT    kMsgStatus       = WM_APP + 1;
constexpr UINT_PTR kTimerClose     = 1;

// ------------------------------------------------------------------------------------
// Small system helpers
// ------------------------------------------------------------------------------------
bool SystemUsesDarkTheme() {
    DWORD light = 1, size = sizeof(light);
    const LSTATUS s = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                   L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return s == ERROR_SUCCESS && light == 0;
}

std::wstring ExeDirectory() {
    wchar_t path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring p(path, n);
    const size_t slash = p.find_last_of(L'\\');
    return slash == std::wstring::npos ? p : p.substr(0, slash);
}

bool MachineEntryExists() {
    return RegGetValueW(HKEY_LOCAL_MACHINE, kDelayLoadKey, kDelayLoadName, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) ==
           ERROR_SUCCESS;
}

// Elevated helper modes. They only touch one registry value and never take a path from the
// command line, so there is nothing to inject into an elevated process.
int MachineOn() {
    return detail::WriteString(HKEY_LOCAL_MACHINE, kDelayLoadKey, kDelayLoadName, kClsidText) == ERROR_SUCCESS ? 0 : 1;
}

int MachineOff() {
    const LSTATUS s = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, kDelayLoadKey, kDelayLoadName);
    return (s == ERROR_SUCCESS || s == ERROR_FILE_NOT_FOUND || s == ERROR_PATH_NOT_FOUND) ? 0 : 1;
}

// Re-launches this exe elevated (UAC prompt) and waits for it.
bool RunElevated(const wchar_t* args, DWORD& exitCode) {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    SHELLEXECUTEINFOW sei{};
    sei.cbSize       = sizeof(sei);
    sei.fMask        = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb       = L"runas";
    sei.lpFile       = exe;
    sei.lpParameters = args;
    sei.nShow        = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) return false;
    WaitForSingleObject(sei.hProcess, 120000);
    exitCode = 1;
    GetExitCodeProcess(sei.hProcess, &exitCode);
    CloseHandle(sei.hProcess);
    return true;
}

// Asks Explorer to exit cleanly (the "Exit Explorer" message), waits for the process to be
// gone, then starts the shell again so it reads ShellServiceObjectDelayLoad. If Explorer does
// not exit we change nothing: the user keeps their shell.
bool RestartExplorer() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    if (tray) GetWindowThreadProcessId(tray, &pid);
    if (pid != 0) {
        HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (!proc) return false;
        PostMessageW(tray, WM_USER + 436, 0, 0);
        const DWORD waited = WaitForSingleObject(proc, 10000);
        CloseHandle(proc);
        if (waited != WAIT_OBJECT_0) return false;
    }
    wchar_t windir[MAX_PATH] = {};
    if (GetWindowsDirectoryW(windir, MAX_PATH) == 0) return false;
    const std::wstring exe = std::wstring(windir) + L"\\explorer.exe";
    std::wstring cmd = L"\"" + exe + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// Acrylic backdrop for the Studio window itself.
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
using SetWindowCompositionAttributeFn = BOOL(WINAPI*)(HWND, WinCompAttrData*);

// ------------------------------------------------------------------------------------
// The application
// ------------------------------------------------------------------------------------
class StudioApp {
public:
    int Run(HINSTANCE instance);

private:
    enum class Kind { Progress, EnableOk, EnableFail, RestoreOk, RestorePartial };
    struct Pending {
        Kind         kind;
        std::wstring text;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp);

    bool CreateMainWindow(HINSTANCE instance);
    void ApplyGlass();

    // renderer callbacks
    void OnConfigChanged(const Config& cfg, bool final);
    void OnMasterToggled(bool enable);
    void OnRestoreRequested();

    // background work (never touches the UI directly)
    void EnableWorker(Config cfg);
    void RestoreWorker(Config cfg);
    void PostStatus(Kind kind, std::wstring text);
    void DrainStatus();

    HWND   hwnd_  = nullptr;
    UINT   dpi_   = 96;
    bool   dark_  = true;
    bool   ready_ = false;
    bool   trackingLeave_ = false;
    ULONGLONG lastPush_ = 0;
    Config cfg_{};

    ui::IosRenderer renderer_;

    std::atomic<bool>    busy_{false};
    std::mutex           queueMutex_;
    std::vector<Pending> queue_;
};

// ------------------------------------------------------------------------------------
// Window
// ------------------------------------------------------------------------------------
bool StudioApp::CreateMainWindow(HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = &StudioApp::WndProc;
    wc.hInstance     = instance;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc)) return false;

    dpi_ = GetDpiForSystem();
    const int w = static_cast<int>(std::lround(ui::IosRenderer::kWidthDip * static_cast<float>(dpi_) / 96.0f));
    const int h = static_cast<int>(std::lround(ui::IosRenderer::kHeightDip * static_cast<float>(dpi_) / 96.0f));

    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &mi);
    const int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2;
    const int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - h) / 2;

    // NOREDIRECTIONBITMAP: the window has no GDI surface; DirectComposition owns every pixel.
    hwnd_ = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_APPWINDOW, kWindowClass, L"FrostDock Glass Studio",
                            WS_POPUP | WS_MINIMIZEBOX, x, y, w, h, nullptr, nullptr, instance, this);
    return hwnd_ != nullptr;
}

void StudioApp::ApplyGlass() {
    if (!hwnd_) return;
    const int w = renderer_.PixelWidth();
    const int h = renderer_.PixelHeight();
    const int r = static_cast<int>(std::lround(ui::IosRenderer::kCornerDip * static_cast<float>(dpi_) / 96.0f));

    HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, r * 2, r * 2);
    if (!SetWindowRgn(hwnd_, rgn, TRUE)) DeleteObject(rgn);

    const uint32_t abgr = dark_ ? 0x991E1C1Cu    // dark: #1C1C1E @ 60%
                                : 0xB0F7F2F2u;   // light: #F2F2F7 @ 69%
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    auto setWca = user32 ? reinterpret_cast<SetWindowCompositionAttributeFn>(GetProcAddress(user32, "SetWindowCompositionAttribute"))
                         : nullptr;
    if (setWca) {
        AccentPolicy policy{4 /*ACCENT_ENABLE_ACRYLICBLURBEHIND*/, 2, abgr, 0};
        WinCompAttrData data{19 /*WCA_ACCENT_POLICY*/, &policy, sizeof(policy)};
        setWca(hwnd_, &data);
    }
    const DWORD doNotRound = 1;   // DWMWCP_DONOTROUND: our own region defines the corners
    DwmSetWindowAttribute(hwnd_, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &doNotRound, sizeof(doNotRound));
}

LRESULT CALLBACK StudioApp::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    StudioApp* self = nullptr;
    if (msg == WM_NCCREATE) {
        self = static_cast<StudioApp*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<StudioApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->Handle(msg, wp, lp);
}

LRESULT StudioApp::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCALCSIZE:
            if (wp) return 0;                         // no non-client area at all
            break;

        case WM_NCHITTEST: {
            if (!ready_) break;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd_, &pt);
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            if (!PtInRect(&rc, pt)) break;
            // Anything that is not a control drags the window.
            return renderer_.HitTestCaption(pt.x, pt.y) ? HTCAPTION : HTCLIENT;
        }

        case WM_NCLBUTTONDBLCLK:
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE:
            if (ready_) {
                if (!trackingLeave_) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
                    TrackMouseEvent(&tme);
                    trackingLeave_ = true;
                }
                renderer_.OnMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            }
            return 0;

        case WM_MOUSELEAVE:
            trackingLeave_ = false;
            if (ready_) renderer_.OnMouseLeave();
            return 0;

        case WM_LBUTTONDOWN:
            if (ready_ && renderer_.OnMouseDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) SetCapture(hwnd_);
            return 0;

        case WM_LBUTTONUP:
            if (ready_) renderer_.OnMouseUp(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (GetCapture() == hwnd_) ReleaseCapture();
            return 0;

        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            EndPaint(hwnd_, &ps);
            if (ready_) renderer_.Invalidate();
            return 0;
        }

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wp);
            if (ready_) {
                renderer_.SetDpi(dpi_);
                const RECT* suggested = reinterpret_cast<const RECT*>(lp);
                SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, renderer_.PixelWidth(),
                             renderer_.PixelHeight(), SWP_NOZORDER | SWP_NOACTIVATE);
                ApplyGlass();
            }
            return 0;
        }

        case WM_SETTINGCHANGE:
            if (ready_ && lp != 0 && wcscmp(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0) {
                dark_ = SystemUsesDarkTheme();
                renderer_.SetDarkTheme(dark_);
                ApplyGlass();
            }
            break;

        case kMsgStatus:
            DrainStatus();
            return 0;

        case WM_TIMER:
            if (wp == kTimerClose) {
                KillTimer(hwnd_, kTimerClose);
                DestroyWindow(hwnd_);
                return 0;
            }
            break;

        case WM_CLOSE:
            if (busy_.load()) {          // never exit in the middle of a shell restart
                ui::IslandFeedback fb;
                fb.title = L"Please wait";
                fb.value = L"Applying\u2026";
                renderer_.ShowIsland(fb, 1500);
                return 0;
            }
            DestroyWindow(hwnd_);
            return 0;

        case WM_DESTROY:
            ready_ = false;
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

// ------------------------------------------------------------------------------------
// Renderer callbacks
// ------------------------------------------------------------------------------------
void StudioApp::OnConfigChanged(const Config& cfg, bool final) {
    cfg_ = cfg;
    const ULONGLONG now = GetTickCount64();
    if (!final && now - lastPush_ < 40) return;      // throttle live dragging; the release always flushes
    lastPush_ = now;
    SaveConfig(cfg);
    SignalIpcEvent(kUpdateEventName);                // GlassShellCore re-applies instantly (if loaded)
}

void StudioApp::OnMasterToggled(bool enable) {
    Config c = renderer_.GetConfig();
    c.enabled = enable ? 1u : 0u;
    cfg_ = c;

    ui::IslandFeedback fb;
    if (!enable) {
        SaveConfig(c);
        SignalIpcEvent(kUpdateEventName);            // explorer reverts to the stock taskbar, DLL goes dormant
        renderer_.SetSystemState(ui::SystemState::Stock);
        fb.title = L"Stock OS";
        fb.value = L"Restored";
        renderer_.ShowIsland(fb, 1600);
        return;
    }
    if (IsShellCoreLoaded()) {                       // already resident in Explorer: just switch it on
        SaveConfig(c);
        SignalIpcEvent(kUpdateEventName);
        renderer_.SetSystemState(ui::SystemState::Active);
        fb.title = L"System Active";
        fb.value = L"On";
        renderer_.ShowIsland(fb, 1600);
        return;
    }
    busy_.store(true);                               // first activation: register + restart Explorer
    fb.title = L"Applying";
    fb.value = L"\u2026";
    renderer_.ShowIsland(fb, 1500);
    std::thread([this, c]() { EnableWorker(c); }).detach();
}

void StudioApp::OnRestoreRequested() {
    busy_.store(true);
    Config c = renderer_.GetConfig();
    c.enabled = 0;
    cfg_ = c;
    ui::IslandFeedback fb;
    fb.title = L"Restoring Windows";
    fb.value = L"\u2026";
    renderer_.ShowIsland(fb, 1500);
    std::thread([this, c]() { RestoreWorker(c); }).detach();
}

// ------------------------------------------------------------------------------------
// Background workers (UI is reached only through PostStatus)
// ------------------------------------------------------------------------------------
void StudioApp::PostStatus(Kind kind, std::wstring text) {
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        queue_.push_back(Pending{kind, std::move(text)});
    }
    PostMessageW(hwnd_, kMsgStatus, 0, 0);
}

void StudioApp::EnableWorker(Config cfg) {
    const std::wstring dll = ExeDirectory() + L"\\GlassShellCore.dll";
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        PostStatus(Kind::EnableFail, L"GlassShellCore.dll is missing");
        return;
    }

    PostStatus(Kind::Progress, L"Registering shell core");
    const RegisterResult reg = RegisterShellKeys(dll);
    if (!reg.classOk) {
        PostStatus(Kind::EnableFail, L"Registry write failed");
        return;
    }
    if (!reg.delayLoadHklmOk) {                      // Explorer reads its start-up list from HKLM: one UAC prompt
        PostStatus(Kind::Progress, L"Approve the admin prompt");
        DWORD code = 1;
        if (!RunElevated(L"--machine-on", code) || code != 0) {
            PostStatus(Kind::EnableFail, L"Admin approval needed");
            return;
        }
    }

    cfg.enabled = 1;
    SaveConfig(cfg);
    if (IsShellCoreLoaded()) {
        SignalIpcEvent(kUpdateEventName);
        PostStatus(Kind::EnableOk, L"System Active");
        return;
    }

    PostStatus(Kind::Progress, L"Restarting Explorer");
    if (!RestartExplorer()) {
        PostStatus(Kind::EnableFail, L"Sign out and in to finish");
        return;
    }

    PostStatus(Kind::Progress, L"Loading glass core");
    for (int i = 0; i < 120; ++i) {                  // Explorer's delay-load list can take a few seconds
        if (IsShellCoreLoaded()) {
            Sleep(500);
            SignalIpcEvent(kUpdateEventName);
            PostStatus(Kind::EnableOk, L"System Active");
            return;
        }
        Sleep(250);
    }
    PostStatus(Kind::EnableFail, L"Core did not load");
}

void StudioApp::RestoreWorker(Config cfg) {
    PostStatus(Kind::Progress, L"Restoring Windows");
    SignalIpcEvent(kUnloadEventName);                // Explorer reverts to stock Windows 11 immediately
    cfg.enabled = 0;
    SaveConfig(cfg);
    UnregisterShellKeys();                           // HKCU class keys (+ HKLM entry when elevated)

    if (MachineEntryExists()) {
        DWORD code = 1;
        if (!RunElevated(L"--machine-off", code) || code != 0) {
            PostStatus(Kind::RestorePartial, L"Restored. Admin needed to drop start-up entry");
            return;
        }
    }
    Sleep(400);
    PostStatus(Kind::RestoreOk, L"Stock OS");
}

void StudioApp::DrainStatus() {
    std::vector<Pending> items;
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        items.swap(queue_);
    }
    for (const Pending& p : items) {
        ui::IslandFeedback fb;
        switch (p.kind) {
            case Kind::Progress:
                renderer_.SetSystemState(ui::SystemState::Busy, p.text.c_str());
                fb.title = p.text;
                renderer_.ShowIsland(fb, 2500);
                break;

            case Kind::EnableOk:
                busy_.store(false);
                cfg_.enabled = 1;
                renderer_.SetSystemState(ui::SystemState::Active);
                fb.title = L"System Active";
                fb.value = L"On";
                renderer_.ShowIsland(fb, 1800);
                break;

            case Kind::EnableFail:
                busy_.store(false);
                cfg_.enabled = 0;
                SaveConfig(cfg_);
                renderer_.SetSystemState(ui::SystemState::Stock);
                fb.title = p.text;
                renderer_.ShowIsland(fb, 4000);
                break;

            case Kind::RestoreOk:
                busy_.store(false);
                renderer_.SetSystemState(ui::SystemState::Stock);
                fb.title = L"Stock OS";
                fb.value = L"Restored";
                renderer_.ShowIsland(fb, 1500);
                SetTimer(hwnd_, kTimerClose, 1100, nullptr);     // then exit completely
                break;

            case Kind::RestorePartial:
                busy_.store(false);
                renderer_.SetSystemState(ui::SystemState::Stock);
                fb.title = p.text;
                renderer_.ShowIsland(fb, 5000);
                break;
        }
    }
}

// ------------------------------------------------------------------------------------
// Entry
// ------------------------------------------------------------------------------------
int StudioApp::Run(HINSTANCE instance) {
    cfg_  = LoadConfig();
    dark_ = SystemUsesDarkTheme();

    if (!CreateMainWindow(instance)) {
        MessageBoxW(nullptr, L"FrostDock could not create its window.", L"FrostDock Glass Studio", MB_ICONERROR);
        return 1;
    }
    dpi_ = GetDpiForWindow(hwnd_);

    ui::UiCallbacks cb;
    cb.configChanged    = [this](const Config& c, bool final) { OnConfigChanged(c, final); };
    cb.masterToggled    = [this](bool on) { OnMasterToggled(on); };
    cb.restoreRequested = [this]() { OnRestoreRequested(); };
    cb.githubRequested  = [this]() { ShellExecuteW(hwnd_, L"open", kAuthorUrl, nullptr, nullptr, SW_SHOWNORMAL); };
    cb.closeRequested   = [this]() { PostMessageW(hwnd_, WM_CLOSE, 0, 0); };

    const bool active = cfg_.enabled != 0 && IsShellCoreLoaded();
    if (!renderer_.Initialize(hwnd_, dpi_, cfg_, active ? ui::SystemState::Active : ui::SystemState::Stock, dark_,
                              std::move(cb))) {
        MessageBoxW(nullptr, L"FrostDock needs a Direct3D 11 capable GPU or the Windows software rasterizer.",
                    L"FrostDock Glass Studio", MB_ICONERROR);
        DestroyWindow(hwnd_);
        return 1;
    }
    SetWindowPos(hwnd_, nullptr, 0, 0, renderer_.PixelWidth(), renderer_.PixelHeight(),
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ApplyGlass();
    ready_ = true;
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    renderer_.Invalidate();

    // Frames are produced only while something moves; otherwise the thread sleeps in WaitMessage().
    MSG msg{};
    for (;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                renderer_.Shutdown();
                return static_cast<int>(msg.wParam);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (renderer_.NeedsFrames()) {
            renderer_.Frame();
            if (DCompositionWaitForCompositorClock(0, nullptr, 50) == WAIT_FAILED) Sleep(8);
        } else {
            WaitMessage();
        }
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    // Internal elevated helper modes: no window, no mutex, just one registry value.
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        const bool on  = argc >= 2 && wcscmp(argv[1], L"--machine-on") == 0;
        const bool off = argc >= 2 && wcscmp(argv[1], L"--machine-off") == 0;
        LocalFree(argv);
        if (on)  return MachineOn();
        if (off) return MachineOff();
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);   // manifest does this too

    HANDLE single = CreateMutexW(nullptr, TRUE, kSingleInstance);
    if (single && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(kWindowClass, nullptr)) {
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        CloseHandle(single);
        return 0;
    }

    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int result = 0;
    {
        StudioApp app;
        result = app.Run(instance);
    }
    if (SUCCEEDED(co)) CoUninitialize();
    if (single) {
        ReleaseMutex(single);
        CloseHandle(single);
    }
    return result;
}
