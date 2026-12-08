#include "rendering/AsciiRenderer.hpp"

#include "utils/Log.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace prism::rendering {

namespace {

std::string formatCodepointLabel(std::uint32_t cp) {
    if (cp == 0x0020) {
        return "' ' (SP)";
    }
    if (cp >= 0x0021 && cp <= 0x007E) {
        return std::string(1, static_cast<char>(cp));
    }
    std::string utf8;
    if (cp < 0x80) {
        utf8.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        utf8.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        utf8.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        utf8.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        utf8.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        utf8.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        utf8.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        utf8.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        utf8.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        utf8.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    char hexBuf[16]{};
    std::snprintf(hexBuf, sizeof(hexBuf), "U+%04X", static_cast<unsigned>(cp));
    return utf8 + " (" + hexBuf + ")";
}

}  // namespace

AsciiRenderer::~AsciiRenderer() {
    shutdown();
}

AsciiGridDimensions AsciiRenderer::computeGridDimensions(
    int videoWidth,
    int videoHeight,
    const core::AsciiSettingsConfig& asciiCfg,
    float cellAspectRatio
) noexcept {
    const int safeW = std::max(1, videoWidth);
    const int safeH = std::max(1, videoHeight);
    const float videoAspect = static_cast<float>(safeW) / static_cast<float>(safeH);
    const float glyphAspect = std::clamp(cellAspectRatio, 0.35f, 1.25f);

    const float densityNorm = static_cast<float>(std::clamp(asciiCfg.density, 10, 100) - 10) / 90.0f;
    const float baseCols = 38.0f + densityNorm * 232.0f;  // 38..270 cols across [10%, 100%]
    const float scale = std::clamp(asciiCfg.characterScale, 0.5f, 2.5f);
    const float spacing = std::clamp(asciiCfg.characterSpacing, 0.8f, 1.6f);

    // Sub-1.0 spacing tightens cell stride proportionally in BOTH X and Y (zero aspect stretch or glyph overlap);
    // >=1.0 spacing preserves grid stride while adding inter-glyph breathing room via fillRatio <= 1.0.
    const float strideFactor = (spacing < 1.0f) ? spacing : 1.0f;
    const int cols = std::clamp(static_cast<int>(std::lround(baseCols / (scale * strideFactor))), 24, 340);
    const int rows = std::clamp(
        static_cast<int>(std::lround((static_cast<float>(cols) * glyphAspect) / videoAspect)),
        12,
        240
    );
    return {cols, rows};
}

int AsciiRenderer::colourModeToInt(std::string_view mode) noexcept {
    if (mode == "256-Color") return 1;
    if (mode == "Monochrome") return 2;
    if (mode == "Grayscale") return 3;
    return 0;  // Full RGB
}

bool AsciiRenderer::hasAnyPostEffect(const core::EffectsConfig& fx) noexcept {
    if (!fx.enabled || fx.effectIntensity <= 1e-4f) {
        return false;
    }
    const auto active = [](const core::EffectChannelConfig& ch) {
        return ch.enabled && ch.intensity > 1e-4f;
    };
    return active(fx.bloom) ||
           active(fx.glow) ||
           active(fx.scanlines) ||
           active(fx.chromaticAberration) ||
           active(fx.filmGrain) ||
           active(fx.glitch) ||
           active(fx.waveDistortion) ||
           active(fx.colourGradients);
}

utils::Result<void> AsciiRenderer::initialize(
    const std::filesystem::path& shaderDir,
    std::string_view initialCharacterSet
) {
    if (initialized_) {
        return utils::Result<void>::ok();
    }

    if (auto atlasCpu = glyphAtlas_.buildCpuAtlas(32, 48); !atlasCpu) {
        return atlasCpu.error();
    }
    if (auto atlasGpu = glyphAtlas_.uploadToGpu(initialCharacterSet); !atlasGpu) {
        return atlasGpu.error();
    }

    const auto fsVert = shaderDir / "fullscreen_quad.vert";
    if (auto res = analysisShader_.loadFromFiles(fsVert, shaderDir / "ascii_analysis.frag"); !res) {
        shutdown();
        return res.error();
    }
    if (auto res = legacyAnalysisShader_.loadFromFiles(fsVert, shaderDir / "ascii_analysis_legacy.frag"); !res) {
        shutdown();
        return res.error();
    }
    if (auto res = diagShader_.loadFromFiles(fsVert, shaderDir / "ascii_diag.frag"); !res) {
        shutdown();
        return res.error();
    }
    if (auto res = instancedShader_.loadFromFiles(shaderDir / "ascii_instanced.vert", shaderDir / "ascii_instanced.frag"); !res) {
        shutdown();
        return res.error();
    }
    if (auto res = bloomBlurShader_.loadFromFiles(fsVert, shaderDir / "bloom_blur.frag"); !res) {
        shutdown();
        return res.error();
    }
    if (auto res = effectsShader_.loadFromFiles(fsVert, shaderDir / "ascii_effects.frag"); !res) {
        shutdown();
        return res.error();
    }

    constexpr std::array<float, 24> unitQuad = {
        0.0f, 1.0f,     0.0f, 1.0f,
        0.0f, 0.0f,     0.0f, 0.0f,
        1.0f, 0.0f,     1.0f, 0.0f,

        0.0f, 1.0f,     0.0f, 1.0f,
        1.0f, 0.0f,     1.0f, 0.0f,
        1.0f, 1.0f,     1.0f, 1.0f
    };

    glGenVertexArrays(1, &unitQuadVao_);
    glGenBuffers(1, &unitQuadVbo_);
    glBindVertexArray(unitQuadVao_);
    glBindBuffer(GL_ARRAY_BUFFER, unitQuadVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(unitQuad), unitQuad.data(), GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);

    initialized_ = true;
    PRISM_LOG_INFO("render", "GPU ASCII renderer initialized (Sobel + temporal stabilization + 8 GPU effects)");
    return utils::Result<void>::ok();
}

void AsciiRenderer::shutdown() noexcept {
    destroyCellGridFbos();
    asciiSceneFbo_.destroy();
    bloomPingFbo_.destroy();
    bloomPongFbo_.destroy();

    if (unitQuadVbo_ != 0) {
        glDeleteBuffers(1, &unitQuadVbo_);
        unitQuadVbo_ = 0;
    }
    if (unitQuadVao_ != 0) {
        glDeleteVertexArrays(1, &unitQuadVao_);
        unitQuadVao_ = 0;
    }
    analysisShader_.destroy();
    legacyAnalysisShader_.destroy();
    diagShader_.destroy();
    instancedShader_.destroy();
    bloomBlurShader_.destroy();
    effectsShader_.destroy();
    glyphAtlas_.destroyGpu();
    initialized_ = false;
}

void AsciiRenderer::resetTemporalHistory() noexcept {
    hasPrevCellGrid_ = false;
    lastAnalyzedSerial_ = 0;
}

bool AsciiRenderer::ensureCellGridFbos(int cols, int rows) {
    if (cols <= 0 || rows <= 0) {
        return false;
    }
    if (cellGridFbos_[0] != 0 && cols == gridCols_ && rows == gridRows_) {
        return true;
    }

    if (cellGridFbos_[0] == 0) {
        glGenFramebuffers(2, cellGridFbos_.data());
    }
    if (cellGridTexs_[0] == 0) {
        glGenTextures(2, cellGridTexs_.data());
    }
    if (cellDiagTexs_[0] == 0) {
        glGenTextures(2, cellDiagTexs_.data());
    }

    constexpr GLenum kDrawBufs[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    for (std::size_t i = 0; i < 2; ++i) {
        glBindTexture(GL_TEXTURE_2D, cellGridTexs_[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, cols, rows, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glBindTexture(GL_TEXTURE_2D, cellDiagTexs_[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, cols, rows, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);

        glBindFramebuffer(GL_FRAMEBUFFER, cellGridFbos_[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, cellGridTexs_[i], 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, cellDiagTexs_[i], 0);
        glDrawBuffers(2, kDrawBufs);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            return false;
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    gridCols_ = cols;
    gridRows_ = rows;
    hasPrevCellGrid_ = false;
    hasRenderedGrid_ = false;
    cellGridIndex_ = 0;
    return true;
}

void AsciiRenderer::destroyCellGridFbos() noexcept {
    if (cellGridFbos_[0] != 0 || cellGridFbos_[1] != 0) {
        glDeleteFramebuffers(2, cellGridFbos_.data());
        cellGridFbos_ = {0, 0};
    }
    if (cellGridTexs_[0] != 0 || cellGridTexs_[1] != 0) {
        glDeleteTextures(2, cellGridTexs_.data());
        cellGridTexs_ = {0, 0};
    }
    if (cellDiagTexs_[0] != 0 || cellDiagTexs_[1] != 0) {
        glDeleteTextures(2, cellDiagTexs_.data());
        cellDiagTexs_ = {0, 0};
    }
    gridCols_ = 0;
    gridRows_ = 0;
    hasPrevCellGrid_ = false;
    hasRenderedGrid_ = false;
    cellGridIndex_ = 0;
}

void AsciiRenderer::renderToFramebuffer(
    Framebuffer& targetFbo,
    int targetWidth,
    int targetHeight,
    float elapsedSeconds,
    const Texture2D& sourceVideoTex,
    std::uint64_t frameSerial,
    std::uint32_t fullscreenVao,
    const core::RendererConfig& rendererCfg,
    const core::AsciiSettingsConfig& asciiCfg,
    const core::EffectsConfig& effectsCfg,
    int qualityTier
) {
    if (!initialized_ || !sourceVideoTex.isValid()) {
        return;
    }

    const std::string prevSet = glyphAtlas_.activeCharacterSetName();
    glyphAtlas_.selectCharacterSet(asciiCfg.characterSet);
    if (prevSet != glyphAtlas_.activeCharacterSetName() ||
        lastUsedLegacy_ != rendererCfg.useLegacyRenderer) {
        hasPrevCellGrid_ = false;
        lastUsedLegacy_ = rendererCfg.useLegacyRenderer;
    }

    const auto grid = computeGridDimensions(
        sourceVideoTex.width(),
        sourceVideoTex.height(),
        asciiCfg,
        glyphAtlas_.cellAspectRatio()
    );
    if (!ensureCellGridFbos(grid.columns, grid.rows)) {
        return;
    }

    // Apply temporal stabilization only when advancing through sequential frames;
    // when paused on the same frame and tweaking sliders, respond immediately without hysteresis lag.
    const bool useTemporalPrev = hasPrevCellGrid_ && (frameSerial != lastAnalyzedSerial_);
    const std::size_t currIdx = static_cast<std::size_t>(cellGridIndex_);
    const std::size_t prevIdx = 1u - currIdx;

    // Pass 1: GPU Sobel + Contrast + Color Grading + Adaptive Glyph Mapping -> curr CellGridFBO
    glBindFramebuffer(GL_FRAMEBUFFER, cellGridFbos_[currIdx]);
    glViewport(0, 0, grid.columns, grid.rows);

    Shader& activeAnalysis = rendererCfg.useLegacyRenderer ? legacyAnalysisShader_ : analysisShader_;
    activeAnalysis.bind();
    activeAnalysis.setInt("uVideoTex", 0);
    activeAnalysis.setInt("uGlyphLutTex", 1);
    activeAnalysis.setInt("uPrevCellGridTex", 2);
    activeAnalysis.setVec2("uGridSize", static_cast<float>(grid.columns), static_cast<float>(grid.rows));
    activeAnalysis.setVec2(
        "uVideoSize",
        static_cast<float>(sourceVideoTex.width()),
        static_cast<float>(sourceVideoTex.height())
    );
    activeAnalysis.setInt("uGlyphCount", glyphAtlas_.activeGlyphCount());
    activeAnalysis.setInt("uHasPrevGrid", useTemporalPrev ? 1 : 0);
    activeAnalysis.setInt("uQualityTier", std::clamp(qualityTier, 0, 3));

    activeAnalysis.setFloat("uBrightness", effectsCfg.brightness);
    activeAnalysis.setFloat("uContrast", effectsCfg.contrast);
    activeAnalysis.setFloat("uGamma", effectsCfg.gamma);
    activeAnalysis.setFloat("uSaturation", effectsCfg.saturation);
    activeAnalysis.setFloat("uDetail", effectsCfg.detailEnhancement);
    activeAnalysis.setFloat("uEdgeSensitivity", asciiCfg.edgeSensitivity);
    activeAnalysis.setFloat("uTemporalStability", asciiCfg.temporalStability);

    const std::uint32_t activeLutTex = rendererCfg.useLegacyRenderer
        ? glyphAtlas_.legacyLutTextureId()
        : glyphAtlas_.lutTextureId();

    sourceVideoTex.bind(0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, activeLutTex);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, cellGridTexs_[prevIdx]);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, cellDiagTexs_[prevIdx]);
    activeAnalysis.setInt("uPrevDiagGridTex", 3);

    glBindVertexArray(fullscreenVao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    Shader::unbind();

    lastRenderedGridIndex_ = static_cast<int>(currIdx);
    hasRenderedGrid_ = true;

    if (frameSerial != lastAnalyzedSerial_) {
        hasPrevCellGrid_ = true;
        lastAnalyzedSerial_ = frameSerial;
        cellGridIndex_ = static_cast<int>(prevIdx);
    }

    // Developer Diagnostic Visualization Modes (3=LuminanceMap, 4=EdgeMap, 5=GlyphCoverageMap, 6=LumaComparison)
    if (rendererCfg.diagnosticViewMode >= 3 && rendererCfg.diagnosticViewMode <= 6) {
        targetFbo.bind();
        glViewport(0, 0, targetWidth, targetHeight);
        glClearColor(rendererCfg.clearColor[0], rendererCfg.clearColor[1], rendererCfg.clearColor[2], rendererCfg.clearColor[3]);
        glClear(GL_COLOR_BUFFER_BIT);

        diagShader_.bind();
        diagShader_.setInt("uCellGridTex", 0);
        diagShader_.setInt("uCellDiagTex", 1);
        diagShader_.setInt("uGlyphLutTex", 2);
        diagShader_.setInt("uGridCols", grid.columns);
        diagShader_.setInt("uGridRows", grid.rows);
        diagShader_.setVec2("uViewportSize", static_cast<float>(targetWidth), static_cast<float>(targetHeight));
        diagShader_.setVec2(
            "uContentSize",
            static_cast<float>(sourceVideoTex.width()),
            static_cast<float>(sourceVideoTex.height())
        );
        diagShader_.setInt("uFitToWindow", rendererCfg.fitToWindow ? 1 : 0);
        diagShader_.setFloat("uCharScale", asciiCfg.characterScale);
        diagShader_.setVec4("uBackgroundColor", rendererCfg.clearColor);
        diagShader_.setInt("uDiagMode", rendererCfg.diagnosticViewMode);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, cellGridTexs_[currIdx]);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, cellDiagTexs_[currIdx]);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, activeLutTex);

        glBindVertexArray(fullscreenVao);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindVertexArray(0);
        Shader::unbind();
        Framebuffer::unbind();
        return;
    }

    const bool runPostEffects = hasAnyPostEffect(effectsCfg);
    Framebuffer* glyphTarget = &targetFbo;
    if (runPostEffects) {
        if (!asciiSceneFbo_.resize(targetWidth, targetHeight)) {
            return;
        }
        glyphTarget = &asciiSceneFbo_;
    }

    // Pass 2: Single GPU instanced draw call rendering glyphs from GlyphAtlas (zero original video underneath)
    glyphTarget->bind();
    glViewport(0, 0, targetWidth, targetHeight);
    glClearColor(rendererCfg.clearColor[0], rendererCfg.clearColor[1], rendererCfg.clearColor[2], rendererCfg.clearColor[3]);
    glClear(GL_COLOR_BUFFER_BIT);

    instancedShader_.bind();
    instancedShader_.setInt("uCellGridTex", 0);
    instancedShader_.setInt("uGlyphLutTex", 1);
    instancedShader_.setInt("uGlyphAtlasTex", 2);
    instancedShader_.setInt("uGridCols", grid.columns);
    instancedShader_.setInt("uGridRows", grid.rows);
    instancedShader_.setVec2("uViewportSize", static_cast<float>(targetWidth), static_cast<float>(targetHeight));
    instancedShader_.setVec2(
        "uContentSize",
        static_cast<float>(sourceVideoTex.width()),
        static_cast<float>(sourceVideoTex.height())
    );
    instancedShader_.setInt("uFitToWindow", rendererCfg.fitToWindow ? 1 : 0);
    instancedShader_.setFloat("uCharSpacing", asciiCfg.characterSpacing);
    instancedShader_.setFloat("uCharScale", asciiCfg.characterScale);
    instancedShader_.setFloat("uGlyphAspect", glyphAtlas_.cellAspectRatio());
    instancedShader_.setInt("uUseLegacy", rendererCfg.useLegacyRenderer ? 1 : 0);
    instancedShader_.setVec4("uBackgroundColor", rendererCfg.clearColor);
    instancedShader_.setInt("uColourMode", colourModeToInt(asciiCfg.colourMode));

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, cellGridTexs_[currIdx]);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, activeLutTex);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, glyphAtlas_.atlasTextureId());

