#include "app/Window.hpp"

#include "app/PrismWindowIcon.hpp"
#include "utils/Log.hpp"

#include <glad/gl.h>
#include <GLFW/glfw3.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

#include <algorithm>
#include <cmath>
#include <utility>

namespace prism::app {

#ifdef _WIN32
namespace {

constexpr const wchar_t* kPrismWin32Prop = L"PRISM_WIN32_DATA";
constexpr DWORD kDwmAttrUseImmersiveDarkMode = 20;
constexpr DWORD kDwmAttrBorderColor = 34;

struct Win32PlatformData {
    Window* owner = nullptr;
    HWND hwnd = nullptr;
    WNDPROC origWndProc = nullptr;
    HBRUSH bgBrush = nullptr;
    bool startMaximized = false;
};

void applyBorderlessChrome(HWND hwnd, bool fullscreen) noexcept {
    if (hwnd == nullptr) {
        return;
    }

    if (fullscreen) {
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_BORDER | WS_DLGFRAME);
        style |= WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    } else {
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style &= ~(WS_CAPTION | WS_BORDER | WS_DLGFRAME);
        style |= WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);

        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        exStyle &= ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);

        const BOOL darkMode = TRUE;
        (void)DwmSetWindowAttribute(hwnd, kDwmAttrUseImmersiveDarkMode, &darkMode, sizeof(darkMode));
        const COLORREF borderColor = RGB(0x30, 0x33, 0x29);  // NEXUS #303329 border
        (void)DwmSetWindowAttribute(hwnd, kDwmAttrBorderColor, &borderColor, sizeof(borderColor));
        const MARGINS margins{0, 0, 0, 0};
        (void)DwmExtendFrameIntoClientArea(hwnd, &margins);
    }

    SetWindowPos(
        hwnd,
        nullptr,
        0, 0, 0, 0,
        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE
    );
}

LRESULT CALLBACK prismBorderlessWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* pdata = reinterpret_cast<Win32PlatformData*>(GetPropW(hwnd, kPrismWin32Prop));
    Window* self = (pdata != nullptr) ? pdata->owner : nullptr;

    if (self == nullptr || pdata == nullptr) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
        case WM_NCCALCSIZE: {
            if (wParam == TRUE && lParam != 0) {
                if (!self->isFullscreen() && IsZoomed(hwnd)) {
                    auto* nc = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (mon != nullptr && GetMonitorInfoW(mon, &mi)) {
                        nc->rgrc[0] = mi.rcWork;
                    }
                }
                return 0;
            }
            break;
        }
        case WM_NCACTIVATE:
            return TRUE;
        case WM_NCPAINT:
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_GETMINMAXINFO: {
            const LRESULT res = CallWindowProcW(pdata->origWndProc, hwnd, msg, wParam, lParam);
            if (!self->isFullscreen() && lParam != 0) {
                HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (mon != nullptr && GetMonitorInfoW(mon, &mi)) {
                    auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
                    mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                    mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                    mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                    mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
                }
            }
            return res;
        }
        case WM_NCHITTEST: {
            if (!self->isFullscreen() && !IsZoomed(hwnd)) {
                RECT rc{};
                if (GetWindowRect(hwnd, &rc)) {
                    const int x = GET_X_LPARAM(lParam);
                    const int y = GET_Y_LPARAM(lParam);
                    const int border = std::max(6, static_cast<int>(std::lround(7.0f * self->contentScale())));
                    const bool left = (x >= rc.left && x < rc.left + border);
                    const bool right = (x < rc.right && x >= rc.right - border);
                    const bool top = (y >= rc.top && y < rc.top + border);
                    const bool bottom = (y < rc.bottom && y >= rc.bottom - border);

                    if (top && left) return HTTOPLEFT;
                    if (top && right) return HTTOPRIGHT;
                    if (bottom && left) return HTBOTTOMLEFT;
                    if (bottom && right) return HTBOTTOMRIGHT;
                    if (left) return HTLEFT;
                    if (right) return HTRIGHT;
                    if (top) return HTTOP;
                    if (bottom) return HTBOTTOM;
                }
            }
            break;
        }
        default:
            break;
    }

    return CallWindowProcW(pdata->origWndProc, hwnd, msg, wParam, lParam);
}

