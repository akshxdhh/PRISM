# PRISM Performance Benchmarks

This document describes PRISM's reproducible benchmark harness (`benchmarks/PrismBenchmark.cpp` / target `prism_bench`), measurement methodology, and measured results across **720p**, **1080p**, **1440p**, and **4K** media.

---

## Benchmark Architecture & Methodology

`prism_bench` executes all stages strictly locally without mock timings or external downloads:

1. **Deterministic Media Generation**:
   For each requested resolution (`720p` = `1280x720`, `1080p` = `1920x1080`, `1440p` = `2560x1440`, `4K` = `3840x2160`), `prism_bench` generates an in-process synthetic MP4 clip using FFmpeg (`libx264` CRF 17 + stereo 48 kHz AAC) containing moving luminance gradients, radial structures, and high-frequency edge bars.
2. **Decode & Queue Latency Measurement**:
   Uses `prism::video::AsyncVideoPlayer` + `BoundedFrameQueue` to decode frames asynchronously while timing average per-frame decode latency (`decodeAvgMs` / `decodeFps`) and handoff queue latency (`queueLatencyMs`).
3. **Interactive Preview Path (`ascii::AsciiRenderer` + `effects::EffectChain`)**:
   Measures real-time OpenGL 4.6 preview throughput (`previewFps`, `cpuFramePrepMs`, `gpuRenderMs`, `droppedFramesAt60Hz`, active ASCII grid dimensions, and adaptive `previewRenderResolution`) separately from offline export.
4. **Offline Export Path (`export::ExportManager`)**:
   Runs an end-to-end offline MP4 + AAC audio export pass using `Quality` fidelity (`ultra` full-resolution render target matching source pixels) and records `exportFps`, `exportRealtimeRatio`, `exportTotalMs`, `exportBytes`, and live process resident working set (`workingSetMB`).

> **Preview vs. Export Independence**: Interactive preview honors the selected preset (`Performance`, `Balanced`, `Quality`, `Ultra`) and adaptive preview resolution scaling, whereas offline export always renders at maximum ASCII quality at the configured output dimensions.

---

## Reference Hardware Run (`Balanced` Preview Preset)

Executed directly with:
```powershell
.\build\windows-ninja-release\prism_bench.exe --resolutions 720p,1080p,1440p,4k --frames 30 --quality Balanced --json bench_results.json --csv bench_results.csv
```

- **CPU**: AMD Ryzen 7 170 with Radeon Graphics (16 logical threads)
- **GPU**: NVIDIA GeForce RTX 4050 Laptop GPU/PCIe/SSE2 (6141 MB total VRAM, 4735 MB available at start of run)
- **OpenGL**: `4.6.0 NVIDIA 610.88`
- **Frames per resolution**: `30` (`1280x720` through `3840x2160`, 30.00 FPS source)
- **Preview Quality Tier**: `Balanced` (Preview viewport `1152x648`, ASCII grid `167x63` cells)

### Measured Results Table

| Resolution | Dimensions | Decode FPS (ms/frame) | Queue Latency | Preview FPS | CPU Prep (ms) | GPU Render (ms) | Dropped @ 60Hz | Export FPS (Realtime Ratio) | Total Export Time | Output Size | Peak Working Set |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **720p** | `1280x720` | **636.14** (1.57 ms) | 0.31 ms | **991.96** | 0.34 ms | 0.66 ms | `0` | **37.91** (1.26x) | 791.4 ms | 5.44 MB | 166 MB |
| **1080p** | `1920x1080` | **293.10** (3.41 ms) | 0.63 ms | **251.04** | 0.67 ms | 3.31 ms | `0` | **21.52** (0.72x) | 1,394.2 ms | 9.01 MB | 205 MB |
| **1440p** | `2560x1440` | **168.67** (5.93 ms) | 1.16 ms | **122.60** | 1.18 ms | 6.97 ms | `0` | **12.33** (0.41x) | 2,432.3 ms | 12.75 MB | 240 MB |
| **4K** | `3840x2160` | **71.60** (13.97 ms) | 2.61 ms | **122.08** | 2.91 ms | 5.28 ms | `0` | **6.57** (0.22x) | 4,566.3 ms | 19.07 MB | 314 MB |

### Key Observations
- **Real-time 60 FPS preview across all four tiers**: Even at `3840x2160` (4K), OpenGL 4.6 preview runs at **122.08 FPS** (`2.91 ms` CPU upload prep + `5.28 ms` GPU analysis & instanced glyph pass) with **0 dropped frames** against a 60 Hz display budget.
- **Bounded memory footprint**: Resident working set scales smoothly from **166 MB** (720p) to **314 MB** (4K) while handling H.264 decode, OpenGL FBOs, and offline `libx264` + AAC encoding.
- **Offline export scaling**: Offline export renders and encodes full source-resolution ASCII output (`1280x720` up to `3840x2160` PNG/framebuffer readback -> `yuv420p` H.264), trading throughput intentionally for full visual fidelity.

---

## Running Benchmarks Yourself

After building the Release preset (`cmake --build --preset windows-ninja-release`), run:

```powershell
# Full 720p -> 4K suite with JSON + CSV reports
.\build\windows-ninja-release\prism_bench.exe `
  --resolutions 720p,1080p,1440p,4k `
  --frames 60 `
  --quality Balanced `
  --json benchmark_results.json `
  --csv benchmark_results.csv

# Preview-only mode (skips offline FFmpeg export encode)
.\build\windows-ninja-release\prism_bench.exe --resolutions 1080p,4k --quality Ultra --skip-export
```

### Supported CLI Options
- `--resolutions <list>`: Comma-separated subset of `720p`, `1080p`, `1440p`, `4k`
- `--frames <N>`: Synthetic frames generated and processed per resolution tier
- `--quality <Performance|Balanced|Quality|Ultra>`: Preview quality tier during the preview measurement phase
- `--json <path>`: Write structured hardware metadata and metrics JSON report
- `--csv <path>`: Write tabular CSV benchmark output
- `--skip-export`: Measure decode + preview rendering only
