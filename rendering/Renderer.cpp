#include "rendering/Renderer.hpp"

#include "utils/Log.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string_view>

namespace prism::rendering {

namespace {

constexpr GLenum kGpuMemInfoTotalNvx = 0x9048;
constexpr GLenum kGpuMemInfoCurrentAvailNvx = 0x9049;
constexpr GLenum kTextureFreeMemoryAti = 0x87FC;

std::string safeGlString(GLenum name) {
    const auto* raw = reinterpret_cast<const char*>(glGetString(name));
    return raw != nullptr ? std::string(raw) : std::string("unknown");
}

bool hasGlExtension(std::string_view target) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
        const auto* ext = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
        if (ext != nullptr && target == std::string_view(ext)) {
            return true;
        }
    }
    return false;
}

}  // namespace

Renderer::~Renderer() {
    shutdown();
}

utils::Result<void> Renderer::initialize(
    const std::filesystem::path& shaderDir,
    std::string_view initialCharacterSet
) {
    if (initialized_) {
        return utils::Result<void>::ok();
    }

    shaderDir_ = shaderDir;
    gpuInfo_.vendor = safeGlString(GL_VENDOR);
    gpuInfo_.renderer = safeGlString(GL_RENDERER);
    gpuInfo_.glVersion = safeGlString(GL_VERSION);
    gpuInfo_.glslVersion = safeGlString(GL_SHADING_LANGUAGE_VERSION);
    glGetIntegerv(GL_MAJOR_VERSION, &gpuInfo_.glMajor);
    glGetIntegerv(GL_MINOR_VERSION, &gpuInfo_.glMinor);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &gpuInfo_.maxTextureSize);
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &gpuInfo_.maxRenderbufferSize);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &gpuInfo_.maxTextureUnits);

    hasNvMemoryExt_ = hasGlExtension("GL_NVX_gpu_memory_info");
    hasAtiMemoryExt_ = hasGlExtension("GL_ATI_meminfo");
    gpuInfo_.supportsVramQuery = hasNvMemoryExt_ || hasAtiMemoryExt_;
    refreshGpuMemoryInfo();

    PRISM_LOG_INFO(
        "render",
        "GPU: {} | OpenGL {}.{} | MaxTex={} | Units={}{}",
        gpuInfo_.renderer,
        gpuInfo_.glMajor,
        gpuInfo_.glMinor,
        gpuInfo_.maxTextureSize,
        gpuInfo_.maxTextureUnits,
        gpuInfo_.vramTotalMB > 0
            ? (" | VRAM=" + std::to_string(gpuInfo_.vramTotalMB) + " MB")
            : ""
    );

    const auto vertPath = shaderDir / "fullscreen_quad.vert";
    const auto fragPath = shaderDir / "fullscreen_quad.frag";
    if (auto res = quadShader_.loadFromFiles(vertPath, fragPath); !res) {
        return res.error();
    }

    constexpr std::array<float, 24> quadVertices = {
        -1.0f,  1.0f,   0.0f, 1.0f,
        -1.0f, -1.0f,   0.0f, 0.0f,
         1.0f, -1.0f,   1.0f, 0.0f,

        -1.0f,  1.0f,   0.0f, 1.0f,
         1.0f, -1.0f,   1.0f, 0.0f,
         1.0f,  1.0f,   1.0f, 1.0f
    };

    glGenVertexArrays(1, &quadVao_);
    glGenBuffers(1, &quadVbo_);

    glBindVertexArray(quadVao_);
    glBindBuffer(GL_ARRAY_BUFFER, quadVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quadVertices), quadVertices.data(), GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);

    if (auto fboRes = viewportFbo_.resize(1280, 720); !fboRes) {
        shutdown();
        return fboRes.error();
    }

    if (auto asciiRes = asciiRenderer_.initialize(shaderDir, initialCharacterSet); !asciiRes) {
        shutdown();
        return asciiRes.error();
    }

    initialized_ = true;
    return utils::Result<void>::ok();
}

void Renderer::shutdown() noexcept {
    releaseExportResources();
    asciiRenderer_.shutdown();
    if (quadVbo_ != 0) {
        glDeleteBuffers(1, &quadVbo_);
        quadVbo_ = 0;
    }
    if (quadVao_ != 0) {
        glDeleteVertexArrays(1, &quadVao_);
        quadVao_ = 0;
    }
    quadShader_.destroy();
    rawTexture_.destroy();
    processedTexture_.destroy();
    viewportFbo_.destroy();
    hasVideoFrame_ = false;
    frameSerial_ = 0;
    initialized_ = false;
}