GLFWmonitor* findMonitorContainingWindow(GLFWwindow* handle) noexcept {
    int winX = 0, winY = 0, winW = 0, winH = 0;
    glfwGetWindowPos(handle, &winX, &winY);
    glfwGetWindowSize(handle, &winW, &winH);
    const int cx = winX + winW / 2;
    const int cy = winY + winH / 2;

    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    for (int i = 0; i < count; ++i) {
        int mx = 0, my = 0;
        glfwGetMonitorPos(monitors[i], &mx, &my);
        const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
        if (mode != nullptr && cx >= mx && cx < mx + mode->width && cy >= my && cy < my + mode->height) {
            return monitors[i];
        }
    }
    return glfwGetPrimaryMonitor();
}

}  // namespace
#endif

Window::~Window() {
    shutdown();
}

void Window::glfwErrorCallback(int errorCode, const char* description) {
    PRISM_LOG_ERROR("window", "GLFW error ({}): {}", errorCode, description != nullptr ? description : "unknown");
}

void Window::framebufferSizeCallback(GLFWwindow* window, int width, int height) {
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self == nullptr) {
        return;
    }
    self->fbWidth_ = std::max(1, width);
    self->fbHeight_ = std::max(1, height);
    if (self->resizeCallback_) {
        self->resizeCallback_(self->fbWidth_, self->fbHeight_);
    }
}

void Window::fileDropCallback(GLFWwindow* window, int pathCount, const char** paths) {
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self == nullptr || !self->dropCallback_ || pathCount <= 0 || paths == nullptr) {
        return;
    }
    std::vector<std::string> dropped;
    dropped.reserve(static_cast<std::size_t>(pathCount));
    for (int i = 0; i < pathCount; ++i) {
        if (paths[i] != nullptr) {
            dropped.emplace_back(paths[i]);
        }
    }
    if (!dropped.empty()) {
        self->dropCallback_(dropped);
    }
}

utils::Result<void> Window::initialize(const core::WindowConfig& config) {
    if (handle_ != nullptr) {
        return utils::Result<void>::ok();
    }

    glfwSetErrorCallback(glfwErrorCallback);
    if (glfwInit() != GLFW_TRUE) {
        return utils::Error{
            .code = utils::ErrorCode::WindowInitFailed,
            .message = "glfwInit() failed",
            .context = "Window::initialize"
        };
    }
    glfwInitialized_ = true;

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
#ifdef _WIN32
    glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
#endif
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
#ifndef _WIN32
    if (config.maximized) {
        glfwWindowHint(GLFW_MAXIMIZED, GLFW_TRUE);
    }
#endif

    handle_ = glfwCreateWindow(config.width, config.height, config.title.c_str(), nullptr, nullptr);
    if (handle_ == nullptr) {
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        handle_ = glfwCreateWindow(config.width, config.height, config.title.c_str(), nullptr, nullptr);
    }
    if (handle_ == nullptr) {
        shutdown();
        return utils::Error{
            .code = utils::ErrorCode::WindowInitFailed,
            .message = "glfwCreateWindow() failed",
            .context = "Window::initialize"
        };
    }

    glfwSetWindowSizeLimits(handle_, 880, 580, GLFW_DONT_CARE, GLFW_DONT_CARE);

    // Apply custom multi-resolution PRISM window icon
    {
        std::vector<std::uint8_t> icon32(kPrismIcon32.begin(), kPrismIcon32.end());
        std::vector<std::uint8_t> icon64(kPrismIcon64.begin(), kPrismIcon64.end());
        GLFWimage images[2]{
            {32, 32, icon32.data()},
            {64, 64, icon64.data()}
        };
        glfwSetWindowIcon(handle_, 2, images);
    }

    glfwMakeContextCurrent(handle_);
    glfwSetWindowUserPointer(handle_, this);
    glfwSetFramebufferSizeCallback(handle_, framebufferSizeCallback);
    glfwSetDropCallback(handle_, fileDropCallback);

#ifdef _WIN32
    if (HWND hwnd = glfwGetWin32Window(handle_)) {
        auto* pdata = new Win32PlatformData{};
        pdata->owner = this;
        pdata->hwnd = hwnd;
        pdata->startMaximized = config.maximized;
        pdata->bgBrush = CreateSolidBrush(RGB(8, 9, 8));  // #080908
        if (pdata->bgBrush != nullptr) {
            SetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(pdata->bgBrush));
        }
        SetPropW(hwnd, kPrismWin32Prop, reinterpret_cast<HANDLE>(pdata));
        pdata->origWndProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prismBorderlessWndProc))
        );
        platformData_ = pdata;
        applyBorderlessChrome(hwnd, false);
    }
