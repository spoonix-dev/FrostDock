// SharedConfig.hpp - FrostDock
// Copyright (c) 2026 Mustafa Al-Aqrawi (spoonix-dev) - MIT License
// https://github.com/spoonix-dev/FrostDock
//
// Shared between GlassShellCore.dll (inside explorer.exe) and GlassStudio.exe:
//   * identity constants (CLSID, ProgID, registry path, named-event names)
//   * the Config struct + HKCU serialization
//   * look presets and the config -> glass mapping, so the Studio preview and the real
//     taskbar can never disagree
//   * COM shell-extension registration helpers used by DllRegisterServer and by Studio
//
// Header-only, C++20, Windows only.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>

namespace frostdock {

// ------------------------------------------------------------------------------------
// Identity
// ------------------------------------------------------------------------------------
inline constexpr wchar_t kProjectName[]  = L"FrostDock";
inline constexpr wchar_t kAuthorName[]   = L"Mustafa Al-Aqrawi";
inline constexpr wchar_t kAuthorHandle[] = L"spoonix-dev";
inline constexpr wchar_t kAuthorUrl[]    = L"https://github.com/spoonix-dev";
inline constexpr wchar_t kRepoUrl[]      = L"https://github.com/spoonix-dev/FrostDock";

// HKCU\Software\spoonix-dev\FrostDock
inline constexpr wchar_t kRegistryPath[] = L"Software\\spoonix-dev\\FrostDock";

// Named-event IPC (auto-reset). The DLL creates them; GlassStudio only ever OPENS them,
// so "event exists" == "GlassShellCore is loaded in explorer.exe".
inline constexpr wchar_t kUpdateEventName[] = L"Global\\SpoonixGlassDock_UpdateEvent";
inline constexpr wchar_t kUnloadEventName[] = L"Global\\SpoonixGlassDock_UnloadEvent";

// COM identity of the in-process shell extension.
inline constexpr wchar_t kProgId[]     = L"spoonixdev.FrostDock.ShellCore";
inline constexpr wchar_t kClsidText[]  = L"{B7E3A1D2-5C4F-4E8A-9D61-3F2A7C9B0E15}";
inline constexpr GUID    kClsidShellCore =
    {0xB7E3A1D2, 0x5C4F, 0x4E8A, {0x9D, 0x61, 0x3F, 0x2A, 0x7C, 0x9B, 0x0E, 0x15}};

// Where explorer.exe enumerates Shell Service Objects (IOleCommandTarget based).
inline constexpr wchar_t kDelayLoadKey[]  =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\ShellServiceObjectDelayLoad";
inline constexpr wchar_t kDelayLoadName[] = L"FrostDock";

// ------------------------------------------------------------------------------------
// Presets
// ------------------------------------------------------------------------------------
enum class Preset : uint32_t {
    MacOSDefault  = 0,
    SequoiaLight  = 1,
    TahoeDark     = 2,
    CrystalClear  = 3,
    MidnightFrost = 4,
    Custom        = 5,
};

struct PresetLook {
    const wchar_t* name;
    uint32_t       tintRgb;   // 0x00RRGGBB
    uint32_t       opacity;   // 0..100
    uint32_t       blur;      // 0..100
    uint32_t       zoom;      // 0..100
};

// Index == static_cast<size_t>(Preset). Custom (5) has no fixed look.
inline constexpr PresetLook kPresetLooks[] = {
    {L"macOS Default",        0xFFFFFF, 28, 80, 65},
    {L"macOS Sequoia Light",  0xF5F5F7, 32, 80, 65},
    {L"macOS Tahoe Dark",     0x1C1C1E, 46, 85, 65},
    {L"Crystal Clear",        0xFFFFFF,  8, 100, 65},
    {L"Midnight Frost",       0x0A1A3A, 56, 90, 65},
};
inline constexpr uint32_t kPresetLookCount = sizeof(kPresetLooks) / sizeof(kPresetLooks[0]);

// ------------------------------------------------------------------------------------
// Config
// ------------------------------------------------------------------------------------
struct Config {
    uint32_t enabled      = 1;          // master switch (Transform Windows System)
    uint32_t glassOpacity = 28;         // 0..100  tint strength
    uint32_t blurDepth    = 80;         // 0..100  0 = clear glass, >0 = acrylic frost
    uint32_t waveZoom     = 65;         // 0..100  hover magnification amount
    uint32_t tintRgb      = 0xFFFFFF;   // 0x00RRGGBB
    uint32_t preset       = 0;          // Preset
    uint32_t revision     = 0;          // bumped on every save
};

inline uint32_t ClampPercent(uint32_t v) { return v > 100u ? 100u : v; }

inline void Sanitize(Config& c) {
    c.enabled      = c.enabled ? 1u : 0u;
    c.glassOpacity = ClampPercent(c.glassOpacity);
    c.blurDepth    = ClampPercent(c.blurDepth);
    c.waveZoom     = ClampPercent(c.waveZoom);
    c.tintRgb     &= 0x00FFFFFFu;
    if (c.preset > static_cast<uint32_t>(Preset::Custom)) c.preset = static_cast<uint32_t>(Preset::Custom);
}

// Applies a preset look and keeps `enabled`/`revision`. Custom leaves the look untouched.
inline Config ApplyPreset(Config c, Preset p) {
    const uint32_t idx = static_cast<uint32_t>(p);
    if (idx < kPresetLookCount) {
        c.glassOpacity = kPresetLooks[idx].opacity;
        c.blurDepth    = kPresetLooks[idx].blur;
        c.waveZoom     = kPresetLooks[idx].zoom;
        c.tintRgb      = kPresetLooks[idx].tintRgb;
    }
    c.preset = idx;
    Sanitize(c);
    return c;
}

// --- config -> glass mapping (single source of truth) -------------------------------
// DWM's acrylic blur radius is fixed by the OS, so "Frosted Blur Depth" is realised as:
//   depth == 0  -> clear glass (no blur, tint only)
//   depth  > 0  -> acrylic, and deeper depth reads as a milkier, more frosted tint.
inline bool UsesAcrylic(const Config& c) { return c.blurDepth > 0; }

inline uint8_t TintAlpha(const Config& c) {
    const double frost = 0.55 + 0.45 * (static_cast<double>(c.blurDepth) / 100.0);
    double a = (static_cast<double>(c.glassOpacity) / 100.0) * 255.0 * (UsesAcrylic(c) ? frost : 1.0);
    if (a < 1.0)   a = 1.0;      // alpha 0 makes acrylic vanish on some builds
    if (a > 255.0) a = 255.0;
    return static_cast<uint8_t>(a + 0.5);
}

// SetWindowCompositionAttribute wants 0xAABBGGRR.
inline uint32_t AccentAbgr(const Config& c) {
    const uint32_t r = (c.tintRgb >> 16) & 0xFFu;
    const uint32_t g = (c.tintRgb >> 8) & 0xFFu;
    const uint32_t b = c.tintRgb & 0xFFu;
    return (static_cast<uint32_t>(TintAlpha(c)) << 24) | (b << 16) | (g << 8) | r;
}

// Hover magnification: waveZoom 0..100 -> maxScale 1.00..1.75
inline float MaxWaveScale(const Config& c) {
    return 1.0f + 0.75f * (static_cast<float>(c.waveZoom) / 100.0f);
}

// ------------------------------------------------------------------------------------
// Registry serialization (HKCU\Software\spoonix-dev\FrostDock)
// ------------------------------------------------------------------------------------
namespace detail {

inline bool ReadDword(HKEY key, const wchar_t* name, uint32_t& out) {
    DWORD value = 0, size = sizeof(value), type = 0;
    const LSTATUS s = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size);
    if (s == ERROR_SUCCESS && type == REG_DWORD) {
        out = value;
        return true;
    }
    return false;
}

inline bool WriteDword(HKEY key, const wchar_t* name, uint32_t value) {
    const DWORD v = value;
    return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v)) == ERROR_SUCCESS;
}

