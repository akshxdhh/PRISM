#pragma once

#include "utils/Error.hpp"

struct GLFWwindow;
struct ImFont;

namespace prism::ui {

struct UiFonts {
    ImFont* regular = nullptr;
    ImFont* bold = nullptr;
    ImFont* section = nullptr;
    ImFont* title = nullptr;
    ImFont* hero = nullptr;
    ImFont* mono = nullptr;
};

class ImGuiLayer {
public:
    ImGuiLayer() = default;
    ~ImGuiLayer();

    ImGuiLayer(const ImGuiLayer&) = delete;
    ImGuiLayer& operator=(const ImGuiLayer&) = delete;

    [[nodiscard]] utils::Result<void> initialize(GLFWwindow* window, float dpiScale = 1.0f);
    void shutdown() noexcept;

    void beginFrame() const;
    void endFrame(GLFWwindow* window) const;
    void clearMousePressState() const noexcept;

    [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }
    [[nodiscard]] const UiFonts& fonts() const noexcept { return fonts_; }

private:
    static void applyPrismTheme(float dpiScale);
    void loadFonts(float dpiScale);

    bool initialized_ = false;
    UiFonts fonts_{};
};

}  // namespace prism::ui
