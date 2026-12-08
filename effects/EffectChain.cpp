#include "effects/EffectChain.hpp"

#include <cmath>
#include <cstring>

namespace prism::effects {

EffectChain::EffectChain() {
    auto grade = std::make_unique<ColorGradeEffect>();
    colorGrade_ = grade.get();
    effects_.push_back(std::move(grade));

    auto stylized = std::make_unique<StylizedEffect>();
    stylized_ = stylized.get();
    effects_.push_back(std::move(stylized));
}

void EffectChain::syncFromConfig(const core::EffectsConfig& config) {
    if (colorGrade_ != nullptr) {
        colorGrade_->configure(config);
    }
    if (stylized_ != nullptr) {
        stylized_->configure(config);
    }

    const bool gradeActive =
        std::abs(config.brightness) > 1e-4f ||
        std::abs(config.contrast - 1.0f) > 1e-4f ||
        std::abs(config.gamma - 1.0f) > 1e-4f ||
        std::abs(config.saturation - 1.0f) > 1e-4f ||
        config.detailEnhancement > 1e-3f;

    const bool stylizedActive =
        config.enabled &&
        config.selectedEffect != "None" &&
        config.effectIntensity > 1e-4f;

    hasActiveModifications_ = gradeActive || stylizedActive;
}

void EffectChain::process(core::VideoFrame& frame) const {
    if (frame.empty() || !hasActiveModifications_) {
        return;
    }
    for (const auto& effect : effects_) {
        if (effect && effect->isEnabled()) {
            effect->apply(frame);
        }
    }
}

void EffectChain::processInto(const core::VideoFrame& src, core::VideoFrame& dst) const {
    if (src.empty()) {
        return;
    }
    dst.width = src.width;
    dst.height = src.height;
    dst.ptsSeconds = src.ptsSeconds;
    dst.durationSeconds = src.durationSeconds;
    dst.frameIndex = src.frameIndex;
    dst.generation = src.generation;
    dst.format = src.format;
    if (dst.pixels.size() != src.pixels.size()) {
        dst.pixels.resize(src.pixels.size());
    }
    std::memcpy(dst.pixels.data(), src.pixels.data(), src.pixels.size());
    process(dst);
}

}  // namespace prism::effects