void Renderer::uploadFrame(const core::VideoFrame& frame) {
    uploadRawOnly(frame);
}

void Renderer::uploadRawOnly(const core::VideoFrame& rawFrame) {
    if (!initialized_ || rawFrame.empty() || rawFrame.format != core::PixelFormat::RGBA8) {
        return;
    }
    rawTexture_.uploadRGBA8(rawFrame.width, rawFrame.height, rawFrame.pixels.data());
    processedMirrorsRaw_ = true;
    hasVideoFrame_ = rawTexture_.isValid();
    ++frameSerial_;
}

void Renderer::uploadFramePair(const core::VideoFrame& rawFrame, const core::VideoFrame& processedFrame) {
    if (!initialized_ || rawFrame.empty() || rawFrame.format != core::PixelFormat::RGBA8) {
        return;
    }
    rawTexture_.uploadRGBA8(rawFrame.width, rawFrame.height, rawFrame.pixels.data());
    if (!processedFrame.empty() && processedFrame.format == core::PixelFormat::RGBA8) {
        processedTexture_.uploadRGBA8(processedFrame.width, processedFrame.height, processedFrame.pixels.data());
        processedMirrorsRaw_ = false;
    } else {
        processedMirrorsRaw_ = true;
    }
    hasVideoFrame_ = rawTexture_.isValid();
    ++frameSerial_;
}

void Renderer::clearUploadedFrame() noexcept {
    hasVideoFrame_ = false;
    processedMirrorsRaw_ = true;
    asciiRenderer_.resetTemporalHistory();
}

void Renderer::resetTemporalHistory() noexcept {
    asciiRenderer_.resetTemporalHistory();
}

void Renderer::beginDefaultFramebuffer(int width, int height, const core::RendererConfig& cfg) const noexcept {
    const int safeW = std::max(1, width);
    const int safeH = std::max(1, height);
    Framebuffer::unbind();
    glViewport(0, 0, safeW, safeH);
    glClearColor(cfg.clearColor[0], cfg.clearColor[1], cfg.clearColor[2], cfg.clearColor[3]);
    glClear(GL_COLOR_BUFFER_BIT);
}

void Renderer::refreshGpuMemoryInfo() noexcept {
    if (hasNvMemoryExt_) {
        GLint totalKb = 0;
        GLint availKb = 0;
        glGetIntegerv(kGpuMemInfoTotalNvx, &totalKb);
        glGetIntegerv(kGpuMemInfoCurrentAvailNvx, &availKb);
        if (totalKb > 0) {
            gpuInfo_.vramTotalMB = totalKb / 1024;
        }
        if (availKb >= 0) {
            gpuInfo_.vramAvailableMB = availKb / 1024;
        }
    } else if (hasAtiMemoryExt_) {
        GLint info[4]{};
        glGetIntegerv(kTextureFreeMemoryAti, info);
        if (info[0] > 0) {
            gpuInfo_.vramAvailableMB = info[0] / 1024;
        }
    }
}

