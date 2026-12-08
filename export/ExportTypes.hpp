#pragma once

#include "core/Config.hpp"

#include <cstdint>
#include <string>

namespace prism::export_io {

enum class ExportFormat {
    MP4 = 0,
    WebM,
    GIF,
    PNG,
    PngSequence
};

[[nodiscard]] inline const char* exportFormatLabel(ExportFormat fmt) noexcept {
    switch (fmt) {
        case ExportFormat::MP4:
            return "MP4 (H.264)";
        case ExportFormat::WebM:
            return "WebM (VP9/VP8)";
        case ExportFormat::GIF:
            return "Animated GIF";
        case ExportFormat::PNG:
            return "PNG Image (Current Frame)";
        case ExportFormat::PngSequence:
            return "PNG Sequence";
    }
    return "MP4 (H.264)";
}

[[nodiscard]] inline const char* exportFormatExtension(ExportFormat fmt) noexcept {
    switch (fmt) {
        case ExportFormat::MP4:
            return ".mp4";
        case ExportFormat::WebM:
            return ".webm";
        case ExportFormat::GIF:
            return ".gif";
        case ExportFormat::PNG:
        case ExportFormat::PngSequence:
            return ".png";
    }
    return ".mp4";
}

struct ExportJobConfig {
    std::string sourceVideoPath;
    std::string outputDirectory = "exports";
    std::string baseFileName = "prism_export";
    ExportFormat format = ExportFormat::MP4;

    int outputWidth = 1280;
    int outputHeight = 720;
    double fps = 30.0;
    int bitrateKbps = 8000;
    int qualityPercent = 85;  // [10, 100]

    double startTimeSeconds = 0.0;
    double endTimeSeconds = 0.0;
    bool includeAudio = true;

    // Exact snapshot of preview rendering settings used during offline export
    core::RendererConfig rendererConfig{};
    core::AsciiSettingsConfig asciiConfig{};
    core::EffectsConfig effectsConfig{};
};

struct ExportProgress {
    bool active = false;
    bool completed = false;
    bool cancelled = false;
    bool failed = false;
    double fraction = 0.0;
    std::uint64_t framesProcessed = 0;
    std::uint64_t totalFramesEstimated = 0;
    double currentTimeSeconds = 0.0;
    double elapsedSeconds = 0.0;
    std::string statusText;
    std::string outputPath;
    std::string errorMessage;
};

}  // namespace prism::export_io
