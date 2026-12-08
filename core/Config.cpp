#include "core/Config.hpp"

#include "utils/Log.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace prism::core {

namespace {

using json = nlohmann::json;

template <typename T>
void readIfPresent(const json& obj, const char* key, T& target) {
    if (obj.contains(key) && !obj.at(key).is_null()) {
        target = obj.at(key).get<T>();
    }
}

json channelToJson(const EffectChannelConfig& ch) {
    return json{{"enabled", ch.enabled}, {"intensity", ch.intensity}};
}

void readChannel(const json& obj, const char* key, EffectChannelConfig& target) {
    if (obj.contains(key) && obj.at(key).is_object()) {
        const auto& c = obj.at(key);
        readIfPresent(c, "enabled", target.enabled);
        readIfPresent(c, "intensity", target.intensity);
    }
}

json configToJson(const AppConfig& cfg) {
    return json{
        {"schemaVersion", cfg.schemaVersion},
        {"window", {
            {"title", cfg.window.title},
            {"width", cfg.window.width},
            {"height", cfg.window.height},
            {"maximized", cfg.window.maximized},
            {"vsync", cfg.window.vsync}
        }},
        {"renderer", {
            {"clearColor", cfg.renderer.clearColor},
            {"showCalibrationGrid", cfg.renderer.showCalibrationGrid},
            {"fitToWindow", cfg.renderer.fitToWindow},
            {"showAsciiPreview", cfg.renderer.showAsciiPreview},
            {"previewQuality", cfg.renderer.previewQuality},
            {"adaptivePreviewResolution", cfg.renderer.adaptivePreviewResolution}
        }},
        {"ascii", {
            {"density", cfg.ascii.density},
            {"characterSet", cfg.ascii.characterSet},
            {"characterScale", cfg.ascii.characterScale},
            {"characterSpacing", cfg.ascii.characterSpacing},
            {"colourMode", cfg.ascii.colourMode},
            {"edgeSensitivity", cfg.ascii.edgeSensitivity},
            {"temporalStability", cfg.ascii.temporalStability}
        }},
        {"video", {
            {"lastOpenedPath", cfg.video.lastOpenedPath},
            {"loopPlayback", cfg.video.loopPlayback},
            {"playbackSpeed", cfg.video.playbackSpeed}
        }},
        {"effects", {
            {"enabled", cfg.effects.enabled},
            {"brightness", cfg.effects.brightness},
            {"contrast", cfg.effects.contrast},
            {"gamma", cfg.effects.gamma},
            {"saturation", cfg.effects.saturation},
            {"detailEnhancement", cfg.effects.detailEnhancement},
            {"effectIntensity", cfg.effects.effectIntensity},
            {"selectedEffect", cfg.effects.selectedEffect},
            {"bloom", channelToJson(cfg.effects.bloom)},
            {"glow", channelToJson(cfg.effects.glow)},
            {"scanlines", channelToJson(cfg.effects.scanlines)},
            {"chromaticAberration", channelToJson(cfg.effects.chromaticAberration)},
            {"filmGrain", channelToJson(cfg.effects.filmGrain)},
            {"glitch", channelToJson(cfg.effects.glitch)},
            {"waveDistortion", channelToJson(cfg.effects.waveDistortion)},
            {"colourGradients", channelToJson(cfg.effects.colourGradients)}
        }},
        {"export", {
            {"outputDirectory", cfg.exportSettings.outputDirectory},
            {"defaultFormat", cfg.exportSettings.defaultFormat},
            {"includeTrailingNewline", cfg.exportSettings.includeTrailingNewline}
        }},
        {"logging", {
            {"minLevel", cfg.logging.minLevel},
            {"logToFile", cfg.logging.logToFile}
        }}
    };
}

}  // namespace

AppConfig ConfigManager::makeDefault() {
    return AppConfig{};
}