void Renderer::renderViewport(
    int width,
    int height,
    float elapsedSeconds,
    const core::RendererConfig& cfg,
    const core::AsciiSettingsConfig& asciiCfg,
    const core::EffectsConfig& effectsCfg,
    bool isPlayingVideo
) {
    if (!initialized_) {
        return;
    }

    const auto renderStart = std::chrono::steady_clock::now();

    const bool showDiagVisual = (cfg.diagnosticViewMode >= 3 && cfg.diagnosticViewMode <= 6);
    const bool showAscii = (cfg.diagnosticViewMode == 2) ||
                           showDiagVisual ||
                           (cfg.diagnosticViewMode == 0 && cfg.showAsciiPreview);

    const auto tier = parsePreviewQualityTier(cfg.previewQuality);
    const float baseScale = previewQualityBaseScale(tier);
    if (!cfg.adaptivePreviewResolution || !hasVideoFrame_ || !showAscii) {
        adaptiveScaleMultiplier_ = 1.0f;
    } else if (isPlayingVideo && smoothedRenderTimeMs_ > 0.1) {
        // Adapt smoothly to sustain smooth preview frame pacing on heavy high-res scenes
        if (smoothedRenderTimeMs_ > 14.5) {
            adaptiveScaleMultiplier_ = std::max(0.55f, adaptiveScaleMultiplier_ - 0.025f);
        } else if (smoothedRenderTimeMs_ < 7.5) {
            adaptiveScaleMultiplier_ = std::min(1.0f, adaptiveScaleMultiplier_ + 0.015f);
        }
    }

    float effectiveScale = baseScale * (cfg.adaptivePreviewResolution ? adaptiveScaleMultiplier_ : 1.0f);
    if (!showAscii || !hasVideoFrame_) {
        effectiveScale = 1.0f;
    }

    const int maxSafeDim = std::min(gpuInfo_.maxTextureSize > 0 ? gpuInfo_.maxTextureSize : 4096, 3840);
    const int reqW = std::clamp(width, 64, maxSafeDim);
    const int reqH = std::clamp(height, 64, maxSafeDim);
    int safeW = std::clamp(static_cast<int>(std::lround(static_cast<double>(reqW) * effectiveScale)), 64, maxSafeDim);
    int safeH = std::clamp(static_cast<int>(std::lround(static_cast<double>(reqH) * effectiveScale)), 64, maxSafeDim);

    if (auto res = viewportFbo_.resize(safeW, safeH); !res) {
        // Graceful fallback on GPU FBO / memory pressure
        safeW = std::max(64, safeW / 2);
        safeH = std::max(64, safeH / 2);
        adaptiveScaleMultiplier_ = 0.55f;
        if (auto fallbackRes = viewportFbo_.resize(safeW, safeH); !fallbackRes) {
            PRISM_LOG_ERROR("render", "Viewport resize failed: {}", fallbackRes.error().format());
            return;
        }
        PRISM_LOG_WARN("render", "Fallback preview resolution {}x{} due to GPU memory constraint", safeW, safeH);
    }

    actualRenderWidth_ = safeW;
    actualRenderHeight_ = safeH;
    actualRenderScale_ = reqW > 0 ? (static_cast<float>(safeW) / static_cast<float>(reqW)) : 1.0f;

    if (hasVideoFrame_ && showAscii) {
        const Texture2D& inputTex =
            (!processedMirrorsRaw_ && processedTexture_.isValid()) ? processedTexture_ : rawTexture_;
        asciiRenderer_.renderToFramebuffer(
            viewportFbo_,
            safeW,
            safeH,
            elapsedSeconds,
            inputTex,
            frameSerial_,
            quadVao_,
            cfg,
            asciiCfg,
            effectsCfg,
            static_cast<int>(tier)
        );
    } else {
        viewportFbo_.bind();
        glClearColor(cfg.clearColor[0], cfg.clearColor[1], cfg.clearColor[2], cfg.clearColor[3]);
        glClear(GL_COLOR_BUFFER_BIT);

        quadShader_.bind();
        quadShader_.setInt("uFrameTexture", 0);
        quadShader_.setInt("uHasVideoFrame", hasVideoFrame_ ? 1 : 0);
        quadShader_.setInt("uShowGrid", cfg.showCalibrationGrid ? 1 : 0);
        quadShader_.setInt("uFitToWindow", cfg.fitToWindow ? 1 : 0);
        quadShader_.setVec2("uResolution", static_cast<float>(safeW), static_cast<float>(safeH));
        quadShader_.setVec2(
            "uVideoSize",
            static_cast<float>(rawTexture_.width()),
            static_cast<float>(rawTexture_.height())
        );
        quadShader_.setVec4("uClearColor", cfg.clearColor);
        quadShader_.setFloat("uTime", elapsedSeconds);

        if (hasVideoFrame_) {
            rawTexture_.bind(0);
        }

        glBindVertexArray(quadVao_);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindVertexArray(0);
        Shader::unbind();
        Framebuffer::unbind();
    }

    const double renderMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - renderStart
    ).count();
    smoothedRenderTimeMs_ = (smoothedRenderTimeMs_ <= 0.001)
        ? renderMs
        : (smoothedRenderTimeMs_ * 0.85 + renderMs * 0.15);
}

