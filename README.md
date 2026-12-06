<div align="center">

# PaceLock

**Ultra-lightweight Windows frame rate limiter & flat frame pacer for DX11/DX12 (64-bit).**

[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0078D6?style=flat-square)](#)
[![Language](https://img.shields.io/badge/Language-C%2B%2B17-00599C?style=flat-square)](#)
[![APIs](https://img.shields.io/badge/APIs-DX11%20%7C%20DX12%20(DXGI)-107C10?style=flat-square)](#)
[![License](https://img.shields.io/badge/License-MIT-yellow?style=flat-square)](LICENSE)

*Lock your FPS. Flatten your frametime graph.*

<br>

![PaceLock Control Panel](assets/preview.png)

</div>

---

## Why PaceLock?

Most built-in game frame limiters suffer from OS scheduler jitter, resulting in spiky frametimes and micro-stutter. **PaceLock** uses the same core pacing philosophy as RivaTuner Statistics Server (RTSS):

1. **Drift-free deadline scheduling** anchored to `QueryPerformanceCounter` (QPC).
2. **High-Resolution Waitable Timer** (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`) to sleep with low CPU usage up to the spin-wait margin.
3. **Sub-millisecond Spin-Wait** (`_mm_pause()`) for the final ~2 ms, delivering a razor-flat frametime line (`Avg 30.30 ms | Min 30.30 | Max 30.30 ms` in Final Fantasy VII Remake at 33 FPS).

---

## Features

- **Minimalist Dark-Mode Control Panel** — Native Win32 GUI (zero runtime dependencies) with a live rolling **120-frame frametime graph**.
- **System Tray & Global Hotkeys** — Runs quietly in the background; closing the window minimizes to tray.
- **DX11 & DX12 Support (64-bit)** — Hooks `IDXGISwapChain::Present` and `IDXGISwapChain1::Present1` via a custom x64 inline trampoline hooker.
- **Overlay-Friendly Hook Chaining** — Follows `E9` / `FF 25` jump chains so it coexists cleanly with Steam, Discord, and other overlays.
- **Zero-Overhead Shared Memory IPC** — Instant FPS limit & spin-wait margin updates via `Local\RTSSLite_SharedConfig` without pausing the game.
- **Auto-Inject Watch** — Optionally monitors and attaches to your target `.exe` automatically on launch.
- **Persistent Config** — Saves your preferences to `pacelock.ini`.

---

## Measured Precision

Results from the included `test_frame_pacer.exe` and `dx11_test_window.exe` benchmarks:

| Test | Target | Measured Avg | StdDev |
| :--- | :--- | :--- | :--- |
| `FramePacer` @ 60 FPS | `16.6667 ms` | `16.6666 ms` | `0.0184 ms` |
| `FramePacer` @ 120 FPS | `8.3333 ms` | `8.3333 ms` | `0.0001 ms` |
| DX11 End-to-End (`Present(0, 0)`) | `60.00 FPS` | `59.93 FPS` (`16.687 ms`) | — |

---

## Quick Start

1. Download or build the binaries (`pacelock.exe` and `pacelock_hook64.dll` must be in the same folder).
2. Run **`pacelock.exe`**.
3. Pick an FPS preset (`30`, `60`, `90`, `120`, `144`, `Unl`) or enter a custom FPS value.
4. Select your running 64-bit game from the **Target Process** dropdown and click **Inject** (or enable **Auto-Inject**).

### Global Hotkeys

| Shortcut | Action |
| :--- | :--- |
| `Ctrl + Alt + F12` | Toggle FPS Limiter ON / OFF |
| `Ctrl + Alt + ↑` | Increase FPS limit by `+5` |
| `Ctrl + Alt + ↓` | Decrease FPS limit by `-5` |
| `Ctrl + Alt + 0` | Set Unlimited (`0` FPS) |

---

## Architecture

```text
┌──────────────────────────┐        Shared Memory         ┌────────────────────────────┐
│      pacelock.exe        │◄────(RTSSLite_SharedConfig)──►│    pacelock_hook64.dll     │
│                          │                              │  (Injected into Game x64)  │
│ • Dark-mode Win32 GUI    │                              │                            │
│ • Live Frametime Graph   │                              │ • x64 Inline Trampoline    │
│ • Global Hotkeys         │                              │ • DXGI Present / Present1  │
│ • DLL Injector & Watcher │                              │ • QPC + HighResTimer+Spin  │
└──────────────────────────┘                              └────────────────────────────┘
```

### Project Structure

```text
├── assets/
│   └── preview.png           # Control panel screenshot
├── common/
│   └── shared_config.h       # Shared memory struct & constants
├── hook_dll/
│   ├── main.cpp              # DLL entry point & shared memory setup
│   ├── dxgi_hook.cpp         # Dummy swapchain vtable lookup & Present/Present1 detours
│   ├── x64_hook.cpp          # x64 instruction-length-aware trampoline & jump-chain hooker
│   └── frame_pacer.cpp       # QPC + High-Res Waitable Timer + Spin-Wait pacer
├── tray_app/
│   ├── tray_main.cpp         # Tray icon, global hotkeys, INI persistence, auto-inject timer
│   ├── gui_window.cpp        # Minimalist dark-mode GUI + double-buffered frametime graph
│   └── injector.cpp          # 64-bit process enumeration & LoadLibraryW injector
├── tests/
│   ├── test_frame_pacer.cpp  # Hook & FramePacer precision unit tests
│   └── dx11_test_window.cpp  # Minimal DX11 SwapChain end-to-end test
└── build.ps1                 # MSYS2 MinGW-w64 (UCRT64) build script
```

---

## Building from Source

Requires **MSYS2 MinGW-w64 UCRT64** (`g++` with C++17 support):

```powershell
.\build.ps1
```

Outputs will be placed in `dist/`:
- `dist\pacelock.exe`
- `dist\pacelock_hook64.dll`
- `dist\test_frame_pacer.exe`
- `dist\dx11_test_window.exe`

---

## Disclaimer & Limitations

- **Anti-Cheat:** User-mode `CreateRemoteThread` + `LoadLibraryW` injection with an unsigned DLL will be blocked by kernel-level anti-cheat systems (Vanguard, Easy Anti-Cheat, BattlEye). Intended for single-player games, benchmarking, and non-kernel-AC titles.
- **64-bit DX11/DX12 only:** 32-bit (x86) processes, OpenGL, and Vulkan are not currently supported.
