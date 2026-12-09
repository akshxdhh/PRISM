# Changelog

All notable changes to **PRISM** are documented in this file.

## [Unreleased] - Production Readiness & Automation

### Added
- **GitHub Actions CI/CD (`.github/workflows/ci.yml`)**: Automated Debug and Release builds on Windows x64 (`windows-ninja-debug`, `windows-ninja-release` + Mesa software OpenGL CTest verification) and Linux x64 (`linux-ninja-debug`, `linux-ninja-release` + `xvfb-run` testing).
- **Automated Portable Release Pipeline (`.github/workflows/release.yml`)**: Tag-triggered (`v*`) Windows x64 Release build, automated pre-package tests, `scripts/package_windows_release.ps1` execution, strict bundle integrity checks, SHA256 `.sha256` generation, and automatic GitHub Release publishing.
- **Reproducible Performance Benchmark (`benchmarks/PrismBenchmark.cpp` / `prism_bench`)**: Deterministic synthetic H.264+AAC clip generator measuring decode FPS/ms, queue latency, preview FPS, CPU prep, GPU render time, dropped frames, offline export throughput, and resident RAM across `720p`, `1080p`, `1440p`, and `4K` with CSV/JSON exports.
- **Linux Build & Platform Abstractions**: Added `linux-ninja-debug` / `linux-ninja-release` CMake presets, FreeType 2 glyph rasterization (`PRISM_HAS_FREETYPE`), `zenity`/`kdialog` native dialog fallback, XDG config/log paths, `/proc/self/statm` working-set reporting, and non-Win32 GLFW window framing.
- **Expanded CPU Unit Test Coverage (`tests/PrismFoundationTests.cpp`)**: Split tests into `unit` (headless CPU) and `gpu` (OpenGL 4.6) suites and added deterministic tests for `ConfigManager` error paths & round-trip serialization, `VideoDecoder` metadata/audio probing, `BoundedFrameQueue` multi-threaded concurrency/close unblocking, and export configuration/container validation.
- **Documentation & Issue Templates**: Added `docs/BENCHMARKS.md`, `docs/CROSS_PLATFORM_ASSESSMENT.md`, `docs/screenshots/` gallery, `CHANGELOG.md`, and GitHub issue templates (`.github/ISSUE_TEMPLATE/`).

## [1.1.0] - NEXUS Visual Overhaul, Borderless Chrome & Audio Export

### Added
- **Borderless Windows Chrome**: Custom Win32 subclass (`app/Window.cpp`) removing native title bars and implementing top-bar dragging, double-click maximize/restore, invisible outer resize edges, and custom `Minimize` / `Maximize` / `Close` controls.
- **NEXUS Design System**: Dark `#080908` / `#141613` surfaces paired with selective `#D7FF00` acid-lime accents, `Bebas Neue` condensed headers, `Inter` UI typography, technical viewport grid, and compact side rail.
- **PRISM v1.1 Glyph Intelligence**: Weighted multi-feature character matching (luminance, ink coverage, horizontal/vertical/diagonal edge density, spatial structure, local contrast), temporal hysteresis anti-flicker, and `F9` Developer Diagnostics (`Luminance`, `Edges`, `Coverage`, `Source vs Rendered Luma`, live glyph histogram, v1.0 vs v1.1 A/B switch).
- **Configurable Source Audio Export**: Automatic audio stream probing (`codec`, sample rate, channels), `AUDIO` panel inside Export modal (`Include original audio`), compatible stream copy or automatic transcoding (`AAC` for MP4, `Opus` for WebM), `[Start, End]` trim sync, and automatic disablement for silent inputs or `GIF`/`PNG`/`PNG Sequence`.

## [1.0.0] - Initial Offline Windows Studio

### Added
- Asynchronous local FFmpeg video decoding (`AsyncVideoPlayer` + `BoundedFrameQueue`) supporting `.mp4`, `.mov`, `.mkv`, `.webm`, VFR media, timeline seeking, and frame-by-frame stepping.
- OpenGL 4.6 GPU-instanced ASCII rendering engine with precomputed glyph atlas (`Standard`, `Dense`, `Extended ASCII`, `Geometric`, `Minimal`), 4 colour modes, and 8 toggleable shader effects (`Bloom`, `Glow`, `Scanlines`, `Chromatic Aberration`, `Film Grain`, `Glitch`, `Wave Distortion`, `Colour Gradients`).
- Offline export engine supporting MP4, WebM, Animated GIF, PNG, and PNG Sequence, plus Windows portable bundle script (`scripts/package_windows_release.ps1`).
