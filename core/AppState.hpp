#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace prism::core {

enum class PlaybackState {
    Idle = 0,
    Opening,
    Loaded,
    Playing,
    Paused,
    EndOfFile,
    Error
};

enum class DiagnosticViewMode {
    Normal = 0,
    OriginalFrame,
    CurrentGlyphs,
    LuminanceMap,
    EdgeMap,
    GlyphCoverageMap,
    LumaComparison
};

struct GlyphUsageStat {
    std::uint32_t codepoint = 0;
    std::string label;
    std::uint32_t count = 0;
    float percentage = 0.0f;
    float visualDensity = 0.0f;
    float inkCoverage = 0.0f;
};

struct AsciiDiagnosticsSnapshot {
    bool valid = false;
    bool legacyRenderer = false;
    int columns = 0;
    int rows = 0;
    int totalCells = 0;
    int uniqueGlyphsUsed = 0;
    int availableGlyphs = 0;
    float averageGlyphCoverage = 0.0f;
    float topGlyphPercentage = 0.0f;
    float meanSourceLuma = 0.0f;
    float meanRenderedLuma = 0.0f;
    float lumaMeanAbsError = 0.0f;
    float lumaCorrelation = 0.0f;
    std::array<float, 5> sourceLumaZones{};    // Deep Shadow, Dark Mid, Mid, Bright Mid, Highlight
    std::array<float, 5> renderedLumaZones{};  // Matching 5 tonal bands after glyph reconstruction
    std::vector<GlyphUsageStat> topGlyphs;
    std::vector<float> glyphHistogram;         // Normalized [0..1] per active glyph
};

struct VideoMediaInfo {
    bool loaded = false;
    std::string filePath;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    double durationSeconds = 0.0;
    std::int64_t totalFramesEstimate = 0;
    bool isVariableFrameRate = false;
    bool hasAudio = false;
    std::string audioCodecName;
    int audioSampleRate = 0;
    int audioChannels = 0;
    std::string codecName;
    std::string codecLongName;
    std::string containerFormat;
    std::string pixelFormatName;
};

struct GpuInfo {
    std::string vendor;
    std::string renderer;
    std::string glVersion;
    std::string glslVersion;
    int glMajor = 0;
    int glMinor = 0;
    int maxTextureSize = 0;
    int maxRenderbufferSize = 0;
    int maxTextureUnits = 0;
    bool supportsVramQuery = false;
    int vramTotalMB = -1;
    int vramAvailableMB = -1;
};

struct RuntimeStats {
    double fps = 0.0;
    double frameTimeMs = 0.0;
    double decodeTimeMs = 0.0;
    double renderTimeMs = 0.0;
    std::uint64_t renderedFrames = 0;
    double currentPtsSeconds = 0.0;
    std::uint64_t decodedFrames = 0;
    std::uint64_t droppedFrames = 0;
    std::size_t bufferedFrames = 0;
    std::size_t queueCapacity = 0;
    int asciiColumns = 0;
    int asciiRows = 0;
    int renderWidth = 0;
    int renderHeight = 0;
    float renderScale = 1.0f;
    std::size_t processWorkingSetMB = 0;
    std::string ffmpegVersion;
    GpuInfo gpu;
};

}  // namespace prism::core
