#pragma once

#include "core/AppState.hpp"
#include "core/Config.hpp"
#include "export/ExportTypes.hpp"
#include "ui/ImGuiLayer.hpp"

#include <cstdint>
#include <functional>
#include <string>

namespace prism::ui {

struct UiCallbacks {
    std::function<void(const std::string&)> onOpenVideo;
    std::function<void()> onCloseVideo;
    std::function<void()> onPlayPauseToggle;
    std::function<void()> onStepForward;
    std::function<void()> onStepBackward;
    std::function<void(double)> onSeekSeconds;
    std::function<void()> onRestartVideo;
    std::function<void()> onSaveConfig;
    std::function<void()> onReloadConfig;
    std::function<void()> onResetConfig;
    std::function<void(bool)> onVsyncChanged;
    std::function<void(bool)> onFullscreenPreviewChanged;
    std::function<void()> onEffectsChanged;
    std::function<void(const export_io::ExportJobConfig&)> onStartExport;
    std::function<void()> onCancelExport;
    std::function<void()> onMinimizeWindow;
    std::function<void()> onToggleMaximizeWindow;
    std::function<void()> onExitRequested;
};

struct UiFrameInput {
    std::uint32_t viewportTextureId = 0;
    core::PlaybackState playbackState = core::PlaybackState::Idle;
    core::VideoMediaInfo mediaInfo{};
    core::RuntimeStats stats{};
    core::AsciiDiagnosticsSnapshot diagnostics{};
    export_io::ExportProgress exportProgress{};
    std::string lastErrorMessage;
    bool isWindowFullscreen = false;
    bool isWindowMaximized = false;
    const UiFonts* fonts = nullptr;
};

struct UiFrameOutput {
    int requestedViewportWidth = 1280;
    int requestedViewportHeight = 720;
    bool diagnosticsActive = false;
    bool beginWindowDragRequested = false;
};

class MainWindow {
public:
    MainWindow() = default;

    UiFrameOutput render(
        core::AppConfig& config,
        const UiFrameInput& input,
        const UiCallbacks& callbacks
    );

private:
    void handleShortcuts(const UiFrameInput& input, const UiCallbacks& callbacks);

    void renderTopBar(
        const core::AppConfig& config,
        const UiFrameInput& input,
        const UiCallbacks& callbacks,
        float width,
        float height,
        UiFrameOutput& out
    );

    void renderCentralArea(
        core::AppConfig& config,
        const UiFrameInput& input,
        const UiCallbacks& callbacks,
        float width,
        float height,
        UiFrameOutput& out
    );

    void renderRightSettingsPanel(
        core::AppConfig& config,
        const UiFrameInput& input,
        const UiCallbacks& callbacks,
        float width,
        float height
    );

    void renderBottomPlaybackBar(
        const UiFrameInput& input,
        const UiCallbacks& callbacks,
        float width,
        float height
    );

    void renderFullscreenOverlay(
        core::AppConfig& config,
        const UiFrameInput& input,
        const UiCallbacks& callbacks
    );

    void renderSettingsModal(
        core::AppConfig& config,
        const UiFrameInput& input,
        const UiCallbacks& callbacks
    );

    void renderExportModal(
        core::AppConfig& config,
        const UiFrameInput& input,
        const UiCallbacks& callbacks
    );

    void renderDiagnosticsWindow(
        core::AppConfig& config,
        const UiFrameInput& input
    );

    bool fullscreenPreview_ = false;
    bool openSettingsModal_ = false;
    bool openExportModal_ = false;
    bool showRightPanel_ = true;
    bool showDiagnosticsWindow_ = false;
    int logLevelFilter_ = 0;
    bool isScrubbing_ = false;
    float scrubTimeSec_ = 0.0f;
    bool headerDragArmed_ = false;

    // Export dialog form state
    bool exportDialogInitialized_ = false;
    std::string exportInitializedForFile_;
    int exportFormatIdx_ = 0;
    int exportResPresetIdx_ = 0;
    int exportWidth_ = 1280;
    int exportHeight_ = 720;
    float exportFps_ = 30.0f;
    int exportBitrateKbps_ = 8000;
    int exportQuality_ = 85;
    float exportStartSec_ = 0.0f;
    float exportEndSec_ = 0.0f;
    bool exportIncludeAudio_ = true;
    char exportDirBuf_[512]{};
    char exportNameBuf_[256]{};
    std::string exportLocalError_;
};

}  // namespace prism::ui
