#pragma once

#include "core/Config.hpp"
#include "utils/Error.hpp"

#include <functional>
#include <string>
#include <vector>

struct GLFWwindow;

namespace prism::app {

class Window {
public:
    Window() = default;
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    [[nodiscard]] utils::Result<void> initialize(const core::WindowConfig& config);
    void show() noexcept;
    void shutdown() noexcept;

    [[nodiscard]] bool shouldClose() const noexcept;
    void requestClose() noexcept;
    void pollEvents() const noexcept;
    void swapBuffers() const noexcept;
    void setVsync(bool enabled) noexcept;
    void setFullscreen(bool enabled) noexcept;
    void minimize() noexcept;
    void toggleMaximize() noexcept;
    void beginHeaderDrag() noexcept;
    void captureGeometry(core::WindowConfig& config) const noexcept;

    [[nodiscard]] bool isFullscreen() const noexcept { return fullscreen_; }
    [[nodiscard]] bool isMaximized() const noexcept;
    [[nodiscard]] float contentScale() const noexcept;
    [[nodiscard]] int framebufferWidth() const noexcept { return fbWidth_; }
    [[nodiscard]] int framebufferHeight() const noexcept { return fbHeight_; }
    [[nodiscard]] GLFWwindow* nativeHandle() const noexcept { return handle_; }

    void setResizeCallback(std::function<void(int, int)> callback);
    void setDropCallback(std::function<void(const std::vector<std::string>&)> callback);

private:
    static void glfwErrorCallback(int errorCode, const char* description);
    static void framebufferSizeCallback(GLFWwindow* window, int width, int height);
    static void fileDropCallback(GLFWwindow* window, int pathCount, const char** paths);

    bool glfwInitialized_ = false;
    bool fullscreen_ = false;
    bool windowedWasMaximized_ = false;
    GLFWwindow* handle_ = nullptr;
    int fbWidth_ = 1440;
    int fbHeight_ = 900;
    int windowedX_ = 100;
    int windowedY_ = 100;
    int windowedW_ = 1440;
    int windowedH_ = 900;
    void* platformData_ = nullptr;
    std::function<void(int, int)> resizeCallback_;
    std::function<void(const std::vector<std::string>&)> dropCallback_;
};

}  // namespace prism::app
