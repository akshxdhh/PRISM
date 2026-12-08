# PRISM

**Local GPU-Accelerated Video-to-ASCII Studio (C++20 / OpenGL 4.6 / FFmpeg)**

PRISM is a fast, 100% offline Windows desktop application that converts local videos into high-detail, colour-accurate ASCII art using GPU-instanced glyph rendering, edge-aware glyph matching, real-time shader effects, and local FFmpeg encoding.

Visual walkthrough: [PRISM_Screenshots_Guide.pdf](PRISM_Screenshots_Guide.pdf)

---

## Key Features

- **Borderless NEXUS Desktop Interface**: Custom Win32/GLFW borderless window with header dragging, double-click maximize/restore, invisible edge resizing, custom caption controls (`Minimize`, `Maximize/Restore`, `Close`), condensed display typography (`Bebas Neue` & `Inter`), and acid-lime accents (`#D7FF00`) over dark industrial surfaces (`#080908` / `#141613`).
- **Local FFmpeg Video Pipeline**: Asynchronous non-blocking frame decoding, bounded frame queues, variable-frame-rate (VFR) support, timeline scrubbing, and frame-by-frame stepping for `.mp4`, `.mov`, `.mkv`, `.avi`, `.webm`, and other FFmpeg-supported formats.
- **PRISM v1.1 GPU ASCII Engine**: OpenGL 4.6 Compute/Fragment glyph analysis and instanced rendering with luminance, ink-coverage, Sobel edge orientation matching, temporal stabilization (anti-flicker), 5 glyph collections (`Standard`, `Dense`, `Extended ASCII`, `Geometric`, `Minimal`), and 4 colour modes (`Full RGB`, `256-Color`, `Monochrome`, `Grayscale`).
- **8 Real-Time GPU Effects**: Toggleable `Bloom`, `Glow`, `Scanlines`, `Chromatic Aberration`, `Film Grain`, `Glitch`, `Wave Distortion`, and `Colour Gradients` with per-channel and `Master Mix` intensity controls.
- **Offline Multi-Format Export with Configurable Audio**:
  - Export to **MP4 (H.264)**, **WebM (VP9/VP8)**, **Animated GIF**, **PNG Image**, or **PNG Sequence**.
  - **Source Audio Handling**: Detects audio streams (`codec`, sample rate, channels), defaults to preserving synchronized audio (using compatible stream copy for AAC -> MP4 / Opus -> WebM, or transcoding automatically to AAC / Opus), supports trimmed `[Start, End]` ranges, or removes audio completely when unchecked.
- **Developer Diagnostics (`F9`)**: Live A/B switching between `PRISM v1.1` and `LEGACY v1.0`, diagnostic shader views (`Luminance`, `Edges`, `Coverage`, `Source vs Rendered Luma`), and live glyph distribution histograms.

---

## Tutorial: How to Use PRISM

### 1. Launch & Window Navigation
- Run `prism.exe` from the Release build or extracted portable package (`PRISM-1.0.0-win64`).
- **Move Window**: Drag anywhere on empty space in the top bar.
- **Maximize / Restore**: Double-click the empty top bar or click the square maximize button at the top right.
- **Resize**: Drag any outer window edge or corner.

### 2. Import a Video
- **Drag & Drop** a video file directly onto the **DROP MEDIA HERE** target in the central canvas, **or**
- Click the lime **IMPORT** button in the top bar (or `IMPORT VIDEO` inside the empty-state card) to browse for `.mp4`, `.mov`, `.mkv`, `.avi`, `.webm`, etc.
- Media metadata (`SOURCE`, `RES`, `DURATION`, `RATE`, `CODEC`) automatically populates under `01 // VIDEO` in the right panel.