#endif

    const int glVersion = gladLoadGL(glfwGetProcAddress);
    if (glVersion == 0) {
        shutdown();
        return utils::Error{
            .code = utils::ErrorCode::GraphicsInitFailed,
            .message = "gladLoadGL() failed to load OpenGL functions",
            .context = "Window::initialize"
        };
    }

    glfwGetWindowPos(handle_, &windowedX_, &windowedY_);
    glfwGetWindowSize(handle_, &windowedW_, &windowedH_);
    glfwGetFramebufferSize(handle_, &fbWidth_, &fbHeight_);
    fbWidth_ = std::max(1, fbWidth_);
    fbHeight_ = std::max(1, fbHeight_);
    setVsync(config.vsync);

    PRISM_LOG_INFO(
        "window",
        "Created window ({}x{}, OpenGL {}.{})",
        fbWidth_,
        fbHeight_,
        GLAD_VERSION_MAJOR(glVersion),
        GLAD_VERSION_MINOR(glVersion)
    );
    return utils::Result<void>::ok();
}

void Window::show() noexcept {
    if (handle_ != nullptr && glfwGetWindowAttrib(handle_, GLFW_VISIBLE) == GLFW_FALSE) {
#ifdef _WIN32
        auto* pdata = static_cast<Win32PlatformData*>(platformData_);
        if (pdata != nullptr && pdata->startMaximized) {
            pdata->startMaximized = false;
            ShowWindow(pdata->hwnd, SW_SHOWMAXIMIZED);
            return;
        }
#endif
        glfwShowWindow(handle_);
    }
}

void Window::shutdown() noexcept {
#ifdef _WIN32
    if (auto* pdata = static_cast<Win32PlatformData*>(platformData_)) {
        if (pdata->hwnd != nullptr) {
            if (pdata->origWndProc != nullptr) {
                SetWindowLongPtrW(pdata->hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(pdata->origWndProc));
            }
            RemovePropW(pdata->hwnd, kPrismWin32Prop);
        }
        if (pdata->bgBrush != nullptr) {
            DeleteObject(pdata->bgBrush);
        }
        delete pdata;
        platformData_ = nullptr;
    }
#endif
    if (handle_ != nullptr) {
        glfwDestroyWindow(handle_);
        handle_ = nullptr;
    }
    if (glfwInitialized_) {
        glfwTerminate();
        glfwInitialized_ = false;
    }
    fullscreen_ = false;
}

bool Window::shouldClose() const noexcept {
    return handle_ == nullptr || glfwWindowShouldClose(handle_) == GLFW_TRUE;
}

void Window::requestClose() noexcept {
    if (handle_ != nullptr) {
        glfwSetWindowShouldClose(handle_, GLFW_TRUE);
    }
}

void Window::pollEvents() const noexcept {
    glfwPollEvents();
}

void Window::swapBuffers() const noexcept {
    if (handle_ != nullptr) {
        glfwSwapBuffers(handle_);
    }
}

void Window::setVsync(bool enabled) noexcept {
    if (handle_ != nullptr) {
        glfwSwapInterval(enabled ? 1 : 0);
    }
}