utils::Result<void> Renderer::renderExportFrame(
    const core::VideoFrame& sourceFrame,
    int targetWidth,
    int targetHeight,
    float timestampSeconds,
    bool resetTemporal,
    const core::RendererConfig& cfg,
    const core::AsciiSettingsConfig& asciiCfg,
    const core::EffectsConfig& effectsCfg,
    core::VideoFrame& outTopDownRgba
) {
    if (!initialized_) {
        return utils::Error{
            .code = utils::ErrorCode::GraphicsInitFailed,
            .message = "Renderer is not initialized",
            .context = "Renderer::renderExportFrame"
        };
    }
    if (sourceFrame.empty() || targetWidth <= 0 || targetHeight <= 0) {
        return utils::Error{
            .code = utils::ErrorCode::InvalidArgument,
            .message = "Invalid source frame or export dimensions",
            .context = "Renderer::renderExportFrame"
        };
    }

    if (!exportInitialized_) {
        if (auto res = exportAsciiRenderer_.initialize(shaderDir_, asciiCfg.characterSet); !res) {
            return res.error();
        }
        exportInitialized_ = true;
        exportFrameSerial_ = 0;
    }

    if (auto fboRes = exportFbo_.resize(targetWidth, targetHeight); !fboRes) {
        return fboRes.error();
    }

    if (resetTemporal) {
        exportAsciiRenderer_.resetTemporalHistory();
        exportFrameSerial_ = 0;
    }

    exportInputTex_.uploadRGBA8(sourceFrame.width, sourceFrame.height, sourceFrame.pixels.data());
    ++exportFrameSerial_;

    if (cfg.showAsciiPreview) {
        core::RendererConfig exportCfg = cfg;
        exportCfg.useLegacyRenderer = false;
        exportCfg.diagnosticViewMode = 0;
        exportAsciiRenderer_.renderToFramebuffer(
            exportFbo_,
            targetWidth,
            targetHeight,
            timestampSeconds,
            exportInputTex_,
            exportFrameSerial_,
            quadVao_,
            exportCfg,
            asciiCfg,
            effectsCfg,
            static_cast<int>(PreviewQualityTier::Ultra)
        );
    } else {
        exportFbo_.bind();
        glClearColor(cfg.clearColor[0], cfg.clearColor[1], cfg.clearColor[2], cfg.clearColor[3]);
        glClear(GL_COLOR_BUFFER_BIT);
        quadShader_.bind();
        quadShader_.setInt("uFrameTexture", 0);
        quadShader_.setInt("uHasVideoFrame", 1);
        quadShader_.setInt("uShowGrid", 0);
        quadShader_.setInt("uFitToWindow", cfg.fitToWindow ? 1 : 0);
        quadShader_.setVec2("uResolution", static_cast<float>(targetWidth), static_cast<float>(targetHeight));
        quadShader_.setVec2(
            "uVideoSize",
            static_cast<float>(exportInputTex_.width()),
            static_cast<float>(exportInputTex_.height())
        );
        quadShader_.setVec4("uClearColor", cfg.clearColor);
        quadShader_.setFloat("uTime", timestampSeconds);
        exportInputTex_.bind(0);
        glBindVertexArray(quadVao_);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindVertexArray(0);
        Shader::unbind();
    }

    const std::size_t rowBytes = static_cast<std::size_t>(targetWidth) * 4u;
    const std::size_t totalBytes = rowBytes * static_cast<std::size_t>(targetHeight);
    if (exportReadbackScratch_.size() != totalBytes) {
        exportReadbackScratch_.resize(totalBytes);
    }

    exportFbo_.bind();
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, targetWidth, targetHeight, GL_RGBA, GL_UNSIGNED_BYTE, exportReadbackScratch_.data());
    Framebuffer::unbind();

    outTopDownRgba.width = targetWidth;
    outTopDownRgba.height = targetHeight;
    outTopDownRgba.ptsSeconds = sourceFrame.ptsSeconds;
    outTopDownRgba.durationSeconds = sourceFrame.durationSeconds;
    outTopDownRgba.frameIndex = sourceFrame.frameIndex;
    outTopDownRgba.format = core::PixelFormat::RGBA8;
    if (outTopDownRgba.pixels.size() != totalBytes) {
        outTopDownRgba.pixels.resize(totalBytes);
    }

    // Flip OpenGL bottom-up readback to standard top-down RGBA8
    for (int y = 0; y < targetHeight; ++y) {
        const std::uint8_t* srcRow = exportReadbackScratch_.data() +
            static_cast<std::size_t>(targetHeight - 1 - y) * rowBytes;
        std::uint8_t* dstRow = outTopDownRgba.pixels.data() + static_cast<std::size_t>(y) * rowBytes;
        std::memcpy(dstRow, srcRow, rowBytes);
    }

    return utils::Result<void>::ok();
}

void Renderer::releaseExportResources() noexcept {
    exportAsciiRenderer_.shutdown();
    exportInputTex_.destroy();
    exportFbo_.destroy();
    exportReadbackScratch_.clear();
    exportReadbackScratch_.shrink_to_fit();
    exportInitialized_ = false;
    exportFrameSerial_ = 0;
}

}  // namespace prism::rendering
