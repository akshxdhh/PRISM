#pragma once

#include "utils/Error.hpp"

#include <array>
#include <filesystem>
#include <string>

namespace prism::core {

struct WindowConfig {
    std::string title = "PRISM";
    int width = 1440;
    int height = 900;
    bool maximized = false;
    bool vsync = true;
};

struct RendererConfig {
    std::array<float, 4> clearColor = {0.0314f, 0.0353f, 0.0314f, 1.0f}; // #080908
    bool showCalibrationGrid = true;
    bool fitToWindow = true;
    bool showAsciiPreview = true;
    std::string previewQuality = "Balanced";  // Performance | Balanced | Quality | Ultra
    bool adaptivePreviewResolution = true;

    // Transient developer diagnostic controls (runtime-only, not persisted to user config)
    bool useLegacyRenderer = false;
    int diagnosticViewMode = 0;  // Matches core::DiagnosticViewMode
};

struct AsciiSettingsConfig {
    int density = 60;                     // [10, 100]
    std::string characterSet = "Standard";
    float characterScale = 1.0f;          // [0.5, 2.5]
    float characterSpacing = 1.0f;        // [0.8, 1.6]
    std::string colourMode = "Full RGB";
    float edgeSensitivity = 1.0f;         // [0.0, 2.0]
    float temporalStability = 0.70f;      // [0.0, 1.0]
};

struct VideoConfig {
    std::string lastOpenedPath;
    bool loopPlayback = true;
    double playbackSpeed = 1.0;
};

struct EffectChannelConfig {
    bool enabled = false;
    float intensity = 0.45f;  // [0.0, 1.0]
};

struct EffectsConfig {
    bool enabled = true;
    float brightness = 0.0f;         // [-1.0, 1.0]
    float contrast = 1.0f;           // [0.2, 2.5]
    float gamma = 1.0f;              // [0.3, 2.5]
    float saturation = 1.0f;         // [0.0, 2.5]
    float detailEnhancement = 0.35f; // [0.0, 1.0]
    float effectIntensity = 1.0f;    // [0.0, 1.0] master scale
    std::string selectedEffect = "None";

    EffectChannelConfig bloom{false, 0.45f};
    EffectChannelConfig glow{false, 0.40f};
    EffectChannelConfig scanlines{false, 0.35f};
    EffectChannelConfig chromaticAberration{false, 0.35f};
    EffectChannelConfig filmGrain{false, 0.25f};
    EffectChannelConfig glitch{false, 0.30f};
    EffectChannelConfig waveDistortion{false, 0.30f};
    EffectChannelConfig colourGradients{false, 0.40f};
};

struct ExportConfig {
    std::string outputDirectory = "exports";
    std::string defaultFormat = "ansi_txt";
    bool includeTrailingNewline = true;
};

struct LoggingConfig {
    std::string minLevel = "INFO";
    bool logToFile = true;
};

struct AppConfig {
    int schemaVersion = 1;
    WindowConfig window;
    RendererConfig renderer;
    AsciiSettingsConfig ascii;
    VideoConfig video;
    EffectsConfig effects;
    ExportConfig exportSettings;
    LoggingConfig logging;
};

class ConfigManager {
public:
    static AppConfig makeDefault();
    static void validateAndClamp(AppConfig& config);

    static utils::Result<AppConfig> loadFromFile(const std::filesystem::path& path);
    static utils::Result<void> saveToFile(const std::filesystem::path& path, const AppConfig& config);

    static std::string serializeToString(const AppConfig& config);
    static utils::Result<AppConfig> deserializeFromString(const std::string& jsonText);
};

}  // namespace prism::core