void ConfigManager::validateAndClamp(AppConfig& config) {
    if (config.window.title.empty()) {
        config.window.title = "PRISM";
    }
    config.window.width = std::clamp(config.window.width, 640, 7680);
    config.window.height = std::clamp(config.window.height, 480, 4320);

    for (float& ch : config.renderer.clearColor) {
        ch = std::clamp(ch, 0.0f, 1.0f);
    }
    if (config.renderer.previewQuality != "Performance" &&
        config.renderer.previewQuality != "Balanced" &&
        config.renderer.previewQuality != "Quality" &&
        config.renderer.previewQuality != "Ultra") {
        config.renderer.previewQuality = "Balanced";
    }

    config.ascii.density = std::clamp(config.ascii.density, 10, 100);
    config.ascii.characterScale = std::clamp(config.ascii.characterScale, 0.5f, 2.5f);
    config.ascii.characterSpacing = std::clamp(config.ascii.characterSpacing, 0.8f, 1.6f);
    config.ascii.edgeSensitivity = std::clamp(config.ascii.edgeSensitivity, 0.0f, 2.0f);
    config.ascii.temporalStability = std::clamp(config.ascii.temporalStability, 0.0f, 1.0f);
    if (config.ascii.characterSet != "Standard" &&
        config.ascii.characterSet != "Dense" &&
        config.ascii.characterSet != "Extended ASCII" &&
        config.ascii.characterSet != "Geometric" &&
        config.ascii.characterSet != "Minimal") {
        config.ascii.characterSet = "Standard";
    }
    if (config.ascii.colourMode != "Full RGB" &&
        config.ascii.colourMode != "256-Color" &&
        config.ascii.colourMode != "Monochrome" &&
        config.ascii.colourMode != "Grayscale") {
        config.ascii.colourMode = "Full RGB";
    }

    config.video.playbackSpeed = std::clamp(config.video.playbackSpeed, 0.1, 4.0);

    config.effects.brightness = std::clamp(config.effects.brightness, -1.0f, 1.0f);
    config.effects.contrast = std::clamp(config.effects.contrast, 0.2f, 2.5f);
    config.effects.gamma = std::clamp(config.effects.gamma, 0.3f, 2.5f);
    config.effects.saturation = std::clamp(config.effects.saturation, 0.0f, 2.5f);
    config.effects.detailEnhancement = std::clamp(config.effects.detailEnhancement, 0.0f, 1.0f);
    config.effects.effectIntensity = std::clamp(config.effects.effectIntensity, 0.0f, 1.0f);
    if (config.effects.selectedEffect.empty()) {
        config.effects.selectedEffect = "None";
    }

    auto clampChannel = [](EffectChannelConfig& ch) {
        ch.intensity = std::clamp(ch.intensity, 0.0f, 1.0f);
    };
    clampChannel(config.effects.bloom);
    clampChannel(config.effects.glow);
    clampChannel(config.effects.scanlines);
    clampChannel(config.effects.chromaticAberration);
    clampChannel(config.effects.filmGrain);
    clampChannel(config.effects.glitch);
    clampChannel(config.effects.waveDistortion);
    clampChannel(config.effects.colourGradients);

    if (config.exportSettings.defaultFormat != "plain_txt" &&
        config.exportSettings.defaultFormat != "ansi_txt") {
        config.exportSettings.defaultFormat = "ansi_txt";
    }
}

std::string ConfigManager::serializeToString(const AppConfig& config) {
    AppConfig validated = config;
    validateAndClamp(validated);
    return configToJson(validated).dump(4);
}

