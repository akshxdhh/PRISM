#include "app/Application.hpp"

#include "utils/Log.hpp"
#include "utils/Paths.hpp"
#include "video/VideoDecoder.hpp"

#include <chrono>

namespace prism::app {

Application::~Application() {
    shutdown();
}

utils::Result<void> Application::initialize(const LaunchOptions& options) {
    if (initialized_) {
        return utils::Result<void>::ok();
    }
    options_ = options;
    activeConfigPath_ = options.configPath.empty()
        ? utils::Paths::defaultConfigPath()
        : options.configPath;

    loadOrCreateConfig(activeConfigPath_);

    utils::Logger::instance().setMinLevel(utils::logLevelFromString(config_.logging.minLevel));
    if (config_.logging.logToFile) {
        const auto logPath = utils::Paths::defaultLogPath();
        if (!utils::Logger::instance().setLogFile(logPath)) {
            PRISM_LOG_WARN("app", "Could not open log file '{}'", logPath.string());
        }
    }

    PRISM_LOG_INFO("app", "Starting PRISM initialization...");

    if (auto winRes = window_.initialize(config_.window); !winRes) {
        return winRes.error();
    }

    window_.setDropCallback([this](const std::vector<std::string>& paths) {
        if (!paths.empty()) {
            PRISM_LOG_INFO("app", "Dropped file: '{}'", paths.front());
            openVideo(paths.front());
        }
    });

    const auto shaderDir = utils::Paths::resolveAssetPath("shaders");
    if (auto renRes = renderer_.initialize(shaderDir, config_.ascii.characterSet); !renRes) {
        shutdown();
        return renRes.error();
    }

    if (auto uiRes = imguiLayer_.initialize(window_.nativeHandle(), window_.contentScale()); !uiRes) {
        shutdown();
        return uiRes.error();
    }

    effectChain_.syncFromConfig(config_.effects);
    videoPlayer_.setLoopPlayback(config_.video.loopPlayback);
    videoPlayer_.setPlaybackSpeed(config_.video.playbackSpeed);

    stats_.gpu = renderer_.gpuInfo();
    stats_.ffmpegVersion = video::VideoDecoder::ffmpegVersionString();
    stats_.queueCapacity = videoPlayer_.queueCapacity();
    stats_.processWorkingSetMB = utils::Paths::processWorkingSetMB();
    PRISM_LOG_INFO("video", "FFmpeg version: {}", stats_.ffmpegVersion);

    initialized_ = true;
    PRISM_LOG_INFO("app", "PRISM initialization complete");

    if (!options_.initialVideoPath.empty()) {
        openVideo(options_.initialVideoPath.string());
    }
    return utils::Result<void>::ok();
}

int Application::run() {
    if (!initialized_) {
        return 1;
    }

    using Clock = std::chrono::steady_clock;
    const auto startTime = Clock::now();
    auto prevTime = startTime;

    double fpsWindowSec = 0.0;
    int fpsFrames = 0;

    const ui::UiCallbacks callbacks{
        .onOpenVideo = [this](const std::string& path) { openVideo(path); },
        .onCloseVideo = [this]() { closeVideo(); },
        .onPlayPauseToggle = [this]() { videoPlayer_.togglePlayPause(); },
        .onStepForward = [this]() { videoPlayer_.stepForward(); },
        .onStepBackward = [this]() {
            renderer_.resetTemporalHistory();
            videoPlayer_.stepBackward();
        },
        .onSeekSeconds = [this](double sec) {
            renderer_.resetTemporalHistory();
            videoPlayer_.seekSeconds(sec);
        },
        .onRestartVideo = [this]() {
            renderer_.resetTemporalHistory();
            videoPlayer_.restart();
        },
        .onSaveConfig = [this]() { saveConfig(); },
        .onReloadConfig = [this]() { reloadConfig(); },
        .onResetConfig = [this]() { resetConfig(); },
        .onVsyncChanged = [this](bool vsync) {
            window_.setVsync(vsync);
            PRISM_LOG_INFO("window", "VSync {}", vsync ? "enabled" : "disabled");
        },
        .onFullscreenPreviewChanged = [this](bool fullscreen) {
            window_.setFullscreen(fullscreen);
        },
        .onEffectsChanged = [this]() {
            effectChain_.syncFromConfig(config_.effects);
        },
        .onStartExport = [this](const export_io::ExportJobConfig& job) {
            if (auto res = exportManager_.startExport(job); !res) {
                lastErrorMessage_ = res.error().format();
                PRISM_LOG_ERROR("export", "{}", lastErrorMessage_);
            } else {
                lastErrorMessage_.clear();
            }
        },
        .onCancelExport = [this]() {
            exportManager_.cancelExport();
        },
        .onMinimizeWindow = [this]() { window_.minimize(); },
        .onToggleMaximizeWindow = [this]() { window_.toggleMaximize(); },
        .onExitRequested = [this]() { window_.requestClose(); }
    };

    while (!window_.shouldClose()) {
        const auto now = Clock::now();
        const double deltaSec = std::chrono::duration<double>(now - prevTime).count();
        const float elapsedSec = std::chrono::duration<float>(now - startTime).count();
        prevTime = now;

        window_.pollEvents();

        videoPlayer_.setLoopPlayback(config_.video.loopPlayback);
        videoPlayer_.setPlaybackSpeed(config_.video.playbackSpeed);

        if (videoPlayer_.pollFrameForDisplay(currentRawFrame_)) {
            applyEffectsAndUpload();
        }

        exportManager_.stepRenderOnGlThread(renderer_);

        const auto playbackState = videoPlayer_.playbackState();
        const auto mediaInfo = videoPlayer_.mediaInfo();
        if (playbackState == core::PlaybackState::Error) {
            const std::string err = videoPlayer_.lastError();
            if (!err.empty()) {
                lastErrorMessage_ = err;
            }
        } else if (playbackState != core::PlaybackState::Idle) {
            lastErrorMessage_.clear();
        }

        stats_.currentPtsSeconds = videoPlayer_.currentPtsSeconds();
        stats_.decodedFrames = mediaInfo.loaded ? (videoPlayer_.currentFrameIndex() + 1) : 0;
        stats_.droppedFrames = videoPlayer_.droppedFrames();
        stats_.decodeTimeMs = videoPlayer_.decodeTimeMs();
        stats_.bufferedFrames = videoPlayer_.bufferedFrameCount();
        stats_.queueCapacity = videoPlayer_.queueCapacity();

        renderer_.renderViewport(
            requestedViewportW_,
            requestedViewportH_,
            elapsedSec,
            config_.renderer,
            config_.ascii,
            config_.effects,
            playbackState == core::PlaybackState::Playing
        );
        const auto asciiGrid = renderer_.asciiGridDimensions();
        stats_.asciiColumns = asciiGrid.columns;
        stats_.asciiRows = asciiGrid.rows;
        stats_.renderWidth = renderer_.renderWidth();
        stats_.renderHeight = renderer_.renderHeight();
        stats_.renderScale = renderer_.currentRenderScale();
        stats_.renderTimeMs = renderer_.renderTimeMs();

        if (diagnosticsRequested_ && mediaInfo.loaded && (diagRefreshTick_++ % 8 == 0)) {
            (void)renderer_.computeDiagnosticsSnapshot(diagSnapshot_);
        }
        renderer_.beginDefaultFramebuffer(
            window_.framebufferWidth(),
            window_.framebufferHeight(),
            config_.renderer
        );

        imguiLayer_.beginFrame();
        const ui::UiFrameInput uiInput{
            .viewportTextureId = renderer_.viewportTextureId(),
            .playbackState = playbackState,
            .mediaInfo = mediaInfo,
            .stats = stats_,
            .diagnostics = diagSnapshot_,
            .exportProgress = exportManager_.progress(),
            .lastErrorMessage = lastErrorMessage_,
            .isWindowFullscreen = window_.isFullscreen(),
            .isWindowMaximized = window_.isMaximized(),
            .fonts = &imguiLayer_.fonts()
        };
        const ui::UiFrameOutput uiOutput = mainWindow_.render(config_, uiInput, callbacks);
        requestedViewportW_ = uiOutput.requestedViewportWidth;
        requestedViewportH_ = uiOutput.requestedViewportHeight;
        diagnosticsRequested_ = uiOutput.diagnosticsActive;
        imguiLayer_.endFrame(window_.nativeHandle());

        window_.swapBuffers();
        window_.show();

        if (uiOutput.beginWindowDragRequested) {
            window_.beginHeaderDrag();
            imguiLayer_.clearMousePressState();
        }

        ++stats_.renderedFrames;
        ++fpsFrames;
        fpsWindowSec += deltaSec;
        if (fpsWindowSec >= 0.5) {
            stats_.fps = static_cast<double>(fpsFrames) / fpsWindowSec;
            stats_.frameTimeMs = (fpsWindowSec * 1000.0) / static_cast<double>(fpsFrames);
            renderer_.refreshGpuMemoryInfo();
            stats_.gpu = renderer_.gpuInfo();
            stats_.processWorkingSetMB = utils::Paths::processWorkingSetMB();
            fpsFrames = 0;
            fpsWindowSec = 0.0;
        }

        if (options_.maxFrames > 0 && stats_.renderedFrames >= options_.maxFrames) {
            PRISM_LOG_INFO("app", "Reached requested maxFrames={}, exiting cleanly", options_.maxFrames);
            window_.requestClose();
        }
    }

    return 0;
}

void Application::shutdown() noexcept {
    if (!initialized_) {
        window_.shutdown();
        return;
    }

    PRISM_LOG_INFO("app", "Shutting down PRISM...");
    window_.captureGeometry(config_.window);
    saveConfig();
    exportManager_.shutdown(&renderer_);
    videoPlayer_.shutdown();
    imguiLayer_.shutdown();
    renderer_.shutdown();
    window_.shutdown();
    utils::Logger::instance().closeLogFile();
    initialized_ = false;
}

void Application::loadOrCreateConfig(const std::filesystem::path& configPath) {
    auto loaded = core::ConfigManager::loadFromFile(configPath);
    if (loaded) {
        config_ = std::move(loaded.value());
        return;
    }

    PRISM_LOG_WARN("config", "Using default config ({})", loaded.error().message);
    const auto templatePath = utils::Paths::resolveAssetPath("config/default_config.json");
    if (std::filesystem::exists(templatePath)) {
        auto tmpl = core::ConfigManager::loadFromFile(templatePath);
        if (tmpl) {
            config_ = std::move(tmpl.value());
        } else {
            config_ = core::ConfigManager::makeDefault();
        }
    } else {
        config_ = core::ConfigManager::makeDefault();
    }

    if (auto saveRes = core::ConfigManager::saveToFile(configPath, config_); !saveRes) {
        PRISM_LOG_WARN("config", "Could not persist default config: {}", saveRes.error().format());
    }
}

void Application::saveConfig() {
    core::ConfigManager::validateAndClamp(config_);
    if (auto res = core::ConfigManager::saveToFile(activeConfigPath_, config_); !res) {
        lastErrorMessage_ = res.error().format();
        PRISM_LOG_ERROR("config", "{}", lastErrorMessage_);
    } else {
        lastErrorMessage_.clear();
    }
}

void Application::reloadConfig() {
    auto res = core::ConfigManager::loadFromFile(activeConfigPath_);
    if (!res) {
        lastErrorMessage_ = res.error().format();
        PRISM_LOG_ERROR("config", "{}", lastErrorMessage_);
        return;
    }
    config_ = std::move(res.value());
    window_.setVsync(config_.window.vsync);
    videoPlayer_.setLoopPlayback(config_.video.loopPlayback);
    videoPlayer_.setPlaybackSpeed(config_.video.playbackSpeed);
    effectChain_.syncFromConfig(config_.effects);
    applyEffectsAndUpload();
    lastErrorMessage_.clear();
}

void Application::resetConfig() {
    config_ = core::ConfigManager::makeDefault();
    window_.setVsync(config_.window.vsync);
    videoPlayer_.setLoopPlayback(config_.video.loopPlayback);
    videoPlayer_.setPlaybackSpeed(config_.video.playbackSpeed);
    effectChain_.syncFromConfig(config_.effects);
    applyEffectsAndUpload();
    lastErrorMessage_.clear();
    PRISM_LOG_INFO("config", "Reset configuration to defaults");
}

void Application::openVideo(const std::string& path) {
    if (path.empty()) {
        lastErrorMessage_ = "Please provide a video file path.";
        return;
    }

    currentRawFrame_ = {};
    processedFrame_ = {};
    renderer_.clearUploadedFrame();
    lastErrorMessage_.clear();
    config_.video.lastOpenedPath = path;
    videoPlayer_.openAsync(path);
}

void Application::closeVideo() {
    videoPlayer_.closeAsync();
    currentRawFrame_ = {};
    processedFrame_ = {};
    diagSnapshot_ = {};
    renderer_.clearUploadedFrame();
    lastErrorMessage_.clear();
    PRISM_LOG_INFO("video", "Closed video stream");
}

void Application::applyEffectsAndUpload() {
    if (currentRawFrame_.empty()) {
        return;
    }
    // Image adjustments and all 8 generative effects execute on the GPU for 60+ fps zero-copy playback.
    renderer_.uploadRawOnly(currentRawFrame_);
}

}  // namespace prism::app
