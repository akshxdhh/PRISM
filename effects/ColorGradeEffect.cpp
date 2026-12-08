#include "effects/ColorGradeEffect.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace prism::effects {

namespace {

std::uint8_t toByte(float v) noexcept {
    const float clamped = std::clamp(v, 0.0f, 1.0f);
    return static_cast<std::uint8_t>(std::lround(clamped * 255.0f));
}

}  // namespace

ColorGradeEffect::ColorGradeEffect(const core::EffectsConfig& config) {
    configure(config);
}

void ColorGradeEffect::configure(const core::EffectsConfig& config) noexcept {
    config_ = config;
    enabled_ = true;  // Image adjustments operate independently of stylized effect toggle
}

void ColorGradeEffect::apply(core::VideoFrame& frame) const {
    if (!enabled_ || frame.empty()) {
        return;
    }

    const std::size_t stride = (frame.format == core::PixelFormat::RGBA8) ? 4u : 3u;
    const std::size_t pixelCount = frame.pixels.size() / stride;

    const float invGamma = 1.0f / std::max(0.2f, config_.gamma);
    const float contrast = config_.contrast;
    const float brightness = config_.brightness;
    const float saturation = config_.saturation;

    for (std::size_t i = 0; i < pixelCount; ++i) {
        const std::size_t idx = i * stride;
        float r = static_cast<float>(frame.pixels[idx + 0]) / 255.0f;
        float g = static_cast<float>(frame.pixels[idx + 1]) / 255.0f;
        float b = static_cast<float>(frame.pixels[idx + 2]) / 255.0f;

        // Contrast around midpoint + brightness offset
        r = (r - 0.5f) * contrast + 0.5f + brightness;
        g = (g - 0.5f) * contrast + 0.5f + brightness;
        b = (b - 0.5f) * contrast + 0.5f + brightness;

        r = std::clamp(r, 0.0f, 1.0f);
        g = std::clamp(g, 0.0f, 1.0f);
        b = std::clamp(b, 0.0f, 1.0f);

        // Gamma curve
        if (std::abs(invGamma - 1.0f) > 1e-4f) {
            r = std::pow(r, invGamma);
            g = std::pow(g, invGamma);
            b = std::pow(b, invGamma);
        }

        // Rec.709 luminance saturation adjustment
        if (std::abs(saturation - 1.0f) > 1e-4f) {
            const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            r = luma + (r - luma) * saturation;
            g = luma + (g - luma) * saturation;
            b = luma + (b - luma) * saturation;
        }

        frame.pixels[idx + 0] = toByte(r);
        frame.pixels[idx + 1] = toByte(g);
        frame.pixels[idx + 2] = toByte(b);
    }

    // 3x3 detail enhancement (unsharp mask) when requested
    if (config_.detailEnhancement > 1e-3f && frame.width >= 3 && frame.height >= 3) {
        const std::vector<std::uint8_t> src = frame.pixels;
        const float amount = config_.detailEnhancement * 1.5f;
        const int w = frame.width;
        const int h = frame.height;

        for (int y = 1; y < h - 1; ++y) {
            for (int x = 1; x < w - 1; ++x) {
                const std::size_t center = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                            static_cast<std::size_t>(x)) * stride;
                const std::size_t up = center - static_cast<std::size_t>(w) * stride;
                const std::size_t down = center + static_cast<std::size_t>(w) * stride;
                const std::size_t left = center - stride;
                const std::size_t right = center + stride;

                for (std::size_t c = 0; c < 3; ++c) {
                    const float val = static_cast<float>(src[center + c]);
                    const float blur = 0.25f * (
                        static_cast<float>(src[up + c]) +
                        static_cast<float>(src[down + c]) +
                        static_cast<float>(src[left + c]) +
                        static_cast<float>(src[right + c])
                    );
                    const float sharpened = val + amount * (val - blur);
                    frame.pixels[center + c] = static_cast<std::uint8_t>(
                        std::clamp(std::lround(sharpened), 0l, 255l)
                    );
                }
            }
        }
    }
}

}  // namespace prism::effects