utils::Result<AppConfig> ConfigManager::deserializeFromString(const std::string& jsonText) {
    try {
        const json root = json::parse(jsonText);
        if (!root.is_object()) {
            return utils::Error{
                .code = utils::ErrorCode::ConfigError,
                .message = "Root JSON value must be an object",
                .context = "ConfigManager::deserializeFromString"
            };
        }

        AppConfig cfg = makeDefault();
        readIfPresent(root, "schemaVersion", cfg.schemaVersion);

        if (root.contains("window") && root.at("window").is_object()) {
            const auto& w = root.at("window");
            readIfPresent(w, "title", cfg.window.title);
            readIfPresent(w, "width", cfg.window.width);
            readIfPresent(w, "height", cfg.window.height);
            readIfPresent(w, "maximized", cfg.window.maximized);
            readIfPresent(w, "vsync", cfg.window.vsync);
        }

        if (root.contains("renderer") && root.at("renderer").is_object()) {
            const auto& r = root.at("renderer");
            readIfPresent(r, "clearColor", cfg.renderer.clearColor);
            readIfPresent(r, "showCalibrationGrid", cfg.renderer.showCalibrationGrid);
            readIfPresent(r, "fitToWindow", cfg.renderer.fitToWindow);
            readIfPresent(r, "showAsciiPreview", cfg.renderer.showAsciiPreview);
            readIfPresent(r, "previewQuality", cfg.renderer.previewQuality);
            readIfPresent(r, "adaptivePreviewResolution", cfg.renderer.adaptivePreviewResolution);
            if (!r.contains("showAsciiPreview")) {
                readIfPresent(r, "showProcessedPreview", cfg.renderer.showAsciiPreview);
            }
        }

        if (root.contains("ascii") && root.at("ascii").is_object()) {
            const auto& a = root.at("ascii");
            readIfPresent(a, "density", cfg.ascii.density);
            readIfPresent(a, "characterSet", cfg.ascii.characterSet);
            readIfPresent(a, "characterScale", cfg.ascii.characterScale);
            readIfPresent(a, "characterSpacing", cfg.ascii.characterSpacing);
            readIfPresent(a, "colourMode", cfg.ascii.colourMode);
            readIfPresent(a, "edgeSensitivity", cfg.ascii.edgeSensitivity);
            readIfPresent(a, "temporalStability", cfg.ascii.temporalStability);
        }

        if (root.contains("video") && root.at("video").is_object()) {
            const auto& v = root.at("video");
            readIfPresent(v, "lastOpenedPath", cfg.video.lastOpenedPath);
            readIfPresent(v, "loopPlayback", cfg.video.loopPlayback);
            readIfPresent(v, "playbackSpeed", cfg.video.playbackSpeed);
        }

        if (root.contains("effects") && root.at("effects").is_object()) {
            const auto& e = root.at("effects");
            readIfPresent(e, "enabled", cfg.effects.enabled);
            readIfPresent(e, "brightness", cfg.effects.brightness);
            readIfPresent(e, "contrast", cfg.effects.contrast);
            readIfPresent(e, "gamma", cfg.effects.gamma);
            readIfPresent(e, "saturation", cfg.effects.saturation);
            readIfPresent(e, "detailEnhancement", cfg.effects.detailEnhancement);
            readIfPresent(e, "effectIntensity", cfg.effects.effectIntensity);
            readIfPresent(e, "selectedEffect", cfg.effects.selectedEffect);
            readChannel(e, "bloom", cfg.effects.bloom);
            readChannel(e, "glow", cfg.effects.glow);
            readChannel(e, "scanlines", cfg.effects.scanlines);
            readChannel(e, "chromaticAberration", cfg.effects.chromaticAberration);
            readChannel(e, "filmGrain", cfg.effects.filmGrain);
            readChannel(e, "glitch", cfg.effects.glitch);
            readChannel(e, "waveDistortion", cfg.effects.waveDistortion);
            readChannel(e, "colourGradients", cfg.effects.colourGradients);
        }

        if (root.contains("export") && root.at("export").is_object()) {
            const auto& ex = root.at("export");
            readIfPresent(ex, "outputDirectory", cfg.exportSettings.outputDirectory);
            readIfPresent(ex, "defaultFormat", cfg.exportSettings.defaultFormat);
            readIfPresent(ex, "includeTrailingNewline", cfg.exportSettings.includeTrailingNewline);
        }

        if (root.contains("logging") && root.at("logging").is_object()) {
            const auto& l = root.at("logging");
            readIfPresent(l, "minLevel", cfg.logging.minLevel);
            readIfPresent(l, "logToFile", cfg.logging.logToFile);
        }

        validateAndClamp(cfg);
        return cfg;
    } catch (const std::exception& ex) {
        return utils::Error{
            .code = utils::ErrorCode::ParseError,
            .message = ex.what(),
            .context = "ConfigManager::deserializeFromString"
        };
    }
}

utils::Result<AppConfig> ConfigManager::loadFromFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return utils::Error{
            .code = utils::ErrorCode::FileNotFound,
            .message = "Configuration file does not exist: " + path.string(),
            .context = "ConfigManager::loadFromFile"
        };
    }

    std::ifstream in(path, std::ios::in);
    if (!in.is_open()) {
        return utils::Error{
            .code = utils::ErrorCode::IoError,
            .message = "Unable to open configuration file: " + path.string(),
            .context = "ConfigManager::loadFromFile"
        };
    }

    std::ostringstream buffer;
    buffer << in.rdbuf();
    auto result = deserializeFromString(buffer.str());
    if (result) {
        PRISM_LOG_INFO("config", "Loaded configuration from '{}'", path.string());
    }
    return result;
}

utils::Result<void> ConfigManager::saveToFile(const std::filesystem::path& path, const AppConfig& config) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return utils::Error{
                .code = utils::ErrorCode::IoError,
                .message = "Failed to create config directory: " + ec.message(),
                .context = "ConfigManager::saveToFile"
            };
        }
    }

    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (!out.is_open()) {
        return utils::Error{
            .code = utils::ErrorCode::IoError,
            .message = "Unable to write configuration file: " + path.string(),
            .context = "ConfigManager::saveToFile"
        };
    }

    out << serializeToString(config) << '\n';
    if (!out.good()) {
        return utils::Error{
            .code = utils::ErrorCode::IoError,
            .message = "Write failure while saving configuration: " + path.string(),
            .context = "ConfigManager::saveToFile"
        };
    }

    PRISM_LOG_INFO("config", "Saved configuration to '{}'", path.string());
    return utils::Result<void>::ok();
}

}  // namespace prism::core
