#pragma once

#include "core/AppState.hpp"
#include "core/Config.hpp"
#include "core/FrameData.hpp"
#include "rendering/AsciiRenderer.hpp"
#include "rendering/Framebuffer.hpp"
#include "rendering/Shader.hpp"
#include "rendering/Texture2D.hpp"
#include "utils/Error.hpp"

#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

namespace prism::rendering {

class Renderer {
public:
    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    [[nodiscard]] utils::Result<void> initialize(
        const std::filesystem::path& shaderDir,
        std::string_view initialCharacterSet = "Standard"
    );
    void shutdown() noexcept;

    void uploadFrame(const core::VideoFrame& frame);
    void uploadFramePair(const core::VideoFrame& rawFrame, const core::VideoFrame& processedFrame);
    void uploadRawOnly(const core::VideoFrame& rawFrame);
    void clearUploadedFrame() noexcept;
    void resetTemporalHistory() noexcept;

    void beginDefaultFramebuffer(int width, int height, const core::RendererConfig& cfg) const noexcept;
    void renderViewport(
        int width,
        int height,
        float elapsedSeconds,
        const core::RendererConfig& cfg,
        const core::AsciiSettingsConfig& asciiCfg,
        const core::EffectsConfig& effectsCfg,
        bool isPlayingVideo = false
    );

    // Offline export rendering using isolated export FBO and temporal history, matching preview settings.
    [[nodiscard]] utils::Result<void> renderExportFrame(
        const core::VideoFrame& sourceFrame,
        int targetWidth,
        int targetHeight,
        float timestampSeconds,
        bool resetTemporal,
        const core::RendererConfig& cfg,
        const core::AsciiSettingsConfig& asciiCfg,
        const core::EffectsConfig& effectsCfg,
        core::VideoFrame& outTopDownRgba
    );
    void releaseExportResources() noexcept;

    void refreshGpuMemoryInfo() noexcept;

    [[nodiscard]] std::uint32_t viewportTextureId() const noexcept {
        return viewportFbo_.colorTextureId();
    }
    [[nodiscard]] core::GpuInfo gpuInfo() const noexcept {
        return gpuInfo_;
    }
    [[nodiscard]] AsciiGridDimensions asciiGridDimensions() const noexcept {
        return asciiRenderer_.lastGridDimensions();
    }
    [[nodiscard]] bool computeDiagnosticsSnapshot(core::AsciiDiagnosticsSnapshot& outSnapshot) const {
        return asciiRenderer_.computeDiagnosticsSnapshot(outSnapshot);
    }
    [[nodiscard]] const AsciiRenderer& asciiRenderer() const noexcept { return asciiRenderer_; }
    [[nodiscard]] int renderWidth() const noexcept { return actualRenderWidth_; }
    [[nodiscard]] int renderHeight() const noexcept { return actualRenderHeight_; }
    [[nodiscard]] float currentRenderScale() const noexcept { return actualRenderScale_; }
    [[nodiscard]] double renderTimeMs() const noexcept { return smoothedRenderTimeMs_; }

private:
    bool initialized_ = false;
    bool hasVideoFrame_ = false;
    bool processedMirrorsRaw_ = true;
    std::uint64_t frameSerial_ = 0;
    std::filesystem::path shaderDir_;
    std::uint32_t quadVao_ = 0;
    std::uint32_t quadVbo_ = 0;
    Shader quadShader_;
    Texture2D rawTexture_;
    Texture2D processedTexture_;
    Framebuffer viewportFbo_;
    AsciiRenderer asciiRenderer_;

    // Isolated offline export resources (lazily allocated, freed on completion/cancellation)
    bool exportInitialized_ = false;
    std::uint64_t exportFrameSerial_ = 0;
    Texture2D exportInputTex_;
    Framebuffer exportFbo_;
    AsciiRenderer exportAsciiRenderer_;
    std::vector<std::uint8_t> exportReadbackScratch_;

    float adaptiveScaleMultiplier_ = 1.0f;
    float actualRenderScale_ = 1.0f;
    int actualRenderWidth_ = 1280;
    int actualRenderHeight_ = 720;
    double smoothedRenderTimeMs_ = 0.0;
    bool hasNvMemoryExt_ = false;
    bool hasAtiMemoryExt_ = false;

    core::GpuInfo gpuInfo_{};
};

}  // namespace prism::rendering