// Creates `subKey` under `root` (if needed) and sets the named value (nullptr = default value).
inline LSTATUS WriteString(HKEY root, const std::wstring& subKey, const wchar_t* valueName, const std::wstring& value) {
    HKEY key = nullptr;
    LSTATUS s = RegCreateKeyExW(root, subKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &key, nullptr);
    if (s != ERROR_SUCCESS) return s;
    s = RegSetValueExW(key, valueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return s;
}

}  // namespace detail

inline Config LoadConfig() {
    Config c;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegistryPath, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        detail::ReadDword(key, L"Enabled",      c.enabled);
        detail::ReadDword(key, L"GlassOpacity", c.glassOpacity);
        detail::ReadDword(key, L"BlurDepth",    c.blurDepth);
        detail::ReadDword(key, L"WaveZoom",     c.waveZoom);
        detail::ReadDword(key, L"TintRgb",      c.tintRgb);
        detail::ReadDword(key, L"Preset",       c.preset);
        detail::ReadDword(key, L"Revision",     c.revision);
        RegCloseKey(key);
    }
    Sanitize(c);
    return c;
}

// Writes every field and bumps Revision. Returns false if the registry write failed.
inline bool SaveConfig(Config c) {
    Sanitize(c);
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegistryPath, 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_READ | KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    uint32_t previous = 0;
    detail::ReadDword(key, L"Revision", previous);
    c.revision = previous + 1;

    bool ok = true;
    ok &= detail::WriteDword(key, L"Enabled",      c.enabled);
    ok &= detail::WriteDword(key, L"GlassOpacity", c.glassOpacity);
    ok &= detail::WriteDword(key, L"BlurDepth",    c.blurDepth);
    ok &= detail::WriteDword(key, L"WaveZoom",     c.waveZoom);
    ok &= detail::WriteDword(key, L"TintRgb",      c.tintRgb);
    ok &= detail::WriteDword(key, L"Preset",       c.preset);
    ok &= detail::WriteDword(key, L"Revision",     c.revision);
    RegCloseKey(key);
    return ok;
}

