# PRISM Cross-Platform Support Assessment

This document audits PRISM's platform dependencies across **Windows**, **Linux**, and **macOS** based on direct inspection of the codebase, build system, and graphics pipeline.

**Windows 10 / 11 (x64)** remains the primary supported and production-tested platform.

---

## Summary Matrix

| Platform | Status | Graphics Backend | Windowing & Dialogs | Glyph Rasterizer | Media Stack |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Windows 10/11 x64** | **Primary Supported** | OpenGL 4.6 Core (verified on RTX 4050) | Custom Win32 borderless chrome (`WM_NCHITTEST` resize, caption buttons) + `IFileOpenDialog` / `GetOpenFileNameW` | Win32 GDI (`CreateFontW` + `GetDIBits`) | Auto-fetched or system FFmpeg 8.1 GPL shared DLLs |
| **Linux x64** | **Experimental / CI-Built** | OpenGL 4.6 Core (Mesa `llvmpipe` / Vulkan-backed / NVIDIA / AMD proprietary drivers) | Native WM frame (`glfwWindowHint(GLFW_DECORATED, GLFW_FALSE)` gated to `_WIN32`) + `zenity` / `kdialog` subprocess fallback | FreeType 2 (`PRISM_HAS_FREETYPE`) scanning system monospace fonts + procedural block fallback | System `pkg-config` (`libavformat`, `libavcodec`, `libavutil`, `libswscale`, `libswresample`) |
| **macOS** | **Unsupported (Blocked)** | Apple caps macOS OpenGL Core Profile at **4.1** | Would require Cocoa borderless framing & `NSOpenPanel` wrapper | Would need CoreText or FreeType 2 + Fontconfig | Homebrew FFmpeg via `pkg-config` |

---

## Detailed Subsystem Audit

### 1. OpenGL 4.6 Core & GLSL `#version 460 core` (Critical Platform Boundary)
- Every shader under `assets/shaders/` (`ascii_analysis.frag`, `ascii_analysis_legacy.frag`, `ascii_diag.frag`, `ascii_effects.frag`, `ascii_instanced.frag`, `ascii_instanced.vert`, `bloom_blur.frag`, `fullscreen_quad.frag`, `fullscreen_quad.vert`) requires `#version 460 core`, and `CMakeLists.txt` generates GLAD 2 specifically for `gl:core=4.6`.
- `app/Window.cpp` explicitly requests `GLFW_CONTEXT_VERSION_MAJOR = 4`, `GLFW_CONTEXT_VERSION_MINOR = 6`, `GLFW_OPENGL_PROFILE = GLFW_OPENGL_CORE_PROFILE`.
- **Windows / Linux Impact**: Supported natively by modern NVIDIA/AMD/Intel drivers (Windows) and Mesa 20+/NVIDIA drivers (Linux).
- **macOS Blocker**: Apple deprecated OpenGL in macOS 10.14 and freezes macOS OpenGL Core Profile at **OpenGL 4.1 (`#version 410`)**. Context creation fails immediately on macOS unless the graphics backend is migrated or abstracted. PRISM deliberately preserves OpenGL 4.6 rather than degrading shader quality.

### 2. Window Management & Borderless Chrome (`app/Window.cpp`)
- **Windows**: Subclasses the GLFW `HWND` via `SetWindowLongPtrW` (`BorderlessWndProc`) to implement `WM_NCHITTEST` invisible outer resize borders, `WM_NCCALCSIZE` title-bar removal, `DwmExtendFrameIntoClientArea`, `WM_GETMINMAXINFO` taskbar-safe maximize bounds, and custom top-bar caption actions (`minimize()`, `toggleMaximize()`, `requestClose()`).
- **Linux**: `GLFW_DECORATED = GLFW_FALSE` is guarded behind `#ifdef _WIN32` so X11/Wayland keeps normal compositor/window-manager decorations, dragging, and resizing.

