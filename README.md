<div align="center">

# 🧊 FrostDock

### The Windows 11 taskbar, rebuilt as a macOS frosted-glass dock.
**No background process. No tray icon. Nothing to launch at startup.**
Flip one switch in an iPhone-style app, close it, and the glass stays — inside Explorer itself.

[![Latest release](https://img.shields.io/github/v/release/spoonix-dev/FrostDock?include_prereleases&style=for-the-badge&color=34C759&label=release)](https://github.com/spoonix-dev/FrostDock/releases)
[![Build](https://img.shields.io/github/actions/workflow/status/spoonix-dev/FrostDock/build.yml?style=for-the-badge&label=build)](https://github.com/spoonix-dev/FrostDock/actions/workflows/build.yml)
[![Downloads](https://img.shields.io/github/downloads/spoonix-dev/FrostDock/total?style=for-the-badge&color=0A84FF)](https://github.com/spoonix-dev/FrostDock/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-black?style=for-the-badge)](LICENSE)
[![Stars](https://img.shields.io/github/stars/spoonix-dev/FrostDock?style=for-the-badge&color=FFD60A)](https://github.com/spoonix-dev/FrostDock/stargazers)

![Windows 11](https://img.shields.io/badge/Windows-11-0078D4?style=flat-square&logo=windows11&logoColor=white)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square&logo=cplusplus&logoColor=white)
![Direct2D](https://img.shields.io/badge/UI-Direct2D%20%2B%20DirectComposition-5E5CE6?style=flat-square)
![Background RAM](https://img.shields.io/badge/background%20app%20RAM-0%20MB-34C759?style=flat-square)
![Runtime](https://img.shields.io/badge/runtime-static%20%2FMT%2C%20zero%20extra%20DLLs-lightgrey?style=flat-square)

**[⬇️ Download the latest release](https://github.com/spoonix-dev/FrostDock/releases/latest)** ·
**[Build from source](#-build-from-source)** ·
**[How it works](#-zero-background-architecture)** ·
**[Author](#-author)**

</div>

---

## ✨ What you get

| | |
|---|---|
| 🪟 **Real frosted glass** | Acrylic blur and tint applied to the *actual* Windows taskbar through DWM — not a replacement bar. |
| 💊 **Floating pill dock** | The taskbar is measured with UI Automation and shaped into centred, rounded glass pills with a 1 px anti-aliased specular rim. |
| 🌊 **120 fps spring-physics wave** | macOS-style fisheye magnification and click bounce, driven by a closed-form damped-spring solver. |
| 📱 **iPhone-style control app** | A Dynamic Island, squircle bento cards, a chunky spring toggle, Control-Center capsule sliders and glowing colour orbs — pure Direct2D, no Win32 controls, no title bar. |
| 🧊 **Zero background footprint** | After setup there is **no FrostDock `.exe` running**. Nothing in Task Manager. Nothing at startup. |
| 🔁 **One-tap undo** | **Restore OS** reverts to stock Windows 11 instantly and removes every registry key. |

## 📸 Preview

> Add screenshots / a GIF of the Studio and the dock here — `docs/studio.png`, `docs/dock.gif`.

---

## ⬇️ Install

1. Download `FrostDock-<version>-win-x64.zip` (or `win-arm64` on Windows on ARM) from **[Releases](https://github.com/spoonix-dev/FrostDock/releases/latest)** and verify the `.sha256` file if you like.
2. Extract it to a **permanent** folder, for example `%LOCALAPPDATA%\Programs\FrostDock\`.
   The shell extension is registered by path, so don't move the folder afterwards (if you do, just toggle the switch again).
3. Run **`GlassStudio.exe`**, then flip **Transform Windows System**.
4. Approve the **one-time UAC prompt** and let Explorer restart once (a second of flicker).
5. Close Studio. That's it — the glass keeps running inside Explorer, across reboots, with no FrostDock process.

To change anything later, just open Studio again; changes apply live and Studio exits when you close it.

### Remove it completely

* Open Studio → **Restore OS**. Windows reverts immediately, the keys are removed, Studio exits; **or**
* From a terminal: `regsvr32 /u GlassShellCore.dll` (reverts a running instance and removes the keys).

---

## 🧠 Zero-background architecture

Most taskbar tools keep a helper process alive forever. FrostDock splits the job in two and keeps **only the part that must be resident**, inside a process that is already running anyway.

```mermaid
flowchart LR
    subgraph User["You (occasionally)"]
        S["GlassStudio.exe<br/>iOS-style app<br/>runs ONLY while its window is open"]
    end

    subgraph Reg["Registry + named events"]
        R[("HKCU\\Software\\spoonix-dev\\FrostDock")]
        E1{{"Global\\SpoonixGlassDock_UpdateEvent"}}
        E2{{"Global\\SpoonixGlassDock_UnloadEvent"}}
        K[("COM keys<br/>ShellServiceObjectDelayLoad")]
    end

    subgraph EX["explorer.exe (already running)"]
        D["GlassShellCore.dll<br/>in-process COM shell extension"]
        T["Shell_TrayWnd / TrayNotifyWnd"]
    end

    DWM["DWM compositor<br/>acrylic · region · thumbnails"]

    S -- "writes settings" --> R
    S -- "registers once" --> K
    S -- "signals" --> E1
    S -- "Restore OS" --> E2
    K -- "loaded at shell start" --> D
    E1 -. "hot-reload" .-> D
    E2 -. "revert + unload" .-> D
    R -. "read on update" .-> D
    D -- "styles" --> T
    T --> DWM
```

**Target A — `GlassShellCore.dll`** (tiny, statically linked):

* Registered as an in-process COM *Shell Service Object* (`InprocServer32`, ProgID `spoonixdev.FrostDock.ShellCore`). Explorer loads it itself during shell start-up — **no injection, no hooks into other processes, no helper executable.**
* Runs one worker thread inside Explorer (never on Explorer's UI thread, and Explorer never waits on it). It applies `SetWindowCompositionAttribute` acrylic, `DwmSetWindowAttribute` rounding and rim colour, shapes the pills, and runs the hover wave.
* Sleeps on kernel events. Idle cost is a 20 Hz cursor poll; while you hover the dock it renders at 120 fps, then goes quiet again.
* Reacts to `Global\SpoonixGlassDock_UpdateEvent` (hot-reload settings) and `Global\SpoonixGlassDock_UnloadEvent` (restore the stock taskbar and unload).

**Target B — `GlassStudio.exe`**: a configurator that exists only while you use it. It writes `HKCU\Software\spoonix-dev\FrostDock`, registers the extension, signals the events, and **terminates when you close the window**.

### Settings stored

| Value (`HKCU\Software\spoonix-dev\FrostDock`) | Meaning |
|---|---|
| `Enabled` | Master switch |
| `GlassOpacity` / `BlurDepth` / `WaveZoom` | 0 – 100 |
| `TintRgb` | `0x00RRGGBB` glass tint |
| `Preset` / `Revision` | Selected look / change counter |

---

## 🆚 How it compares

| | **FrostDock** | **TranslucentTB** | **Third-party docks** (RocketDock, Nexus, ObjectDock…) |
|---|---|---|---|
| Styles the **real** Windows 11 taskbar | ✅ | ✅ | ❌ separate dock, taskbar hidden |
| Resident process after setup | ✅ **none** (engine lives inside `explorer.exe`) | tray app keeps running | app keeps running |
| macOS-style frosted glass look | ✅ acrylic + pills + rim | blur / clear / tint only | depends on skin |
| Hover magnification + bounce | ✅ *(experimental, see limits)* | ❌ | ✅ |
| Floating centred pill shape | ✅ | ❌ | ✅ (own window) |
| iOS-style configurator | ✅ | ❌ | ❌ |
| One-tap revert to stock | ✅ | quit the app | uninstall / re-enable taskbar |
| Open source | ✅ MIT | ✅ | varies |

*Comparison reflects each project's public feature set at the time of writing — corrections welcome via PR.*

---

## 🛠️ Build from source

**Requirements:** Windows 11, Visual Studio 2022 (Desktop development with C++; add the ARM64 build tools for ARM), CMake ≥ 3.21.

```powershell
git clone https://github.com/spoonix-dev/FrostDock.git
cd FrostDock

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release      # from a VS "x64 Native Tools" prompt
cmake --build build
# or with Visual Studio:  cmake -S . -B build -G "Visual Studio 17 2022" -A x64  (-A ARM64 for ARM)
```

Outputs land in `build\bin\` (`build\bin\Release\` with the Visual Studio generator):

* `GlassShellCore.dll`
* `GlassStudio.exe`

Both are built as C++20 with the **static MSVC runtime (`/MT`)** and embed `resources/version.rc` (company `Mustafa Al-Aqrawi (spoonix-dev)`). CI fails the build if either binary imports the dynamic C/C++ runtime.

Optional: run the platform-neutral spring-physics tests

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DFROSTDOCK_BUILD_TESTS=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Create a ZIP like the release one: `cpack -G ZIP -C Release --config build\CPackConfig.cmake`.

### Repository layout

```text
FrostDock/
├── CMakeLists.txt
├── LICENSE
├── README.md
├── .github/workflows/build.yml      CI: build x64 + ARM64, test, package, publish on tags
├── include/
│   ├── SharedConfig.hpp             registry config, presets, named-event IPC, COM registration
│   ├── SpringPhysics.hpp            closed-form spring solver + DockWave
│   └── IosRenderer.hpp              Direct2D / DirectWrite / DirectComposition UI
├── src/
│   ├── GlassShellCore.cpp           in-process COM shell extension (Target A)
│   ├── GlassShellCore.def           COM export list (DllGetClassObject, DllCanUnloadNow, ...)
│   ├── SpringPhysics.cpp
│   ├── IosRenderer.cpp
│   └── main.cpp                     frameless window host + system operations (Target B)
├── resources/
│   ├── version.rc                   binary metadata for both targets
│   └── GlassStudio.manifest         per-monitor DPI, no elevation
└── tests/SpringPhysicsTests.cpp
```

---

## ⚠️ Status & known limitations

FrostDock is a **young project**. It targets Windows 11 and relies on undocumented shell behaviour, so please read this before installing:

* **First activation restarts Explorer once.** The engine can only be loaded by Explorer at shell start, so Studio asks Explorer to exit cleanly and starts it again. Save your work in File Explorer windows first.
* **One UAC prompt.** Explorer's start-up list (`ShellServiceObjectDelayLoad`) lives under `HKLM`. Studio writes only that single value through a short-lived elevated child (`--machine-on`); everything else stays in your user hive.
* **Windows 11 draws its own taskbar background** in XAML. Depending on your build, that layer can still tint on top of the acrylic. Reducing it needs XAML-diagnostics support, which is on the roadmap.
* **Hover magnification is experimental.** It renders live DWM thumbnails of each taskbar button on a click-through overlay. If it misbehaves on your build, set **Icon Wave Zoom** to `0`.
* Auto-hide, vertical and very small taskbars fall back to the stock layout (glass only, no pills).
* After **Restore OS**, Explorer may keep the small, fully dormant DLL mapped until its next restart. It has no thread, window or hook.
* Windows 11 only. If you hit a problem, please open an issue with your Windows build number (`winver`).

## 🔒 Privacy & safety

* No network access, no telemetry, no auto-update. The only URL ever opened is `https://github.com/spoonix-dev`, and only when you click it.
* No code injection into other processes: Explorer loads the DLL through its own documented shell-service mechanism.
* The elevated helper writes or deletes one fixed registry value and accepts no paths or arguments beyond its two modes.
* Everything is MIT-licensed C++ you can read in an afternoon.

## 🗺️ Roadmap

- [ ] XAML-diagnostics module to hide the native taskbar background brush
- [ ] Per-monitor pill configuration
- [ ] Auto theme: follow wallpaper accent
- [ ] Localised Studio (English / العربية)
- [ ] winget package

## 🤝 Contributing

Issues and pull requests are welcome. Please include your Windows build number, whether the taskbar is centred or left-aligned, and your DPI scale when reporting visual bugs. The spring solver is platform neutral and has unit tests (`-DFROSTDOCK_BUILD_TESTS=ON`) — a good place to start.

## 👤 Author

**Mustafa Al-Aqrawi (مصطفى العقراوي)** — [`@spoonix-dev`](https://github.com/spoonix-dev)

If FrostDock made your desktop nicer, a ⭐ on the repo helps others find it.

## 📄 License

[MIT](LICENSE) © 2026 Mustafa Al-Aqrawi (spoonix-dev)

*FrostDock is an independent project and is not affiliated with or endorsed by Microsoft or Apple. macOS is a trademark of Apple Inc.; Windows is a trademark of Microsoft Corporation.*
