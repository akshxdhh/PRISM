#pragma once

#include "utils/Error.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace prism::rendering {

enum class CharacterSetId {
    Standard = 0,
    Dense,
    ExtendedAscii,
    Geometric,
    Minimal
};

struct GlyphMetrics {
    std::uint32_t codepoint = 0;
    int cellWidth = 0;
    int cellHeight = 0;
    int inkWidth = 0;
    int inkHeight = 0;
    float uvMinX = 0.0f;
    float uvMinY = 0.0f;
    float uvMaxX = 0.0f;
    float uvMaxY = 0.0f;
    float averageLuminance = 0.0f;
    float inkCoverage = 0.0f;
    float visualDensity = 0.0f;
    float normLuminance = 0.0f;
    float normInkCoverage = 0.0f;
    float quadTopLeft = 0.0f;
    float quadTopRight = 0.0f;
    float quadBottomLeft = 0.0f;
    float quadBottomRight = 0.0f;
    float horizontalEdgeStrength = 0.0f;
    float verticalEdgeStrength = 0.0f;
    float diagSlashStrength = 0.0f;
    float diagBackslashStrength = 0.0f;
    float diagonalBias = 0.0f;
    float spatialSpread = 0.0f;
    float uniformity = 0.0f;
    float localContrast = 0.0f;

    // 2 cols x 3 rows normalized spatial density zones (TL, TR, ML, MR, BL, BR)
    std::array<float, 6> zones{};
    // 3 cols x 4 rows downsampled & normalized glyph bitmap [0, 1]
    std::array<float, 12> normBitmap3x4{};

    // Unmodified v1.0 metrics preserved for side-by-side Legacy v1.0 comparison
    float legacyVisualDensity = 0.0f;
    float legacyQuadTL = 0.0f;
    float legacyQuadTR = 0.0f;
    float legacyQuadBL = 0.0f;
    float legacyQuadBR = 0.0f;
    float legacyHEdge = 0.0f;
    float legacyVEdge = 0.0f;
    float legacyDiag = 0.0f;
    float legacySpread = 0.0f;
};

class GlyphAtlas {
public:
    static constexpr std::array<std::string_view, 5> availableCharacterSets() noexcept {
        return {"Standard", "Dense", "Extended ASCII", "Geometric", "Minimal"};
    }

    static CharacterSetId parseCharacterSetName(std::string_view name) noexcept;
    static std::vector<std::uint32_t> codepointsForSet(CharacterSetId setId);

    GlyphAtlas() = default;
    ~GlyphAtlas();

    GlyphAtlas(const GlyphAtlas&) = delete;
    GlyphAtlas& operator=(const GlyphAtlas&) = delete;

    // Builds the CPU R8 glyph atlas and computes all glyph metrics (no GL context required).
    [[nodiscard]] utils::Result<void> buildCpuAtlas(int cellWidth = 32, int cellHeight = 48);

    // Uploads the pre-rendered atlas and active character set LUT to OpenGL textures.
    [[nodiscard]] utils::Result<void> uploadToGpu(std::string_view initialCharacterSet = "Standard");
    void selectCharacterSet(std::string_view characterSetName);
    void destroyGpu() noexcept;

    [[nodiscard]] bool isCpuReady() const noexcept { return !atlasPixels_.empty() && !allGlyphs_.empty(); }
    [[nodiscard]] bool isGpuReady() const noexcept { return atlasTextureId_ != 0 && lutTextureId_ != 0; }

    [[nodiscard]] int atlasWidth() const noexcept { return atlasWidth_; }
    [[nodiscard]] int atlasHeight() const noexcept { return atlasHeight_; }
    [[nodiscard]] int cellWidth() const noexcept { return cellWidth_; }
    [[nodiscard]] int cellHeight() const noexcept { return cellHeight_; }
    [[nodiscard]] float cellAspectRatio() const noexcept {
        return cellHeight_ > 0 ? static_cast<float>(cellWidth_) / static_cast<float>(cellHeight_) : 0.667f;
    }

    [[nodiscard]] const std::vector<GlyphMetrics>& allGlyphs() const noexcept { return allGlyphs_; }
    [[nodiscard]] const std::vector<GlyphMetrics>& activeSetGlyphs() const noexcept { return activeSetGlyphs_; }
    [[nodiscard]] const std::vector<GlyphMetrics>& legacyActiveSetGlyphs() const noexcept { return legacyActiveSetGlyphs_; }
    [[nodiscard]] int activeGlyphCount() const noexcept { return static_cast<int>(activeSetGlyphs_.size()); }
    [[nodiscard]] const std::string& activeCharacterSetName() const noexcept { return activeSetName_; }

    [[nodiscard]] std::uint32_t atlasTextureId() const noexcept { return atlasTextureId_; }
    [[nodiscard]] std::uint32_t lutTextureId() const noexcept { return lutTextureId_; }
    [[nodiscard]] std::uint32_t legacyLutTextureId() const noexcept { return legacyLutTextureId_; }

private:
    void computeGlyphMetricsFromBitmap(
        std::size_t glyphIndex,
        int slotX,
        int slotY
    );
    void buildActiveSetTable(std::string_view setName);
    void uploadActiveSetLutToGpu();

    int cellWidth_ = 32;
    int cellHeight_ = 48;
    int gridCols_ = 16;
    int gridRows_ = 16;
    int atlasWidth_ = 0;
    int atlasHeight_ = 0;

    std::vector<std::uint8_t> atlasPixels_;
    std::vector<GlyphMetrics> allGlyphs_;
    std::unordered_map<std::uint32_t, std::size_t> codepointToIndex_;

    std::string activeSetName_ = "Standard";
    std::vector<GlyphMetrics> activeSetGlyphs_;
    std::vector<GlyphMetrics> legacyActiveSetGlyphs_;

    std::uint32_t atlasTextureId_ = 0;
    std::uint32_t lutTextureId_ = 0;
    std::uint32_t legacyLutTextureId_ = 0;
};

}  // namespace prism::rendering