### 3. Preview, Playback & Comparison
- Switch between **ASCII** and **ORIGINAL** in the preview toolbar to inspect reconstruction fidelity against the raw source.
- Toggle **FIT: WIN** / **1:1** scaling, click **FULLSCREEN** (or press `F11`) for edge-to-edge viewing (`Esc` exits fullscreen), or click **CLOSE** to unload the current video.
- Use the bottom playback bar to **Play/Pause** (`Space`), scrub along the timeline, or step frame-by-frame (`Left` / `Right` arrows).

### 4. Tune ASCII Reconstruction & Image Adjustments
Use the right settings rail (`PANEL` button toggles visibility):
- **02 // PREVIEW QUALITY**: Choose `Performance`, `Balanced`, `Quality`, or `Ultra`, and toggle `Adaptive Preview Resolution`. *(Offline exports always render at full Ultra fidelity regardless of preview tier.)*
- **03 // ASCII SETTINGS**:
  - Set **Density** (`10%–100%`) or quick presets (`LOW` 35%, `MED` 60%, `HIGH` 80%, `FINE` 95%).
  - Choose a character collection (`Standard`, `Dense`, `Extended ASCII`, `Geometric`, `Minimal`), **Character Scale** (`0.50x–2.50x`), **Spacing** (`0.80x–1.60x`), and **Colour Mode** (`Full RGB`, `256-Color`, `Monochrome`, `Grayscale`).
- **04 // IMAGE ADJUSTMENTS**: Fine-tune `Detail`, `Edges` (Sobel directional sensitivity), `Contrast`, `Gamma`, `Saturation`, and `Brightness`, or click **RESET ADJUSTMENTS**.

### 5. Apply GPU Effects & Monitor Performance
- Under **05 // EFFECTS**, enable **Enable Effects**, set **Master Mix**, and toggle individual shader effects with their own intensity sliders.
- Scroll to **06 // PERFORMANCE** to inspect real-time preview FPS, CPU/GPU frame timings, decode latency, dropped frames, render scale, and OpenGL device details.

### 6. Configure Audio & Export Offline
Click **EXPORT** in the top bar to open the export modal:
1. **Format & Resolution**: Pick `MP4 (H.264)`, `WebM (VP9/VP8)`, `Animated GIF`, `PNG Image (Current Frame)`, or `PNG Sequence`, plus resolution preset or custom `Width`/`Height`, `FPS`, `Bitrate (kbps)`, and `Output Quality (%)`.
2. **Range / Trim**: Specify `Start (s)` and `End (s)` (or click `FULL RANGE` / `USE PLAYHEAD` for single PNG capture).
3. **AUDIO Section**:
   - Displays whether the source media contains an audio track (`CODEC // HZ // CH` or `NO AUDIO STREAM DETECTED`).
   - **Include original audio** defaults to enabled for audio-bearing sources in `MP4`/`WebM` exports and automatically disables for `GIF`/`PNG`/`PNG Sequence` or silent videos.
   - Keep it checked to preserve synchronized audio trimmed cleanly to your `[Start, End]` range; uncheck it to export video-only output with zero audio track.
4. **Destination & Run**: Choose a folder (`BROWSE...`) and base filename, then click **START EXPORT**. You can click **CANCEL EXPORT** at any point to abort safely and remove incomplete output files.

### 7. Keyboard Shortcuts
| Key | Action |
| :--- | :--- |
| `Space` | Play / Pause loaded video |
| `Left` / `Right` | Step backward / forward one frame |
| `F11` | Toggle Fullscreen Preview |
| `Esc` | Exit Fullscreen Preview |
| `F9` | Toggle Developer Diagnostics (`PRISM v1.1`) |

---

## Target Platform & Dependencies

- **OS:** Windows 11 / Windows 10 (x64)
- **Graphics API:** OpenGL 4.6 Core (GLAD 2 + GLFW 3.4)
- **UI:** Dear ImGui `v1.91.8-docking` + Win32 custom borderless chrome
- **Media:** FFmpeg (`libavformat`, `libavcodec`, `libavutil`, `libswscale`, `libswresample`)
- **Configuration:** `nlohmann/json v3.11.3`
- **Testing:** `doctest v2.4.11`

