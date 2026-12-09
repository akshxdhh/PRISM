# PRISM Cross-Platform Support Assessment

This document audits PRISM's platform dependencies across **Windows**, **Linux**, and **macOS** based on direct inspection of the codebase, build system, and graphics pipeline.

**Windows 10 / 11 (x64)** is the sole currently supported platform.

---

## Summary Matrix

| Platform | Status | Graphics Backend | Windowing & Dialogs | Glyph Rasterizer | Media Stack |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Windows 10/11 x64** | **Supported** | OpenGL 4.6 Core (verified on RTX 4050) | Custom Win32 borderless chrome (`WM_NCHITTEST` resize, caption buttons) + `IFileOpenDialog` / `GetOpenFileNameW` | Win32 GDI (`CreateFontW` + `GetDIBits`) | Auto-fetched or system FFmpeg 8.1 GPL shared DLLs |
| **Linux x64** | **Not Implemented (Roadmap)** | Requires OpenGL 4.6 Core drivers (Mesa 20+ / NVIDIA / AMD) | Requires native WM or custom X11/Wayland framing + `zenity`/`kdialog` or portal picker | Requires FreeType 2 / Fontconfig glyph rasterization | System FFmpeg (`libavformat`, `libavcodec`, `libavutil`, `libswscale`, `libswresample`) via `pkg-config` |
| **macOS** | **Unsupported (Blocked)** | Apple caps macOS OpenGL Core Profile at **4.1** | Would require Cocoa borderless framing & `NSOpenPanel` wrapper | Would need CoreText or FreeType 2 | Homebrew FFmpeg via `pkg-config` |

---

## Detailed Subsystem Audit

### 1. OpenGL 4.6 Core & GLSL `#version 460 core` (Critical Platform Boundary)
- Every shader under `assets/shaders/` (`ascii_analysis.frag`, `ascii_analysis_legacy.frag`, `ascii_diag.frag`, `ascii_effects.frag`, `ascii_instanced.frag`, `ascii_instanced.vert`, `bloom_blur.frag`, `fullscreen_quad.frag`, `fullscreen_quad.vert`) requires `#version 460 core`, and `CMakeLists.txt` generates GLAD 2 specifically for `gl:core=4.6`.
- `app/Window.cpp` explicitly requests `GLFW_CONTEXT_VERSION_MAJOR = 4`, `GLFW_CONTEXT_VERSION_MINOR = 6`, `GLFW_OPENGL_PROFILE = GLFW_OPENGL_CORE_PROFILE`.
- **macOS Blocker**: Apple deprecated OpenGL in macOS 10.14 and freezes macOS OpenGL Core Profile at **OpenGL 4.1 (`#version 410`)**. Context creation fails immediately on macOS unless the graphics backend is migrated to Metal or MoltenVK.

### 2. Window Management & Borderless Chrome (`app/Window.cpp`)
- Subclasses the GLFW `HWND` via `SetWindowLongPtrW` (`BorderlessWndProc`) to implement `WM_NCHITTEST` invisible outer resize borders, `WM_NCCALCSIZE` title-bar removal, `DwmExtendFrameIntoClientArea`, `WM_GETMINMAXINFO` taskbar-safe maximize bounds, and custom top-bar caption actions (`minimize()`, `toggleMaximize()`, `requestClose()`).

### 3. Native File & Folder Dialogs (`ui/MainWindow.cpp`)
- Uses `GetOpenFileNameW` for video selection and `IFileOpenDialog` (`FOS_PICKFOLDERS`) for export folder picking.

### 4. Glyph Atlas Font Rasterization (`rendering/GlyphAtlas.cpp`)
- Uses Win32 GDI (`CreateCompatibleDC`, `CreateDIBSection`, `CreateFontW`, `GetGlyphIndicesW`, `ExtTextOutW`) against `Consolas` / `Segoe UI Symbol`, paired with procedural block-element rasterization (`rasterizeBlockElement`).

### 5. Filesystem & Memory Telemetry (`utils/Paths.cpp`)
- Uses `GetModuleFileNameW`, `%LOCALAPPDATA%/PRISM`, `portable.flag` beside `prism.exe`, and `GetProcessMemoryInfo` (`PROCESS_MEMORY_COUNTERS_EX`) for live working-set telemetry.

---

## Future Porting Roadmap

- **Linux**: Add FreeType 2 glyph rasterization in `GlyphAtlas.cpp`, XDG config/log paths and `/proc/self/statm` in `Paths.cpp`, non-Win32 GLFW window chrome gating in `Window.cpp`, and `xdg-desktop-portal` / `zenity` / `kdialog` file pickers in `MainWindow.cpp`.
- **macOS**: Introduce a Rendering Hardware Interface (RHI) supporting **Metal** or **Vulkan/MoltenVK** with `glslang` + `SPIRV-Cross` shader translation, `NSWindow` / `NSOpenPanel` wrappers, and CoreText glyph rasterization.