### 3. Native File & Folder Dialogs (`ui/MainWindow.cpp`)
- **Windows**: Uses `GetOpenFileNameW` for video selection and `IFileOpenDialog` (`FOS_PICKFOLDERS`) for export folder picking.
- **Linux**: Uses `runLinuxCommandCapture()` to invoke `zenity --file-selection` or `kdialog --getopenfilename` / `--getexistingdirectory` if available in the desktop environment; if neither is installed, returns an empty string cleanly (the user can still drag-and-drop media or type paths directly in the export dialog).

### 4. Glyph Atlas Font Rasterization (`rendering/GlyphAtlas.cpp`)
- **Windows**: Uses Win32 GDI (`CreateCompatibleDC`, `CreateDIBSection`, `CreateFontW`, `GetTextMetricsW`, `TextOutW`) against `Consolas`, falling back to `Courier New` / `Lucida Console`.
- **Linux**: Uses **FreeType 2** (`PRISM_HAS_FREETYPE=1`, discovered optionally via `find_package(Freetype QUIET)` in `CMakeLists.txt`), probing standard system monospace paths (`DejaVuSansMono.ttf`, `LiberationMono-Regular.ttf`, `UbuntuMono-R.ttf`) while keeping procedural Unicode block-element rasterization (`rasterizeBlockElement`) identical across platforms.

### 5. Filesystem, Memory Telemetry & Executable Paths (`utils/Paths.cpp`)
- **Windows**: Uses `GetModuleFileNameW`, `%APPDATA%/PRISM` (`AppDataPaths::writableDataRoot`), `portable.flag` beside `prism.exe`, and `GetProcessMemoryInfo` (`PROCESS_MEMORY_COUNTERS_EX`) for live working-set telemetry.
- **Linux**: Resolves `/proc/self/exe` for executable directory (`executableDir`), `$XDG_DATA_HOME/PRISM` or `$HOME/.local/share/PRISM` for persistent config/logs, and `/proc/self/statm` resident page counts (`sysconf(_SC_PAGESIZE)`) for `processWorkingSetMB()`.

### 6. Build Presets & Linux CI (`CMakePresets.json`, `.github/workflows/ci.yml`)
- Added `linux-ninja-debug` and `linux-ninja-release` configure/build/test presets (`PRISM_AUTO_FETCH_FFMPEG=OFF`, resolving system FFmpeg libraries through `pkg-config`).
- GitHub Actions (`ci.yml`) compiles both Debug and Release on `ubuntu-24.04` and runs both `--test-suite=unit` and `xvfb-run` Mesa software GL (`MESA_GL_VERSION_OVERRIDE=4.6`) tests.

---

## macOS Support Roadmap (Deferred — Not Implemented)

To ship PRISM natively on macOS without compromising visual quality or GPU throughput, the following architectural changes are required:

1. **Rendering Hardware Interface (RHI) Abstraction (`rendering/`)**:
   - Introduce a slim backend interface abstracting texture uploads, offscreen FBO passes (`ascii_analysis`, `ascii_instanced`, `bloom_blur`, `ascii_effects`), instanced draw dispatch, and uniform buffer bindings.
   - Implement a **Metal** backend (Apple native) or **Vulkan / MoltenVK** backend alongside the existing **OpenGL 4.6** backend.
   - Cross-compile GLSL shaders via `glslang` + `SPIRV-Cross` (GLSL -> MSL/SPIR-V) at build time rather than maintaining duplicate shaders.
2. **Cocoa Windowing & Dialogs (`app/`, `ui/`)**:
   - Integrate macOS borderless `NSWindow` (`NSWindowStyleMaskTitled | NSWindowStyleMaskFullSizeContentView`) for custom header dragging if parity with Windows chrome is desired.
   - Wrap `NSOpenPanel` in Objective-C++ (`PlatformDialogs_mac.mm`) for file and directory pickers.
3. **Typography (`rendering/GlyphAtlas.cpp`)**:
   - Add CoreText monospace glyph rasterization (`CTFontCreateWithName("Menlo")` / `SFMono`) or bundle FreeType2.
4. **Universal Binary Packaging & Signing**:
   - Package `.app` bundle with Homebrew/static FFmpeg dylibs (`install_name_tool` + `otool -L` relocations) and macOS codesigning/notarization.

Until a Metal/RHI backend exists, macOS builds are intentionally excluded from supported platforms and CI.
