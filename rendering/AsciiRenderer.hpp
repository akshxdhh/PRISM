#pragma once

#include "core/AppState.hpp"
#include "core/Config.hpp"
#include "rendering/Framebuffer.hpp"
#include "rendering/GlyphAtlas.hpp"
#include "rendering/Shader.hpp"
#include "rendering/Texture2D.hpp"
#include "utils/Error.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

namespace prism::rendering {

struct AsciiGridDimensions {
    int columns = 160;
    int rows = 60;
};

enum class PreviewQualityTier {
    Performance = 0,
    Balanced = 1,
    Quality = 2,
    Ultra = 3
};

[[nodiscard]] inline PreviewQualityTier parsePreviewQualityTier(std::string_view name) noexcept {
    if (name == "Performance") return PreviewQualityTier::Performance;
    if (name == "Quality") return PreviewQualityTier::Quality;
    if (name == "Ultra") return PreviewQualityTier::Ultra;
    return PreviewQualityTier::Balanced;
}

[[nodiscard]] inline float previewQualityBaseScale(PreviewQualityTier tier) noexcept {
    switch (tier) {
        case PreviewQualityTier::Performance: return 0.65f;
        case PreviewQualityTier::Balanced:    return 0.90f;
        case PreviewQualityTier::Quality:     return 1.00f;
        case PreviewQualityTier::Ultra:       return 1.25f;
    }
    return 0.90f;
}

class AsciiRenderer {
public:
    AsciiRenderer() = default;
    ~AsciiRenderer();

    AsciiRenderer(const AsciiRenderer&) = delete;
    AsciiRenderer& operator=(const AsciiRenderer&) = delete;

    [[nodiscard]] static AsciiGridDimensions computeGridDimensions(
        int videoWidth,
        int videoHeight,
        const core::AsciiSettingsConfig& asciiCfg,
        float cellAspectRatio
    ) noexcept;

    [[nodiscard]] utils::Result<void> initialize(
        const std::filesystem::path& shaderDir,
        std::string_view initialCharacterSet = "Standard"
    );
    void shutdown() noexcept;
    void resetTemporalHistory() noexcept;

    void renderToFramebuffer(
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
        int qualityTier = 1
    );

    [[nodiscard]] const GlyphAtlas& glyphAtlas() const noexcept { return glyphAtlas_; }
    [[nodiscard]] AsciiGridDimensions lastGridDimensions() const noexcept { return {gridCols_, gridRows_}; }
    [[nodiscard]] bool computeDiagnosticsSnapshot(core::AsciiDiagnosticsSnapshot& outSnapshot) const;

private:
    [[nodiscard]] bool ensureCellGridFbos(int cols, int rows);
    void destroyCellGridFbos() noexcept;
    static int colourModeToInt(std::string_view mode) noexcept;
    static bool hasAnyPostEffect(const core::EffectsConfig& fx) noexcept;

    bool initialized_ = false;
    GlyphAtlas glyphAtlas_;
    Shader analysisShader_;
    Shader legacyAnalysisShader_;
    Shader diagShader_;
    Shader instancedShader_;
    Shader bloomBlurShader_;
    Shader effectsShader_;

    std::uint32_t unitQuadVao_ = 0;
    std::uint32_t unitQuadVbo_ = 0;

    std::array<std::uint32_t, 2> cellGridFbos_{0, 0};
    std::array<std::uint32_t, 2> cellGridTexs_{0, 0};
    std::array<std::uint32_t, 2> cellDiagTexs_{0, 0};
    int cellGridIndex_ = 0;
    int lastRenderedGridIndex_ = 0;
    bool hasRenderedGrid_ = false;
    bool hasPrevCellGrid_ = false;
    bool lastUsedLegacy_ = false;
    std::uint64_t lastAnalyzedSerial_ = 0;
    int gridCols_ = 0;
    int gridRows_ = 0;
    mutable std::vector<float> diagReadbackGrid_;
    mutable std::vector<float> diagReadbackAux_;

    Framebuffer asciiSceneFbo_;
    Framebuffer bloomPingFbo_;
    Framebuffer bloomPongFbo_;
};

}  // namespace prism::rendering