    glBindVertexArray(unitQuadVao_);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, grid.columns * grid.rows);
    glBindVertexArray(0);
    Shader::unbind();

    if (!runPostEffects) {
        Framebuffer::unbind();
        return;
    }

    // Effective per-effect intensities scaled by global effectIntensity
    const float master = effectsCfg.effectIntensity;
    const float bloomAmt = effectsCfg.bloom.enabled ? (effectsCfg.bloom.intensity * master) : 0.0f;
    const float glowAmt = effectsCfg.glow.enabled ? (effectsCfg.glow.intensity * master) : 0.0f;
    const float scanlineAmt = effectsCfg.scanlines.enabled ? (effectsCfg.scanlines.intensity * master) : 0.0f;
    const float chromaAmt = effectsCfg.chromaticAberration.enabled ? (effectsCfg.chromaticAberration.intensity * master) : 0.0f;
    const float grainAmt = effectsCfg.filmGrain.enabled ? (effectsCfg.filmGrain.intensity * master) : 0.0f;
    const float glitchAmt = effectsCfg.glitch.enabled ? (effectsCfg.glitch.intensity * master) : 0.0f;
    const float waveAmt = effectsCfg.waveDistortion.enabled ? (effectsCfg.waveDistortion.intensity * master) : 0.0f;
    const float gradAmt = effectsCfg.colourGradients.enabled ? (effectsCfg.colourGradients.intensity * master) : 0.0f;

    // Pass 2b: Separable half-resolution Bloom / Glow blur when enabled
    std::uint32_t bloomResultTex = asciiSceneFbo_.colorTextureId();
    if (bloomAmt > 0.001f || glowAmt > 0.001f) {
        const int halfW = std::max(32, targetWidth / 2);
        const int halfH = std::max(32, targetHeight / 2);
        if (bloomPingFbo_.resize(halfW, halfH) && bloomPongFbo_.resize(halfW, halfH)) {
            const float threshold = (glowAmt > 0.001f) ? 0.14f : 0.40f;

            // Extract brights / glow into bloomPingFbo_
            bloomPingFbo_.bind();
            bloomBlurShader_.bind();
            bloomBlurShader_.setInt("uInputTex", 0);
            bloomBlurShader_.setInt("uMode", 0);
            bloomBlurShader_.setFloat("uThreshold", threshold);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, asciiSceneFbo_.colorTextureId());
            glBindVertexArray(fullscreenVao);
            glDrawArrays(GL_TRIANGLES, 0, 6);

            // Gaussian blur iterations scaled by quality tier (export passes Ultra tier = 3)
            bloomBlurShader_.setInt("uMode", 1);
            bloomBlurShader_.setVec2("uTexelSize", 1.0f / static_cast<float>(halfW), 1.0f / static_cast<float>(halfH));
            int blurIterations = 2;
            if (qualityTier <= 0) {
                blurIterations = 1;
            } else if (glowAmt > 0.001f || qualityTier >= 3) {
                blurIterations = 3;
            }
            for (int iter = 0; iter < blurIterations; ++iter) {
                const float radius = 1.0f + static_cast<float>(iter) * 0.8f;
                bloomPongFbo_.bind();
                bloomBlurShader_.setVec2("uDirection", radius, 0.0f);
                glBindTexture(GL_TEXTURE_2D, bloomPingFbo_.colorTextureId());
                glDrawArrays(GL_TRIANGLES, 0, 6);

                bloomPingFbo_.bind();
                bloomBlurShader_.setVec2("uDirection", 0.0f, radius);
                glBindTexture(GL_TEXTURE_2D, bloomPongFbo_.colorTextureId());
                glDrawArrays(GL_TRIANGLES, 0, 6);
            }
            glBindVertexArray(0);
            Shader::unbind();
            bloomResultTex = bloomPingFbo_.colorTextureId();
        }
    }

    // Pass 3: Composite GPU Generative Effects -> targetFbo
    targetFbo.bind();
    glViewport(0, 0, targetWidth, targetHeight);
    effectsShader_.bind();
    effectsShader_.setInt("uAsciiTex", 0);
    effectsShader_.setInt("uBloomTex", 1);
    effectsShader_.setVec4("uBackgroundColor", rendererCfg.clearColor);
    effectsShader_.setVec2("uResolution", static_cast<float>(targetWidth), static_cast<float>(targetHeight));
    effectsShader_.setFloat("uTime", elapsedSeconds);
    effectsShader_.setFloat("uBloomIntensity", bloomAmt);
    effectsShader_.setFloat("uGlowIntensity", glowAmt);
    effectsShader_.setFloat("uScanlineIntensity", scanlineAmt);
    effectsShader_.setFloat("uChromaticIntensity", chromaAmt);
    effectsShader_.setFloat("uFilmGrainIntensity", grainAmt);
    effectsShader_.setFloat("uGlitchIntensity", glitchAmt);
    effectsShader_.setFloat("uWaveIntensity", waveAmt);
    effectsShader_.setFloat("uGradientIntensity", gradAmt);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, asciiSceneFbo_.colorTextureId());
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, bloomResultTex);

    glBindVertexArray(fullscreenVao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);

    Shader::unbind();
    Framebuffer::unbind();
}

