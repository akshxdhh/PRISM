#include "effects/StylizedEffect.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace prism::effects {

namespace {

std::uint8_t blendByte(std::uint8_t orig, float target, float intensity) noexcept {
    const float mixed = static_cast<float>(orig) * (1.0f - intensity) + target * intensity;
    return static_cast<std::uint8_t>(std::clamp(std::lround(mixed), 0l, 255l));
}

}  // namespace

StylizedEffect::StylizedEffect(const core::EffectsConfig& config) {
    configure(config);
}

void StylizedEffect::configure(const core::EffectsConfig& config) {
    enabled_ = config.enabled;
    preset_ = config.selectedEffect;
    intensity_ = std::clamp(config.effectIntensity, 0.0f, 1.0f);
}

void StylizedEffect::apply(core::VideoFrame& frame) const {
    if (!enabled_ || frame.empty() || preset_ == "None" || intensity_ <= 1e-4f) {
        return;
    }

    const std::size_t stride = (frame.format == core::PixelFormat::RGBA8) ? 4u : 3u;
    const std::size_t pixelCount = frame.pixels.size() / stride;

    for (std::size_t i = 0; i < pixelCount; ++i) {
        const std::size_t idx = i * stride;
        const std::uint8_t r8 = frame.pixels[idx + 0];
        const std::uint8_t g8 = frame.pixels[idx + 1];
        const std::uint8_t b8 = frame.pixels[idx + 2];

        float tr = static_cast<float>(r8);
        float tg = static_cast<float>(g8);
        float tb = static_cast<float>(b8);

        if (preset_ == "Noir Monochrome") {
            const float luma = 0.2126f * tr + 0.7152f * tg + 0.0722f * tb;
            const float sCurve = std::clamp((luma - 128.0f) * 1.18f + 128.0f, 0.0f, 255.0f);
            tr = tg = tb = sCurve;
        } else if (preset_ == "Cinema Warm") {
            tr = std::min(255.0f, tr * 1.12f + 10.0f);
            tg = std::min(255.0f, tg * 1.02f + 3.0f);
            tb = std::max(0.0f, tb * 0.86f - 6.0f);
        } else if (preset_ == "Posterize") {
            constexpr float levels = 5.0f;
            tr = std::round((tr / 255.0f) * levels) / levels * 255.0f;
            tg = std::round((tg / 255.0f) * levels) / levels * 255.0f;
            tb = std::round((tb / 255.0f) * levels) / levels * 255.0f;
        } else if (preset_ == "Invert") {
            tr = 255.0f - tr;
            tg = 255.0f - tg;
            tb = 255.0f - tb;
        } else {
            continue;
        }

        frame.pixels[idx + 0] = blendByte(r8, tr, intensity_);
        frame.pixels[idx + 1] = blendByte(g8, tg, intensity_);
        frame.pixels[idx + 2] = blendByte(b8, tb, intensity_);
    }
}

}  // namespace prism::effects