// ------------------------------------------------------------------------------------
// Named-event IPC
// ------------------------------------------------------------------------------------
// "Global\Name" -> "Local\Name" (same-session fallback if the Global namespace is denied).
inline std::wstring LocalEventName(const wchar_t* globalName) {
    std::wstring n = globalName;
    const std::wstring prefix = L"Global\\";
    if (n.compare(0, prefix.size(), prefix) == 0) n = L"Local\\" + n.substr(prefix.size());
    return n;
}

// DLL side: create (or open) an auto-reset event.
inline HANDLE CreateIpcEvent(const wchar_t* globalName) {
    HANDLE h = CreateEventW(nullptr, FALSE, FALSE, globalName);
    if (!h) h = CreateEventW(nullptr, FALSE, FALSE, LocalEventName(globalName).c_str());
    return h;
}

// Studio side: signal an event that already exists. Returns false when nobody created it
// (i.e. GlassShellCore is not loaded in explorer.exe).
inline bool SignalIpcEvent(const wchar_t* globalName) {
    HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, globalName);
    if (!h) h = OpenEventW(EVENT_MODIFY_STATE, FALSE, LocalEventName(globalName).c_str());
    if (!h) return false;
    const BOOL ok = SetEvent(h);
    CloseHandle(h);
    return ok != FALSE;
}

// True while GlassShellCore.dll is alive inside explorer.exe.
inline bool IsShellCoreLoaded() {
    HANDLE h = OpenEventW(SYNCHRONIZE, FALSE, kUpdateEventName);
    if (!h) h = OpenEventW(SYNCHRONIZE, FALSE, LocalEventName(kUpdateEventName).c_str());
    if (!h) return false;
    CloseHandle(h);
    return true;
}

// ------------------------------------------------------------------------------------
// COM shell-extension registration
// ------------------------------------------------------------------------------------
struct RegisterResult {
    bool    classOk          = false;   // HKCU\Software\Classes CLSID + ProgID written
    bool    delayLoadHkcuOk  = false;   // HKCU ShellServiceObjectDelayLoad value written
    bool    delayLoadHklmOk  = false;   // HKLM ShellServiceObjectDelayLoad value written
    LSTATUS hklmStatus       = ERROR_SUCCESS;
    // Windows' Shell Service Object loader is documented/observed against HKLM, so
    // "persistent across reboots" needs delayLoadHklmOk (one-time elevation).
    bool PersistsAcrossReboot() const { return classOk && delayLoadHklmOk; }
};

inline RegisterResult RegisterShellKeys(const std::wstring& dllPath) {
    RegisterResult r;
    const std::wstring clsid   = kClsidText;
    const std::wstring base    = L"Software\\Classes\\CLSID\\" + clsid;
    const std::wstring progKey = std::wstring(L"Software\\Classes\\") + kProgId;

    bool ok = true;
    ok &= detail::WriteString(HKEY_CURRENT_USER, base, nullptr, L"FrostDock Glass Shell Core") == ERROR_SUCCESS;
    ok &= detail::WriteString(HKEY_CURRENT_USER, base + L"\\InprocServer32", nullptr, dllPath) == ERROR_SUCCESS;
    ok &= detail::WriteString(HKEY_CURRENT_USER, base + L"\\InprocServer32", L"ThreadingModel", L"Both") == ERROR_SUCCESS;
    ok &= detail::WriteString(HKEY_CURRENT_USER, base + L"\\ProgID", nullptr, kProgId) == ERROR_SUCCESS;
    ok &= detail::WriteString(HKEY_CURRENT_USER, progKey, nullptr, L"FrostDock Glass Shell Core") == ERROR_SUCCESS;
    ok &= detail::WriteString(HKEY_CURRENT_USER, progKey + L"\\CLSID", nullptr, clsid) == ERROR_SUCCESS;
    r.classOk = ok;

    r.delayLoadHkcuOk = detail::WriteString(HKEY_CURRENT_USER, kDelayLoadKey, kDelayLoadName, clsid) == ERROR_SUCCESS;

    r.hklmStatus      = detail::WriteString(HKEY_LOCAL_MACHINE, kDelayLoadKey, kDelayLoadName, clsid);
    r.delayLoadHklmOk = (r.hklmStatus == ERROR_SUCCESS);
    return r;
}

// Removes everything RegisterShellKeys wrote. Missing keys are not an error.
inline void UnregisterShellKeys() {
    const std::wstring clsid   = kClsidText;
    const std::wstring base    = L"Software\\Classes\\CLSID\\" + clsid;
    const std::wstring progKey = std::wstring(L"Software\\Classes\\") + kProgId;

    RegDeleteTreeW(HKEY_CURRENT_USER, base.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, progKey.c_str());
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kDelayLoadKey, kDelayLoadName);
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, kDelayLoadKey, kDelayLoadName);   // no-op unless elevated
}

}  // namespace frostdock