bool AsciiRenderer::computeDiagnosticsSnapshot(core::AsciiDiagnosticsSnapshot& outSnapshot) const {
    outSnapshot = {};
    if (!initialized_ || !hasRenderedGrid_ || gridCols_ <= 0 || gridRows_ <= 0) {
        return false;
    }

    const auto& glyphs = lastUsedLegacy_
        ? glyphAtlas_.legacyActiveSetGlyphs()
        : glyphAtlas_.activeSetGlyphs();
    if (glyphs.empty()) {
        return false;
    }

    const std::size_t cellCount = static_cast<std::size_t>(gridCols_) * static_cast<std::size_t>(gridRows_);
    const std::size_t floatCount = cellCount * 4u;
    diagReadbackGrid_.resize(floatCount);
    diagReadbackAux_.resize(floatCount);

    glBindTexture(GL_TEXTURE_2D, cellGridTexs_[static_cast<std::size_t>(lastRenderedGridIndex_)]);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, diagReadbackGrid_.data());
    glBindTexture(GL_TEXTURE_2D, cellDiagTexs_[static_cast<std::size_t>(lastRenderedGridIndex_)]);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, diagReadbackAux_.data());
    glBindTexture(GL_TEXTURE_2D, 0);

    std::vector<std::uint32_t> counts(glyphs.size(), 0);
    double sumCov = 0.0;
    double sumSrcLuma = 0.0;
    double sumRenLuma = 0.0;
    double sumAbsErr = 0.0;
    std::vector<float> srcLumas(cellCount, 0.0f);
    std::vector<float> renLumas(cellCount, 0.0f);

    float maxSetAvgLum = 0.001f;
    for (const auto& gm : glyphs) {
        maxSetAvgLum = std::max(maxSetAvgLum, gm.averageLuminance);
    }

    for (std::size_t i = 0; i < cellCount; ++i) {
        const std::size_t base = i * 4u;
        const float r = std::clamp(diagReadbackGrid_[base + 0], 0.0f, 1.0f);
        const float g = std::clamp(diagReadbackGrid_[base + 1], 0.0f, 1.0f);
        const float b = std::clamp(diagReadbackGrid_[base + 2], 0.0f, 1.0f);
        const int gIdx = std::clamp(
            static_cast<int>(std::lround(diagReadbackGrid_[base + 3])),
            0,
            static_cast<int>(glyphs.size()) - 1
        );

        counts[static_cast<std::size_t>(gIdx)] += 1;
        const auto& gm = glyphs[static_cast<std::size_t>(gIdx)];
        sumCov += static_cast<double>(gm.inkCoverage);

        const float srcL = std::clamp(diagReadbackAux_[base + 0], 0.0f, 1.0f);
        const float peakRgb = std::max({r, g, b});
        float fgLuma = std::clamp(0.2126f * r + 0.7152f * g + 0.0722f * b, 0.0f, 1.0f);
        if (!lastUsedLegacy_ && peakRgb > 1e-4f) {
            const float sparse = 1.0f - std::clamp((gm.inkCoverage - 0.18f) / 0.67f, 0.0f, 1.0f);
            const float gammaPow = 0.92f + (0.60f - 0.92f) * sparse;
            const float lift = 1.02f + (1.24f - 1.02f) * sparse;
            const float targetPeak = std::clamp(
                std::max(std::pow(peakRgb, gammaPow), peakRgb) * (lift + (1.02f - lift) * peakRgb),
                0.0f,
                1.0f
            );
            fgLuma = std::clamp(fgLuma * (targetPeak / peakRgb), 0.0f, 1.0f);
        }
        const float relGlyphFill = std::clamp(gm.averageLuminance / maxSetAvgLum, 0.0f, 1.0f);
        const float renL = std::clamp(0.45f * gm.visualDensity + 0.55f * (relGlyphFill * fgLuma), 0.0f, 1.0f);

        srcLumas[i] = srcL;
        renLumas[i] = renL;
        sumSrcLuma += static_cast<double>(srcL);
        sumRenLuma += static_cast<double>(renL);
        sumAbsErr += std::abs(static_cast<double>(srcL - renL));

        const int sBin = std::clamp(static_cast<int>(srcL * 5.0f), 0, 4);
        const int rBin = std::clamp(static_cast<int>(renL * 5.0f), 0, 4);
        outSnapshot.sourceLumaZones[static_cast<std::size_t>(sBin)] += 1.0f;
        outSnapshot.renderedLumaZones[static_cast<std::size_t>(rBin)] += 1.0f;
    }

    const double invCells = 1.0 / static_cast<double>(cellCount);
    for (int z = 0; z < 5; ++z) {
        outSnapshot.sourceLumaZones[static_cast<std::size_t>(z)] *= static_cast<float>(invCells);
        outSnapshot.renderedLumaZones[static_cast<std::size_t>(z)] *= static_cast<float>(invCells);
    }

    outSnapshot.valid = true;
    outSnapshot.legacyRenderer = lastUsedLegacy_;
    outSnapshot.columns = gridCols_;
    outSnapshot.rows = gridRows_;
    outSnapshot.totalCells = static_cast<int>(cellCount);
    outSnapshot.availableGlyphs = static_cast<int>(glyphs.size());
    outSnapshot.averageGlyphCoverage = static_cast<float>(sumCov * invCells);
    outSnapshot.meanSourceLuma = static_cast<float>(sumSrcLuma * invCells);
    outSnapshot.meanRenderedLuma = static_cast<float>(sumRenLuma * invCells);
    outSnapshot.lumaMeanAbsError = static_cast<float>(sumAbsErr * invCells);

    // Pearson correlation between source cell luminance and reconstructed cell luminance
    double covSR = 0.0;
    double varS = 0.0;
    double varR = 0.0;
    for (std::size_t i = 0; i < cellCount; ++i) {
        const double ds = static_cast<double>(srcLumas[i]) - static_cast<double>(outSnapshot.meanSourceLuma);
        const double dr = static_cast<double>(renLumas[i]) - static_cast<double>(outSnapshot.meanRenderedLuma);
        covSR += ds * dr;
        varS += ds * ds;
        varR += dr * dr;
    }
    const double denom = std::sqrt(varS * varR);
    outSnapshot.lumaCorrelation = (denom > 1e-9) ? static_cast<float>(covSR / denom) : 0.0f;

    outSnapshot.glyphHistogram.resize(glyphs.size(), 0.0f);
    std::vector<core::GlyphUsageStat> statsList;
    statsList.reserve(glyphs.size());
    int uniqueUsed = 0;
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
        const std::uint32_t c = counts[i];
        outSnapshot.glyphHistogram[i] = static_cast<float>(static_cast<double>(c) * invCells);
        if (c > 0) {
            ++uniqueUsed;
            statsList.push_back(core::GlyphUsageStat{
                .codepoint = glyphs[i].codepoint,
                .label = formatCodepointLabel(glyphs[i].codepoint),
                .count = c,
                .percentage = static_cast<float>(static_cast<double>(c) * invCells * 100.0),
                .visualDensity = glyphs[i].visualDensity,
                .inkCoverage = glyphs[i].inkCoverage
            });
        }
    }
    outSnapshot.uniqueGlyphsUsed = uniqueUsed;

    std::sort(statsList.begin(), statsList.end(), [](const core::GlyphUsageStat& a, const core::GlyphUsageStat& b) {
        if (a.count != b.count) {
            return a.count > b.count;
        }
        return a.codepoint < b.codepoint;
    });
    if (statsList.size() > 12) {
        statsList.resize(12);
    }
    if (!statsList.empty()) {
        outSnapshot.topGlyphPercentage = statsList.front().percentage;
    }
    outSnapshot.topGlyphs = std::move(statsList);
    return true;
}

}  // namespace prism::rendering