void Window::setFullscreen(bool enabled) noexcept {
    if (handle_ == nullptr || fullscreen_ == enabled) {
        return;
    }

    if (enabled) {
        windowedWasMaximized_ = isMaximized();
#ifdef _WIN32
        if (HWND hwnd = glfwGetWin32Window(handle_)) {
            if (windowedWasMaximized_) {
                WINDOWPLACEMENT wp{};
                wp.length = sizeof(wp);
                if (GetWindowPlacement(hwnd, &wp)) {
                    windowedX_ = wp.rcNormalPosition.left;
                    windowedY_ = wp.rcNormalPosition.top;
                    windowedW_ = std::max(640, static_cast<int>(wp.rcNormalPosition.right - wp.rcNormalPosition.left));
                    windowedH_ = std::max(480, static_cast<int>(wp.rcNormalPosition.bottom - wp.rcNormalPosition.top));
                }
            } else {
                glfwGetWindowPos(handle_, &windowedX_, &windowedY_);
                glfwGetWindowSize(handle_, &windowedW_, &windowedH_);
            }
        }
        GLFWmonitor* monitor = findMonitorContainingWindow(handle_);
#else
        glfwGetWindowPos(handle_, &windowedX_, &windowedY_);
        glfwGetWindowSize(handle_, &windowedW_, &windowedH_);
        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
#endif
        if (monitor != nullptr) {
            const GLFWvidmode* mode = glfwGetVideoMode(monitor);
            if (mode != nullptr) {
                glfwSetWindowMonitor(handle_, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
                fullscreen_ = true;
#ifdef _WIN32
                applyBorderlessChrome(glfwGetWin32Window(handle_), true);
#endif
                return;
            }
        }
    } else {
        fullscreen_ = false;
        glfwSetWindowMonitor(handle_, nullptr, windowedX_, windowedY_, windowedW_, windowedH_, 0);
#ifdef _WIN32
        if (HWND hwnd = glfwGetWin32Window(handle_)) {
            applyBorderlessChrome(hwnd, false);
            if (windowedWasMaximized_) {
                ShowWindow(hwnd, SW_MAXIMIZE);
            }
        }
#endif
    }
}

void Window::minimize() noexcept {
    if (handle_ == nullptr) {
        return;
    }
#ifdef _WIN32
    if (HWND hwnd = glfwGetWin32Window(handle_)) {
        ShowWindow(hwnd, SW_MINIMIZE);
        return;
    }
#endif
    glfwIconifyWindow(handle_);
}

bool Window::isMaximized() const noexcept {
    if (handle_ == nullptr) {
        return false;
    }
#ifdef _WIN32
    if (HWND hwnd = glfwGetWin32Window(handle_)) {
        return IsZoomed(hwnd) != FALSE;
    }
#endif
    return glfwGetWindowAttrib(handle_, GLFW_MAXIMIZED) == GLFW_TRUE;
}

void Window::toggleMaximize() noexcept {
    if (handle_ == nullptr || fullscreen_) {
        return;
    }
#ifdef _WIN32
    if (HWND hwnd = glfwGetWin32Window(handle_)) {
        ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        return;
    }
#endif
    if (isMaximized()) {
        glfwRestoreWindow(handle_);
    } else {
        glfwMaximizeWindow(handle_);
    }
}

void Window::beginHeaderDrag() noexcept {
    if (handle_ == nullptr || fullscreen_) {
        return;
    }
#ifdef _WIN32
    if (HWND hwnd = glfwGetWin32Window(handle_)) {
        ReleaseCapture();
        SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    }
#endif
}

void Window::captureGeometry(core::WindowConfig& config) const noexcept {
    if (handle_ == nullptr) {
        return;
    }
    config.maximized = isMaximized();
#ifdef _WIN32
    if (HWND hwnd = glfwGetWin32Window(handle_)) {
        WINDOWPLACEMENT wp{};
        wp.length = sizeof(wp);
        if (GetWindowPlacement(hwnd, &wp)) {
            const int w = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
            const int h = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
            if (w >= 640 && h >= 480) {
                config.width = w;
                config.height = h;
            }
            return;
        }
    }
#endif
    if (!config.maximized && !fullscreen_) {
        int w = 0;
        int h = 0;
        glfwGetWindowSize(handle_, &w, &h);
        if (w >= 640 && h >= 480) {
            config.width = w;
            config.height = h;
        }
    }
}

float Window::contentScale() const noexcept {
    if (handle_ == nullptr) {
        return 1.0f;
    }
    float xScale = 1.0f;
    float yScale = 1.0f;
    glfwGetWindowContentScale(handle_, &xScale, &yScale);
    return std::clamp(std::max(xScale, yScale), 1.0f, 2.5f);
}

void Window::setResizeCallback(std::function<void(int, int)> callback) {
    resizeCallback_ = std::move(callback);
}

void Window::setDropCallback(std::function<void(const std::vector<std::string>&)> callback) {
    dropCallback_ = std::move(callback);
}

}  // namespace prism::app
