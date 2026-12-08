#pragma once

#include "core/Config.hpp"
#include "effects/IEffect.hpp"

namespace prism::effects {

class ColorGradeEffect final : public IEffect {
public:
    ColorGradeEffect() = default;
    explicit ColorGradeEffect(const core::EffectsConfig& config);

    [[nodiscard]] std::string_view name() const noexcept override { return "ColorGrade"; }
    [[nodiscard]] bool isEnabled() const noexcept override { return enabled_; }
    void setEnabled(bool enabled) noexcept override { enabled_ = enabled; }

    void configure(const core::EffectsConfig& config) noexcept;
    [[nodiscard]] const core::EffectsConfig& config() const noexcept { return config_; }

    void apply(core::VideoFrame& frame) const override;

private:
    bool enabled_ = true;
    core::EffectsConfig config_{};
};

}  // namespace prism::effects
