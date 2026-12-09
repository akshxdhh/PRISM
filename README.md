<div align="center">

# PRISM

**Local GPU-Accelerated Video-to-ASCII Studio (C++20 / OpenGL 4.6 Core / FFmpeg)**

[![CI](https://github.com/akshxdhh/PRISM/actions/workflows/ci.yml/badge.svg)](https://github.com/akshxdhh/PRISM/actions/workflows/ci.yml)
![Platform](https://img.shields.io/badge/platform-Windows%2010%2F11%20x64%20%7C%20Linux%20(Experimental)-D7FF00?style=flat-square&labelColor=080908)
![Graphics](https://img.shields.io/badge/OpenGL-4.6%20Core-141613?style=flat-square&labelColor=080908)
![License](https://img.shields.io/badge/license-GPL%20v3-303329?style=flat-square&labelColor=080908)

*Signal to ASCII. 100% offline GPU character synthesis, multi-feature glyph intelligence, real-time shader effects, and local FFmpeg encoding.*

[Demo & Gallery](#demo--visual-gallery) · [Download Portable Release](#download--portable-installation) · [Benchmarks](docs/BENCHMARKS.md) · [Cross-Platform Audit](docs/CROSS_PLATFORM_ASSESSMENT.md) · [Build & Test](#building-testing--benchmarking)

</div>

---

## Demo & Visual Gallery

### Walkthrough Demo Video (Placeholder — Interactive Recording Checklist)

> **Status:** No synthetic demo video is committed here; an unlocked interactive Windows session is required to record cursor movement and live interactions cleanly (`SetCursorPos` is blocked under lock-screen/headless isolation).

Once captured (`1280x800` or `1440x900`, `30 FPS`, ~30–45 seconds via OBS Studio or Xbox Game Bar), save as `docs/media/prism_demo.mp4` using this shot list:

1. **00:00 – 00:05 · Application Launch**: Start `prism.exe` cleanly into the borderless NEXUS dark canvas (`DROP MEDIA HERE`).
2. **00:05 – 00:11 · Video Import**: Drag-and-drop an MP4/MOV/WebM clip (with audio) onto the viewport; show `01 // VIDEO` metadata populate.
3. **00:11 – 00:17 · Original vs. ASCII Comparison**: Toggle `ORIGINAL` <-> `ASCII` in the preview toolbar and adjust character density (`LOW` / `MED` / `HIGH`).
4. **00:17 – 00:24 · Real-Time GPU Effects**: Enable `05 // EFFECTS`, dial `Bloom`, `Scanlines`, `Chromatic Aberration`, and `Master Mix`.
5. **00:24 – 00:31 · Playback & Scrubbing**: Play/Pause (`Space`), drag the lime timeline playhead, and step frames (`Left` / `Right`).
6. **00:31 – 00:40 · Offline Export & Audio Control**: Open `EXPORT`, inspect `AUDIO // AAC`, toggle `Include original audio` enabled/disabled, and start/cancel or complete a local export.

### Screenshot Gallery (`docs/screenshots/`)

| Idle NEXUS Workspace | GPU ASCII Reconstruction |
| :---: | :---: |
| ![Idle Workspace](docs/screenshots/01_idle_workspace.png) | ![ASCII Preview](docs/screenshots/02_ascii_preview.png) |
| **Original vs. ASCII Reference** | **GPU Effects & Live Telemetry** |
| ![Original Source](docs/screenshots/03_original_comparison.png) | ![Effects and Telemetry](docs/screenshots/04_effects_telemetry.png) |
| **Offline Export & Audio Dialog** | **Developer Diagnostics (`F9`)** |
| ![Export Modal](docs/screenshots/05_export_modal.png) | ![Developer Diagnostics](docs/screenshots/09_developer_diagnostics.png) |

Visual PDF walkthrough: [PRISM_Screenshots_Guide.pdf](PRISM_Screenshots_Guide.pdf)

---

## Features Overview

- **Custom Borderless NEXUS Workspace**: `#080908` / `#141613` dark canvas paired with selective `#D7FF00` acid-lime accents, `Bebas Neue` display headings, `Inter` controls, Win32 header dragging, double-click maximize/restore, invisible outer resize borders, and custom caption buttons.
- **PRISM v1.1 Glyph Intelligence Engine**: OpenGL 4.6 GPU glyph analysis and instanced rendering weighting luminance, ink coverage, horizontal/vertical/diagonal edge density, spatial structure, and local contrast, with temporal hysteresis anti-flicker.
- **5 Character Sets & 4 Colour Modes**: `Standard`, `Dense`, `Extended ASCII`, `Geometric`, and `Minimal` collections; `Full RGB`, `256-Color`, `Monochrome`, and `Grayscale` colour modes; `Density` presets (`LOW`, `MED`, `HIGH`, `FINE`), scale, and spacing controls.
- **8 Toggleable Shader Effects**: `Bloom`, `Glow`, `Scanlines`, `Chromatic Aberration`, `Film Grain`, `Glitch`, `Wave Distortion`, and `Colour Gradients` with individual intensities plus `Master Mix`.
- **Asynchronous Local Video Engine**: Non-blocking FFmpeg decode thread, bounded thread-safe frame queues, variable-frame-rate (VFR) synchronization, scrubbing, and frame-by-frame stepping (`.mp4`, `.mov`, `.mkv`, `.webm`, and more).
- **Offline Multi-Format Export with Configurable Audio**: Export at full Ultra fidelity to **MP4 (H.264)**, **WebM (VP9/VP8)**, **Animated GIF**, **PNG Image**, or **PNG Sequence**, preserving trimmed synchronized source audio (stream copy or AAC/Opus transcoding) or stripping audio cleanly.
- **Independent Preview Tiers**: `Performance`, `Balanced`, `Quality`, and `Ultra` presets with optional adaptive preview resolution that never throttle offline export quality.

---

## Architecture Overview

```text
app/        Entry point, Win32/GLFW borderless windowing, OpenGL 4.6 bootstrap, main loop
core/       AppState, data models, FrameData, JSON configuration serialization (ConfigManager)
ui/         Dear ImGui NEXUS custom theme, widgets, icons, modals (decoupled from rendering)
video/      RAII FFmpeg video/audio probing, async decoder, BoundedFrameQueue
rendering/  GlyphAtlas (GDI on Windows / FreeType on Linux), Sobel analysis, instanced GL 4.6 & shaders
effects/    Modular grading and post-process effect chain configuration
export/     Offline frame-by-frame renderer, FFmpeg muxer/encoder, audio sync & stream copy
utils/      Thread-safe logger, Result<T>/Error, portable & OS user-data path resolution
benchmarks/ Reproducible 720p -> 4K synthetic benchmark harness (prism_bench)
tests/      doctest + CTest unit and GPU integration test suites
scripts/    Windows portable bundle packaging script (package_windows_release.ps1)
assets/     #version 460 core GLSL shaders, SIL OFL 1.1 fonts, icons, default config
```

---

## Download & Portable Installation

Automated portable Windows releases are published on tagged builds (`v*`) via [GitHub Releases](https://github.com/akshxdhh/PRISM/releases).

1. Download **`PRISM-<version>-win64-portable.zip`** and **`PRISM-<version>-win64-portable.zip.sha256`**.
2. Verify archive integrity before extracting:
   ```powershell
   certutil -hashfile .\PRISM-1.0.0-win64-portable.zip SHA256
   Get-Content .\PRISM-1.0.0-win64-portable.zip.sha256
   ```
3. Extract the archive anywhere on Windows 10/11 (x64) and launch `prism.exe`.
   - `portable.flag` keeps configuration and session logs stored beside `prism.exe` with zero registry modifications or external runtime installers required.

### Packaging Locally

```powershell
cmake --preset windows-ninja-release
cmake --build --preset windows-ninja-release
ctest --preset windows-ninja-release --output-on-failure
powershell -ExecutionPolicy Bypass -File .\scripts\package_windows_release.ps1 -Version 1.0.0
```

---

## Cross-Platform Support

| Platform | Status | Notes |
| :--- | :--- | :--- |
| **Windows 10 / 11 (x64)** | **Primary Supported** | Borderless Win32 chrome, GDI glyphs, auto-fetched FFmpeg 8.1 DLLs, portable ZIP releases |
| **Linux (x64)** | **Experimental (CI Built)** | Compiles & tests via `linux-ninja-debug` / `linux-ninja-release`; uses FreeType 2, XDG paths, `zenity`/`kdialog` dialogs, and system FFmpeg |
| **macOS** | **Unsupported** | Apple caps OpenGL at **4.1** (`#version 410`); PRISM requires **OpenGL 4.6 Core** (`#version 460 core`) |

See [docs/CROSS_PLATFORM_ASSESSMENT.md](docs/CROSS_PLATFORM_ASSESSMENT.md) for the full subsystem audit and macOS Metal/RHI migration roadmap.

---

## Performance Benchmarks

Measured directly on **AMD Ryzen 7 170 (16T)** + **NVIDIA GeForce RTX 4050 Laptop GPU (6 GB VRAM, OpenGL 4.6)** using deterministic `libx264` CRF 17 + 48 kHz AAC test media (`Balanced` preview tier, `1152x648` preview canvas, `167x63` ASCII grid):

| Input | Decode FPS | Preview FPS (GPU ms) | Dropped @ 60Hz | Offline Export FPS | Resident RAM |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **720p** (`1280x720`) | 636.14 FPS | **991.96 FPS** (0.66 ms) | 0 | 37.91 FPS (1.26x) | 166 MB |
| **1080p** (`1920x1080`) | 293.10 FPS | **251.04 FPS** (3.31 ms) | 0 | 21.52 FPS (0.72x) | 205 MB |
| **1440p** (`2560x1440`) | 168.67 FPS | **122.60 FPS** (6.97 ms) | 0 | 12.33 FPS (0.41x) | 240 MB |
| **4K** (`3840x2160`) | 71.60 FPS | **122.08 FPS** (5.28 ms) | 0 | 6.57 FPS (0.22x) | 314 MB |

Full methodology and CLI instructions: [docs/BENCHMARKS.md](docs/BENCHMARKS.md).

---

## Building, Testing & Benchmarking

### Prerequisites
- **Windows**: CMake 3.24+, Ninja (or Visual Studio 2022), C++20 compiler (MinGW-w64 GCC 13+ UCRT64 or MSVC 19.3x+), Python 3 + `jinja2` (GLAD 2 generator).
- **Linux (Ubuntu 24.04)**: `cmake ninja-build g++ pkg-config python3-jinja2 libgl-dev libgl1-mesa-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libfreetype-dev libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev`.

### Configure, Build & Run Tests

```powershell
# Windows Debug & CPU/GPU Test Suite
cmake --preset windows-ninja-debug
cmake --build --preset windows-ninja-debug
.\build\windows-ninja-debug\prism_tests.exe --test-suite=unit
ctest --preset windows-ninja-debug --output-on-failure

# Windows Release & Benchmarks
cmake --preset windows-ninja-release
cmake --build --preset windows-ninja-release
ctest --preset windows-ninja-release --output-on-failure
.\build\windows-ninja-release\prism_bench.exe --resolutions 720p,1080p,1440p,4k --frames 30 --json bench.json --csv bench.csv
```

```bash
# Linux Debug / Release & Headless Tests
cmake --preset linux-ninja-release
cmake --build --preset linux-ninja-release
./build/linux-ninja-release/prism_tests --test-suite=unit
```

### Keyboard Shortcuts & CLI Flags

| Input | Behavior |
| :--- | :--- |
| `Space` / `Left` / `Right` | Play / Pause, step backward/forward one frame |
| `F11` / `Esc` | Toggle / Exit fullscreen preview |
| `F9` | Toggle Developer Diagnostics (`PRISM v1.1`) |
| `--config <path>` | Load/save custom JSON configuration path |
| `--open <video>` | Auto-load media on startup |
| `--smoke-frames <N>` | Render `N` frames and exit cleanly (CI/smoke check) |

---

## Licensing & Third-Party Notices

PRISM dynamically links FFmpeg (`avcodec-62.dll`, `avformat-62.dll`, `avutil-60.dll`, `swresample-6.dll`, `swscale-9.dll`) compiled under **GNU GPL v3** (`--enable-gpl --enable-version3`), and bundles SIL OFL 1.1 fonts (`Bebas Neue`, `Inter`, `Oswald`). Full license terms and upstream source links are documented in [LICENSE](LICENSE) and [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt).