All C/C++ dependencies are resolved reproducibly without hardcoded machine paths:
- **GLFW 3.4**, **GLAD v2.0.8**, **Dear ImGui v1.91.8-docking**, **nlohmann/json v3.11.3**, and **doctest v2.4.11** are fetched via CMake `FetchContent` (or resolved via `find_package`).
- **FFmpeg** is discovered via `FFMPEG_ROOT`, `CMAKE_PREFIX_PATH` / `vcpkg`, `third_party/ffmpeg`, or `pkg-config`. On Windows, when `PRISM_AUTO_FETCH_FFMPEG=ON`, CMake automatically downloads a pinned FFmpeg 8.1.4 Win64 GPL shared dev archive and copies runtime DLLs beside built executables.

---

## Project Structure

```text
app/        Entry point, Win32/GLFW borderless window, OpenGL bootstrap, main loop
core/       AppState, data models, FrameData, JSON configuration manager
ui/         Dear ImGui theme, NEXUS widgets, icons, modals (decoupled from rendering)
video/      RAII FFmpeg video/audio probing, async decoder, bounded frame queues
rendering/  OpenGL 4.6 glyph atlas, Sobel analysis, instanced ASCII & effects shaders
effects/    Effect chain configuration and modular grading effects
export/     Offline export manager, FFmpeg muxer/encoder with audio sync & stream copy
utils/      Thread-safe logger, Result<T>/Error, portable/AppData path resolution
assets/     GLSL shaders, bundled SIL OFL 1.1 fonts, icons, default configuration
tests/      doctest + CTest unit and integration test suite
scripts/    Windows portable release packaging script
cmake/      FindFFmpeg.cmake module
```

---

## Building from Source & Testing

### Prerequisites
- CMake 3.24+
- Ninja (or Visual Studio 2022)
- C++20 compiler (MinGW-w64 GCC 13+ UCRT64 or MSVC 19.3x+)
- Python 3 + `jinja2` (for GLAD 2 code generation during configure)

### Ninja Presets (Debug & Release)

```powershell
# Configure & build Debug
cmake --preset windows-ninja-debug
cmake --build --preset windows-ninja-debug
ctest --preset windows-ninja-debug --output-on-failure

# Configure & build Release
cmake --preset windows-ninja-release
cmake --build --preset windows-ninja-release
ctest --preset windows-ninja-release --output-on-failure
```

### Visual Studio 2022 (Multi-Config)

```powershell
cmake --preset windows-vs2022
cmake --build --preset windows-vs2022-debug
cmake --build --preset windows-vs2022-release
```

### CLI Options

```powershell
# Run Release build directly
.\build\windows-ninja-release\prism.exe

# Optional CLI flags:
#   --config <path>      Load/save configuration at a custom JSON path
#   --open <video>       Open a video automatically at startup
#   --smoke-frames <N>   Render N frames and exit cleanly (automated verification)
```

---

## Packaging Portable Windows Release & Licensing

PRISM dynamically links FFmpeg (`avcodec-62.dll`, `avformat-62.dll`, `avutil-60.dll`, `swresample-6.dll`, `swscale-9.dll`) built under **GNU GPL v3** (`--enable-gpl --enable-version3`), and bundles SIL Open Font License 1.1 fonts (`Bebas Neue`, `Inter`, `Oswald`). Full notices are included in [LICENSE](LICENSE) and [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt).

```powershell
cmake --preset windows-ninja-release
cmake --build --preset windows-ninja-release
powershell -ExecutionPolicy Bypass -File .\scripts\package_windows_release.ps1
```

This outputs a self-contained offline portable folder (`dist/PRISM-1.0.0-win64/`, marked with `portable.flag` so user config and logs stay beside `prism.exe`) and ZIP archive (`dist/PRISM-1.0.0-win64-portable.zip`).
