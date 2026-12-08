#pragma once

#include "core/Config.hpp"
#include "effects/IEffect.hpp"

#include <array>
#include <string>
#include <string_view>

namespace prism::effects {

class StylizedEffect final : public IEffect {
public:
    static constexpr std::array<std::string_view, 5> availablePresets() noexcept {
        return {"None", "Noir Monochrome", "Cinema Warm", "Posterize", "Invert"};
    }

    StylizedEffect() = default;
    explicit StylizedEffect(const core::EffectsConfig& config);

    [[nodiscard]] std::string_view name() const noexcept override { return "StylizedEffect"; }
    [[nodiscard]] bool isEnabled() const noexcept override { return enabled_; }
    void setEnabled(bool enabled) noexcept override { enabled_ = enabled; }

    void configure(const core::EffectsConfig& config);
    void apply(core::VideoFrame& frame) const override;

private:
    bool enabled_ = true;
    std::string preset_ = "None";
    float intensity_ = 1.0f;
};

}  // namespace prism::effects
