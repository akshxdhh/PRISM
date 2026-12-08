#pragma once

#include "app/Window.hpp"
#include "core/AppState.hpp"
#include "core/Config.hpp"
#include "core/FrameData.hpp"
#include "effects/EffectChain.hpp"
#include "rendering/Renderer.hpp"
#include "ui/ImGuiLayer.hpp"
#include "ui/MainWindow.hpp"
#include "utils/Error.hpp"
#include "export/ExportManager.hpp"
#include "video/AsyncVideoPlayer.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace prism::app {

struct LaunchOptions {
    std::filesystem::path configPath;
    std::filesystem::path initialVideoPath;
    std::uint64_t maxFrames = 0;  // 0 = run interactively until closed
};

class Application {
public:
    Application() = default;
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    [[nodiscard]] utils::Result<void> initialize(const LaunchOptions& options);
    int run();
    void shutdown() noexcept;

private:
    void loadOrCreateConfig(const std::filesystem::path& configPath);
    void saveConfig();
    void reloadConfig();
    void resetConfig();

    void openVideo(const std::string& path);
    void closeVideo();
    void applyEffectsAndUpload();

    LaunchOptions options_{};
    std::filesystem::path activeConfigPath_;
    core::AppConfig config_{};
    core::RuntimeStats stats_{};
    core::AsciiDiagnosticsSnapshot diagSnapshot_{};
    std::uint64_t diagRefreshTick_ = 0;
    std::string lastErrorMessage_;

    Window window_;
    rendering::Renderer renderer_;
    ui::ImGuiLayer imguiLayer_;
    ui::MainWindow mainWindow_;
    video::AsyncVideoPlayer videoPlayer_;
    effects::EffectChain effectChain_;
    export_io::ExportManager exportManager_;

    core::VideoFrame currentRawFrame_{};
    core::VideoFrame processedFrame_{};
    int requestedViewportW_ = 1280;
    int requestedViewportH_ = 720;
    bool diagnosticsRequested_ = false;
    bool initialized_ = false;
};

}  // namespace prism::app
