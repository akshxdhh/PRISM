#pragma once

#include "core/Config.hpp"
#include "core/FrameData.hpp"
#include "effects/ColorGradeEffect.hpp"
#include "effects/IEffect.hpp"
#include "effects/StylizedEffect.hpp"

#include <memory>
#include <vector>

namespace prism::effects {

class EffectChain {
public:
    EffectChain();

    void syncFromConfig(const core::EffectsConfig& config);
    void process(core::VideoFrame& frame) const;
    void processInto(const core::VideoFrame& src, core::VideoFrame& dst) const;

    [[nodiscard]] bool hasActiveModifications() const noexcept {
        return hasActiveModifications_;
    }
    [[nodiscard]] std::size_t size() const noexcept { return effects_.size(); }

private:
    std::vector<std::unique_ptr<IEffect>> effects_;
    ColorGradeEffect* colorGrade_ = nullptr;
    StylizedEffect* stylized_ = nullptr;
    bool hasActiveModifications_ = false;
};

}  // namespace prism::effects
